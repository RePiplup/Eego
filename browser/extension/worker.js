async function browserRequest(url,item={}) {
  const message={url};
  if(!/^https?:/.test(url))return message;
  const u=new URL(url);const origin=u.protocol+'//'+u.hostname+'/*';
  if(item.incognito)return message;
  if(item.filename)message.filename=item.filename.split(/[\\/]/).pop();
  if (chrome.runtime.getManifest && !chrome.runtime.getManifest().optional_permissions?.includes('cookies')) return message;
  if(await chrome.permissions.contains({permissions:['cookies'],origins:[origin]})) {
    const stores=await chrome.cookies.getAllCookieStores();
    const store=stores.find(s=>s.tabIds.includes(item.tabId));
    const cookies=await chrome.cookies.getAll({url,...(store?{storeId:store.id}:{})});
    // Partitioned cookies need the top-level partition key; do not guess it.
    const selected=cookies.filter(c=>!c.partitionKey).sort((a,b)=>b.path.length-a.path.length);
    let referer='';try{const ref=new URL(item.referrer);if(ref.origin===u.origin){ref.hash='';referer=ref.href;}}catch(_){}
    message.session={cookies:selected.map(c=>({name:c.name,value:c.value,path:c.path,secure:c.secure})),referer,userAgent:navigator.userAgent};
  }
  return message;
}
const HOST = 'org.handmadebt.bridge';
// The desktop bridge can service a single synchronous transaction at a time.
// Do not let one download's status poll interrupt another's create or fallback.
let desktopQueue = Promise.resolve();
function sendToDesktop(message) {
  const result = desktopQueue.then(()=>chrome.runtime.sendNativeMessage(HOST,message));
  desktopQueue = result.catch(()=>{});
  return result;
}
const AUTH_HINT_TTL = 120000;
let authSequence = 0;
let activeAuthContext = null;
function permissionFor(origin) {
  const u = new URL(origin);
  return {permissions:['cookies'],origins:[u.protocol+'//'+u.hostname+'/*']};
}
async function beginAuthorizationContext(url, incognito=false) {
  const context = {token:`${Date.now()}:${++authSequence}`,origin:/^https?:/.test(url)?new URL(url).origin:'',expiresAt:Date.now()+AUTH_HINT_TTL,incognito};
  activeAuthContext = context;
  await chrome.storage.session.set({authorizationContext:context.token,authorizationHint:null});
  return context;
}
async function maybeOfferAuthorization(context) {
  if (chrome.runtime.getManifest && !chrome.runtime.getManifest().optional_permissions?.includes('cookies')) return;
  if (context !== activeAuthContext || context.incognito || !context.origin || Date.now() >= context.expiresAt) return;
  if (await chrome.permissions.contains(permissionFor(context.origin))) return;
  if (context !== activeAuthContext) return;
  await chrome.storage.session.set({authorizationHint:{token:context.token,origin:context.origin,expiresAt:context.expiresAt}});
}
async function monitorManualTask(taskId, context, library) {
  for(let i=0;i<60;i++) {
    if(context!==activeAuthContext)return;
    const state=await sendToDesktop({task_id:taskId,...(library?{library}:{})});
    if(!state?.accepted||state.task_id!==taskId)return;
    if(state.status===5){await maybeOfferAuthorization(context);return;}
    if(state.status!==1)return;
    await new Promise(resolve=>setTimeout(resolve,1000));
  }
}
async function report(message, ok) {
  await chrome.storage.local.set({lastResult: message});
  await chrome.action.setBadgeText({text: ok ? 'OK' : '!'});
  await chrome.action.setBadgeBackgroundColor({color: ok ? '#267344' : '#ad3030'});
}
async function send(url) {
  if (!/^(https?:\/\/|magnet:\?)/.test(url || '')) throw new Error('仅支持 HTTP、HTTPS 和 Magnet 链接');
  const context=await beginAuthorizationContext(url);
  const result = await sendToDesktop(await browserRequest(url));
  if (!result?.accepted) throw new Error('HandmadeBT 未确认保存任务');
  await report('已交给 HandmadeBT，下载结果请查看任务窗口。', true);
  if(Number.isSafeInteger(result.task_id)&&context.origin)monitorManualTask(result.task_id,context,result.library).catch(()=>{});
  return true;
}
chrome.runtime.onInstalled.addListener(() => {
  chrome.contextMenus.create({id:'send', title:'使用 HandmadeBT 下载链接', contexts:['link']});
});
chrome.contextMenus.onClicked.addListener(info => {
  if (info.menuItemId === 'send') send(info.linkUrl).catch(e => report(e.message, false));
});
chrome.runtime.onMessage.addListener((message, sender, reply) => {
  if (message?.action !== 'send') return;
  send(message.url).then(() => reply({ok:true}), e => {report(e.message, false); reply({ok:false,error:e.message});});
  return true;
});
// Pause the browser transfer during handoff; cancel only after the native task
// is accepted and its identity/status has been checked.
const CAPTURE_MAX_AGE_MS = 15000;
let captureAdmission = Promise.resolve();
function generatedSource(item) {
  const raw = item.finalUrl || item.url || '';
  if (item.incognito || !/^blob:https?:\/\//.test(raw)) return '';
  try {
    const origin = new URL(raw).origin;
    return /^https?:\/\//.test(origin) ? origin + '/#browser-generated' : '';
  } catch (_) { return ''; }
}
function freshDownload(item, enabledSince = 0) {
  const started = Date.parse(item?.startTime);
  const now = Date.now();
  return !item?.incognito && Number.isSafeInteger(item?.id) && item.id >= 0 &&
    ((item.state === 'in_progress' && !item.paused) || finishedFile(item)) &&
    Number.isFinite(started) && started >= enabledSince &&
    started <= now && now - started <= CAPTURE_MAX_AGE_MS &&
    (/^https?:\/\//.test(item.finalUrl || item.url) || !!generatedSource(item)) &&
    (!item.danger || item.danger === 'safe');
}
// Serialize only admission, not the completion polling. Persist the claim BEFORE
// contacting the host so duplicate events and worker restarts cannot add twice.
function claimDownload(item) {
  const pending = captureAdmission.then(async () => {
    if (!freshDownload(item)) return null;
    const settings = await chrome.storage.local.get(['capture', 'captureSince', 'capturedDownloadsV1']);
    if (!settings.capture || !freshDownload(item, settings.captureSince || 0)) return null;
    const [current] = await chrome.downloads.search({id:item.id});
    if (!current || current.startTime !== item.startTime ||
        !freshDownload(current, settings.captureSince || 0)) return null;
    const key = `${item.id}:${Date.parse(item.startTime)}`;
    const seen = settings.capturedDownloadsV1 || {};
    if (Object.prototype.hasOwnProperty.call(seen, key)) return null;
    const now = Date.now();
    const recent = Object.entries(seen).filter(([,time]) => now - time < 86400000)
      .sort((a,b) => b[1]-a[1]).slice(0,2047);
    const claims = Object.fromEntries(recent);
    claims[key] = now;
    await chrome.storage.local.set({capturedDownloadsV1:claims});
    return current;
  });
  captureAdmission = pending.catch(() => {});
  return pending;
}
function finishedFile(item) {
  return item.state === 'complete' && item.exists !== false && !!item.filename &&
    !item.incognito && item.danger === 'safe' &&
    (/^https?:\/\//.test(item.finalUrl || item.url) || !!generatedSource(item));
}
async function trackBrowserFile(item, query = {}) {
  const url = item.finalUrl || item.url;
  const source = generatedSource(item);
  for (;;) {
    const [file] = await chrome.downloads.search({id:item.id});
    if (!file || file.startTime !== item.startTime || file.incognito ||
        (file.finalUrl || file.url) !== url || file.danger !== 'safe') return;
    const complete = finishedFile(file);
    if (!complete && file.state !== 'in_progress' && file.state !== 'interrupted') return;
    // Object URLs only exist in this browser. Never submit them to the HTTP
    // engine or persist the opaque object identifier.
    if (!query.task_id && !complete) {
      if (file.state === 'interrupted' || !(await captureEnabled(file))) return;
      // A pause is temporary. Keep the existing claim so completion cannot race onChanged.
      await new Promise(resolve => setTimeout(resolve, 500));
      continue;
    }
    if (!query.task_id && !(await chrome.storage.local.get('capture')).capture) return;
    const reply = await sendToDesktop({
      ...query, url:source || url, browserState:file.state, path:complete ? file.filename : '',
      received:complete && file.fileSize >= 0 ? file.fileSize : Math.max(0,file.bytesReceived || 0),
      total:Math.max(0,file.totalBytes || 0)
    });
    if (!reply?.accepted || (query.task_id && reply.task_id !== query.task_id))
      throw new Error('鹅鹅未能登记浏览器下载，请检查扩展连接。');
    if (complete) {
        await report(`浏览器已保存「${file.filename.split(/[\\/]/).pop()}」，已同步到 HandmadeBT 的已完成列表。`,true);
      return;
    }
    if (file.state === 'interrupted') {
      await report('浏览器未能完成下载，请返回原网页重试。',false);
      return;
    }
    await new Promise(resolve => setTimeout(resolve, 2000));
  }
}
async function captureEnabled(item) {
  const settings = await chrome.storage.local.get(['capture','captureSince']);
  return settings.capture && Date.parse(item.startTime) >= (settings.captureSince || 0);
}
const HANDOFF_WAIT_MS = 30000;
async function captureDownload(item) {
  if (item.incognito) return;
  let pendingQuery = null;
  let pausedItem = null;
  let handedOff = false;
  try {
    if ((item.finalUrl || item.url || '').startsWith('blob:') && !generatedSource(item)) {
      const settings = await chrome.storage.local.get(['capture', 'captureSince']);
      const started = Date.parse(item.startTime);
      if (settings.capture && started >= settings.captureSince && Date.now() - started <= CAPTURE_MAX_AGE_MS)
        await report('网页生成的文件由浏览器保存，请在浏览器下载记录中查看。', true);
      return;
    }
    item = await claimDownload(item);
    if (!item) return;
    if (finishedFile(item) || generatedSource(item)) return await trackBrowserFile(item);
    // A small response can already be buffered while Edge still reports
    // in_progress. Let it finish saving instead of starting a second copy.
    if (!item.incognito && item.totalBytes > 0 &&
        (item.bytesReceived === item.totalBytes || item.totalBytes <= 32768))
      return await trackBrowserFile(item);
    try {
      await chrome.downloads.pause(item.id);
    } catch (error) {
      const [file] = await chrome.downloads.search({id:item.id});
      if (file?.startTime === item.startTime && finishedFile(file)) return await trackBrowserFile(file);
      throw error;
    }
    pausedItem = item;
    const settings = await chrome.storage.local.get(['capture','captureSince']);
    const [latest] = await chrome.downloads.search({id:item.id});
    if (settings.capture && latest?.startTime === item.startTime && finishedFile(latest) &&
        Date.parse(latest.startTime) >= (settings.captureSince || 0)) {
      pausedItem = null;
      return await trackBrowserFile(latest);
    }
    if (!settings.capture || !latest || latest.startTime !== item.startTime ||
        !latest.paused || !freshDownload({...latest, paused:false}, settings.captureSince || 0))
      throw new Error('下载状态或接管设置已改变。');
    const url = latest.finalUrl || latest.url;
    await beginAuthorizationContext(url, latest.incognito);
    const request = await browserRequest(url, latest);
    const deadline = Date.now() + HANDOFF_WAIT_MS;
    const result = await sendToDesktop({...request, automatic:true});
    if (!result?.accepted || !Number.isSafeInteger(result.task_id) || result.task_id <= 0)
      throw new Error('下载器未提供可核实的任务编号');
    const query = {task_id:result.task_id,...(result.library?{library:result.library}:{})};
    pendingQuery = query;
    let state, receiving = false;
    // Keep the original request paused until the native file has been verified
    // and published. A first block alone is not a durable handoff.
    for (;;) {
      if (!await captureEnabled(item)) throw new Error('已关闭接管。');
      if (!receiving && Date.now() >= deadline) throw new Error('等待下载器接收数据超时。');
      state = await sendToDesktop(query);
      if (state?.accepted && state.task_id===query.task_id && state.status===0) {
        await new Promise(resolve=>setTimeout(resolve,300));
        state = await sendToDesktop(query);
      }
      if (!state?.accepted || state.task_id !== result.task_id) throw new Error('无法核实下载状态');
      if (!await captureEnabled(item)) throw new Error('已关闭接管。');
      if (state.status === 1 && !receiving) {
        receiving = true;
        await report('鹅鹅正在下载，浏览器保留原任务，待文件校验完成后取消。',true);
      }
      if (state.status !== 6 && state.status !== 1) break;
      const [pending] = await chrome.downloads.search({id:item.id});
      if (!pending || pending.startTime !== item.startTime || pending.state !== 'in_progress' || !pending.paused)
        throw new Error('浏览器下载状态已改变。');
      await new Promise(resolve => setTimeout(resolve, 1000));
    }
    if (state.status === 3 || state.status === 5) {
      pendingQuery = null;
      const [original] = await chrome.downloads.search({id:item.id});
      if (original?.startTime !== item.startTime) throw new Error('浏览器任务已改变。');
      if (original.paused && original.state === 'in_progress') await chrome.downloads.resume(item.id);
      pausedItem = null;
      await report('已切换为浏览器传输，请在浏览器中控制暂停和继续。',true);
      if (!item.incognito) await trackBrowserFile(latest, query);
      return;
    }
    if (state.status === 4) {
      pendingQuery = null;
      pausedItem = null;
      return report('鹅鹅已暂停。请在鹅鹅中继续，或在浏览器中手动恢复，请勿同时下载。',false);
    }
    if (state.status !== 2) throw new Error('HandmadeBT 未能完成下载，请查看任务窗口。');
    const [current] = await chrome.downloads.search({id:item.id});
    if (current?.startTime === item.startTime && finishedFile(current) && state.status === 2)
      return await report('HandmadeBT 和浏览器均已保存文件，请检查下载目录。',true);
    if (!current || current.startTime !== item.startTime || current.state !== 'in_progress' || !current.paused ||
        (current.danger && current.danger !== 'safe') || (current.finalUrl || current.url) !== url)
      throw new Error('浏览器下载状态已改变，未自动取消。');
    if (!await captureEnabled(item)) throw new Error('已关闭接管。');
    await chrome.downloads.cancel(item.id);
    pendingQuery = null;
    handedOff = true;
    await report('HandmadeBT 已校验并保存文件，浏览器原下载已取消。', true);
  } catch (e) {
    let fallback = '已保留浏览器下载。';
    let withdrawn = false;
    if (pendingQuery) {
      try {
        const result = await sendToDesktop({...pendingQuery,withdraw:true});
        withdrawn = result?.accepted && result.task_id === pendingQuery.task_id && result.status === 4;
        if (!withdrawn) e.message += '请检查下载器中是否已有同名任务。';
      } catch { e.message += '无法确认下载器任务是否暂停。'; }
    }
    if (pausedItem && !handedOff) {
      try {
        const [current] = await chrome.downloads.search({id:pausedItem.id});
        if (current?.startTime === pausedItem.startTime && current.state === 'in_progress' && current.paused) {
          await chrome.downloads.resume(pausedItem.id);
          fallback = '接管失败，已恢复浏览器下载。';
        }
      } catch (_) { fallback = '接管失败，请在浏览器中手动恢复下载。'; }
    }
    await report(fallback + e.message, false);
    if (withdrawn && pausedItem) {
      try {
        // A pause request is asynchronous. Wait for file handles to close
        // before reconciling the same task, including capture toggled off.
        for (let attempt=0;attempt<30;++attempt) {
          const status=await sendToDesktop(pendingQuery);
          if(!status?.accepted || status.task_id!==pendingQuery.task_id) break;
          if([3,4,5].includes(status.status))return await trackBrowserFile(pausedItem,pendingQuery);
          if(status.status===2)break;
          await new Promise(resolve=>setTimeout(resolve,500));
        }
        await report('请检查浏览器和鹅鹅中的任务状态，避免重复下载。',false);
      } catch {
        await report('浏览器下载状态未能同步，请在浏览器下载记录中查看。',false);
      }
    }
  }
}
let handoffs = 0;
chrome.downloads.onCreated.addListener(async item => {
  handoffs++;
  try { await captureDownload(item); }
  finally { handoffs--; }
});
// Some small files finish before the worker wakes up or before a filename
// is available. Only consider the changed ID, never enumerate download history.
chrome.downloads.onChanged?.addListener(async delta => {
  if (delta.state?.current !== 'complete' && delta.danger?.current !== 'safe' &&
      !delta.filename?.current) return;
  if (!Number.isSafeInteger(delta.id)) return;
  handoffs++;
  try {
    const [item] = await chrome.downloads.search({id:delta.id});
    if (item && finishedFile(item) && freshDownload(item)) await captureDownload(item);
  } finally { handoffs--; }
});

// The packager embeds the deployed fingerprint here and publishes its file list.
const installedBuild = 'DEVELOPMENT';
if (chrome.alarms && installedBuild !== 'DEVELOPMENT') {
  const alarm = 'check-installed-files';
  chrome.alarms.get(alarm).then(existing => {
    if (!existing) return chrome.alarms.create(alarm, {periodInMinutes: 1});
  });
  chrome.alarms.onAlarm.addListener(async event => {
    if (event.name !== alarm || handoffs) return;
    try {
      const read = async name => {
        const response = await fetch(chrome.runtime.getURL(name), {cache:'no-store'});
        if (!response.ok) throw Error('Incomplete update');
        return response.arrayBuffer();
      };
      const hex = async bytes => Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)),
        value => value.toString(16).padStart(2,'0')).join('');
      const update = JSON.parse(new TextDecoder().decode(await read('build.json')));
      if (update.build === installedBuild || !/^[a-f0-9]{64}$/.test(update.build)) return;
      for (const [name, digest] of Object.entries(update.files)) {
        if (!/^[a-zA-Z0-9_.-]+$/.test(name) || await hex(await read(name)) !== digest) return;
      }
      if (!handoffs) chrome.runtime.reload();
    } catch (_) { /* Retry on the next alarm if extraction is still in progress. */ }
  });
}
