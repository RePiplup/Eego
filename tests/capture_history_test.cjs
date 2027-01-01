const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(process.argv[2] || require('node:path').join(__dirname,'../browser/extension/worker.js'),'utf8');
let now=1800000000000;
const item=(extra={})=>({id:1,startTime:new Date(now-1000).toISOString(),state:'in_progress',paused:false,url:'https://example.test/file',danger:'safe',...extra});
function env(store={capture:true}, current=item(), options={}) {
  let sends=0, cancels=0, searches=0, pauses=0, resumes=0;
  const noop={addListener(){}};
  const messages=[];let changed;
  const chrome={storage:{session:{async set(){}},local:{async get(keys){return Object.fromEntries((Array.isArray(keys)?keys:[keys]).map(k=>[k,store[k]]));},async set(value){Object.assign(store,value);}}},
    downloads:{onChanged:{addListener(fn){changed=fn}},onCreated:noop,async search(){searches++;return current?[{...current}]:[];},async pause(){pauses++;current.paused=true;
      if(options.finishOnPause)Object.assign(current,{state:'complete',paused:false,filename:'C:/Downloads/tiny.pdf',fileSize:4});
    },async resume(){resumes++;current.paused=false;
      Object.assign(current,{state:'complete',filename:'C:/Downloads/example.pdf',fileSize:200,bytesReceived:200,totalBytes:200});},async cancel(){if(options.failCancel)throw Error("cancel failed");cancels++;current.state="interrupted";}},
    runtime:{onInstalled:noop,onMessage:noop,async sendNativeMessage(host,msg){messages.push(msg);sends++;options.onMessage?.(msg);if(options.failHost)throw Error('offline');return {accepted:true,task_id:1,status:(msg.task_id ? options.sequence?.shift() : undefined)??options.status??2};}},
    contextMenus:{onClicked:noop,create(){}},action:{async setBadgeText(){},async setBadgeBackgroundColor(){}},
    permissions:{async contains(){if(options.completeDuringCookie && !current.paused)current.state='complete';return false;}}};
  const sandbox=vm.createContext({chrome,URL,Date:class extends Date{static now(){return now;}},setTimeout,navigator:{userAgent:'fixture'}});
  vm.runInContext(source,sandbox);
  return {messages,changed,run:x=>sandbox.captureDownload(x),counts:()=>({sends,cancels,searches,pauses,resumes}),store};
}
(async()=>{
 let passed=0;
 async function rejected(name,event,current=event,store={capture:true}){const e=env(store,current);await e.run(event);assert.equal(e.counts().sends,0,name);passed++;}
 for(const state of ['complete','interrupted'])await rejected(state,item({state}));
 await rejected('old completed history',item({state:'complete',startTime:new Date(now-86400000).toISOString()}));
 await rejected('old in-progress recovery',item({startTime:new Date(now-86400000).toISOString()}));
 await rejected('missing time',item({startTime:undefined}));
 await rejected('invalid time',item({startTime:'invalid'}));
 await rejected('future time',item({startTime:new Date(now+1000).toISOString()}));
 await rejected('paused',item({paused:true}));
 await rejected('disabled',item(),item(),{capture:false});
 await rejected('predates enable',item(),item(),{capture:true,captureSince:now});
 await rejected('finished before lookup',item(),item({state:'complete'}));
 await rejected('erased before lookup',item(),null);
 await rejected('unsafe',item({danger:'dangerous'}));
 const race=env({capture:true},item(),{completeDuringCookie:true});await race.run(item());assert.equal(race.counts().cancels,1);passed++;
 const e=env();await Promise.all([e.run(item()),e.run(item()),e.run(item())]);assert.equal(e.counts().sends,2);assert.equal(e.counts().cancels,1);assert.equal(e.counts().pauses,1);passed++;
 const restarted=env(e.store);await restarted.run(item());assert.equal(restarted.counts().sends,0);passed++;
 const second=env(e.store,item({id:2}));await second.run(item({id:2}));assert.equal(second.counts().sends,2);passed++;
 const failed=env({capture:true},item(),{failHost:true});await failed.run(item());await failed.run(item());assert.equal(failed.counts().sends,1);assert.equal(failed.counts().cancels,0);assert.equal(failed.counts().resumes,1);passed++;
 for(const status of [3,5]){const f=env({capture:true},item(),{status});await f.run(item());assert.equal(f.counts().cancels,0);assert.equal(f.counts().resumes,1);passed++;}
 for(const end of [1,2,3,5]){const f=env({capture:true},item(),{sequence:[6,end]});await f.run(item());assert.equal(f.counts().cancels,end<=2?1:0);assert.equal(f.counts().resumes,end<=2?0:1);passed++;}
 const tiny=env({capture:true},item({state:'complete',filename:'C:/Downloads/test.pdf',fileSize:10}));
 const saved=item({state:'complete',filename:'C:/Downloads/done.pdf',fileSize:10});
 const completedEvent={id:1,state:{current:'complete'}};
 const instant=env({capture:true},saved);
 await Promise.all([instant.changed(completedEvent),instant.run(saved)]);
 assert.equal(instant.messages.length,1);assert.equal(instant.messages[0].browserState,'complete');passed++;
 const generated={...saved,url:'blob:https://example.test/private-object-id'};
 const blob=env({capture:true},generated);await blob.changed(completedEvent);
 assert.equal(blob.messages[0].url,'https://example.test/#browser-generated');
 assert.equal(blob.counts().pauses,0);assert.equal(blob.counts().cancels,0);passed++;
 for(const extra of [{incognito:true},{danger:'dangerous'},{startTime:new Date(now-60000).toISOString()},{exists:false}]){
   const ignored=env({capture:true},{...generated,...extra});await ignored.changed(completedEvent);
   assert.equal(ignored.messages.length,0);passed++;
 }
 await tiny.run(item());assert.equal(tiny.messages[0].browserState,'complete');assert.equal(tiny.counts().pauses,0);passed++;
 const late=env({capture:true},item(),{finishOnPause:true});await late.run(item());
 assert.equal(late.messages[0].browserState,'complete');assert.equal(late.counts().cancels,0);passed++;
 const protectedFile=env({capture:true},item(),{status:5});
 await protectedFile.run(item());assert.equal(protectedFile.messages.at(-1).browserState,'complete');
 assert.equal(protectedFile.messages.at(-1).task_id,1);assert.equal(protectedFile.messages.at(-1).received,200);passed++;
 const cancelFailure=env({capture:true},item(),{failCancel:true});await cancelFailure.run(item());assert.equal(cancelFailure.counts().resumes,1);passed++;
 await rejected('private ordinary transfer',item({incognito:true,totalBytes:65536}));
 const file=item({totalBytes:1000}), small=env({capture:true},file);
 const tracking=small.run(file);
 setTimeout(()=>file.paused=true,40);
 setTimeout(()=>Object.assign(file,{paused:false,state:'complete',filename:'C:/a.txt',fileSize:1000}),650);
 await tracking;await small.changed(completedEvent);
 assert.equal(small.messages.length,1);assert.equal(small.messages[0].browserState,'complete');passed++;
 for(const mode of ['disable','timeout']){
   const store={capture:true};
   const f=env(store,item(),{sequence:[6,4,4],onMessage(msg){
     if(msg.task_id && !msg.withdraw){if(mode==='disable')store.capture=false;else now+=31000;}
   }});
   await f.run(item());
   assert.ok(f.messages.some(m=>m.withdraw));assert.equal(f.messages.at(-1).browserState,'complete');assert.equal(f.counts().cancels,0);assert.equal(f.counts().resumes,1);passed++;
 }
 for(const end of [2,3]){
   const f=env({capture:true},item(),{sequence:[1,1,end]});
   await f.run(item());
   assert.equal(f.messages.filter(m=>m.task_id&&!m.browserState).length,3);
   assert.equal(f.counts().cancels,Number(end===2));
   assert.equal(f.counts().resumes,Number(end===3));
   if(end===3)assert.equal(f.messages.at(-1).browserState,'complete');
   passed++;
 }
 console.log(`${passed} capture history/race/dedup/fallback checks passed`);
})().catch(e=>{console.error(e);process.exitCode=1;});
