#include "task_service.hpp"
#include "local_files.hpp"
#include "qt_library.hpp"
#include "browser_bridge.hpp"
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <windows.h>
#include "bt_files.hpp"
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <fstream>
namespace fs=std::filesystem;
using core::ServiceTask;

// Only retire unmodified scratch files created by this automatic transfer.
// Keep the browser file even when both programs use the same directory.
static void retire_capture_files(ServiceTask &task,fs::path const&saved){
  auto& inv=task.inventory;
  if(!task.automatic_capture || inv.magnet)return;
  for(auto suffix:{L".part",L".resume"}){
    auto file=fs::path(inv.target.wstring()+suffix);
    auto it=inv.entries.find(file);
    if(it==inv.entries.end())continue;
    try {
      if(fs::equivalent(file,saved) || managed::identity(file)!=it->second)continue;
      auto h=CreateFileW(file.c_str(),DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
      if(h==INVALID_HANDLE_VALUE)continue;
      try{
        if(managed::identity(file)==it->second){
          FILE_DISPOSITION_INFO disposition{TRUE};
          SetFileInformationByHandle(h,FileDispositionInfo,&disposition,sizeof(disposition));
        }
      }catch(...){}
      CloseHandle(h);
    }catch(...){}
  }
  // Browser records never grant deletion rights, even if cleanup failed.
  inv.entries.clear();
  inv.save();
}
// Runtime diagnostics on Windows can contain ANSI text. Keep valid UTF-8
// intact, including UTF-8 paths embedded in a native error message.
std::string json_text(const std::string& text) {
  if (text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
      text.data(), static_cast<int>(text.size()), nullptr, 0) > 0) return text;
  std::string out;
  for (size_t i = 0; i < text.size();) {
    unsigned char lead = text[i];
    int length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    if (i + length <= text.size() && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        text.data() + i, length, nullptr, 0) > 0) {
      out.append(text, i, length);
      i += length;
      continue;
    }
    length = IsDBCSLeadByteEx(CP_ACP, lead) && i + 1 < text.size() ? 2 : 1;
    wchar_t native[2]{};
    int n = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, text.data()+i, length, native, 2);
    if (n > 0) out += browser_bridge::utf8(std::wstring(native, n));
    else out += u8"\uFFFD";
    i += n > 0 ? length : 1;
  }
  return out;
}
std::string quote(std::string const&s){std::ostringstream o;o<<'"';for(unsigned char c:json_text(s)){switch(c){case '"':o<<"\\\"";break;case '\\':o<<"\\\\";break;case '\n':o<<"\\n";break;case '\r':o<<"\\r";break;case '\t':o<<"\\t";break;default:if(c<32)o<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<int(c)<<std::dec;else o<<char(c);}}o<<'"';return o.str();}
std::string number(std::optional<uint64_t> const&v){return v?std::to_string(*v):"null";}
char const* json_bool(bool b){return b?"true":"false";}
std::string files_json(std::vector<core::FileSnapshot> const&files){std::ostringstream o;o<<'[';bool first=true;for(auto const&f:files){if(!first)o<<',';first=false;o<<"{\"index\":"<<f.index<<",\"name\":"<<quote(f.name)<<",\"path\":"<<quote(f.path)<<",\"diskPath\":"<<quote(f.diskPath)<<",\"size\":"<<number(f.size)<<",\"completed\":"<<number(f.completed)<<",\"selected\":"<<json_bool(f.selected)<<'}';}o<<']';return o.str();}
std::string snapshot(core::TaskSnapshot const&t){
 std::ostringstream o;o<<"{\"fileState\":"<<quote(t.fileState)<<",\"localMessage\":"<<quote(t.localMessage)<<",\"relocated\":"<<json_bool(t.relocated)<<",\"id\":"<<t.id<<",\"name\":"<<quote(t.name)<<",\"url\":"<<quote(t.url)<<",\"path\":"<<quote(t.path)<<",\"status\":"<<quote(t.status)<<",\"phase\":"<<t.phase<<",\"bytes\":"<<t.bytes<<",\"total\":"<<number(t.total)<<",\"speed\":"<<std::fixed<<std::setprecision(2)<<t.speed<<",\"error\":";
  if(!t.errorCode.empty())o<<"{\"code\":"<<quote(t.errorCode)<<",\"message\":"<<quote(t.errorMessage)<<",\"retryable\":"<<json_bool(t.retryable)<<'}';else o<<"null";
 o<<",\"files\":"<<files_json(t.files)<<",\"capabilities\":{\"pause\":"<<json_bool(t.pause)<<",\"resume\":"<<json_bool(t.resume)<<",\"retry\":"<<json_bool(t.retry)<<",\"remove\":"<<json_bool(t.remove)<<",\"selectFiles\":"<<json_bool(t.selectFiles)<<"},\"bt\":{\"dhtNodes\":"<<t.dhtNodes<<",\"peers\":"<<t.peers<<",\"candidates\":"<<t.candidates<<",\"trackerErrors\":"<<t.trackerErrors<<"},\"digest\":"<<(t.digest.empty()?"null":quote(t.digest))<<",\"progressSource\":\"task-service-exact\",\"mode\":\"real\",\"pauseRequested\":"<<json_bool(t.pauseRequested);
 o<<",\"recovery\":{\"state\":"<<quote(t.recovery.state)<<",\"message\":"<<quote(t.recovery.message)<<",\"canResume\":"<<json_bool(t.recovery.canResume)<<",\"canRetry\":"<<json_bool(t.recovery.canRetry)<<"}}";return o.str();
}
// property_tree erases JSON scalar types; inspect only the validated root token.
bool concurrency_number(std::string const& json) {
 int depth=0;
 for(size_t i=0;i<json.size();++i) {
  char c=json[i];if(c=='{'||c=='['){++depth;continue;}if(c=='}'||c==']'){--depth;continue;}
  if(c!='"')continue;
  size_t begin=++i;bool escaped=false;
  while(i<json.size()){if(json[i]=='\\'){escaped=true;i+=2;continue;}if(json[i]=='"')break;++i;}
  if(depth!=1||escaped||json.substr(begin,i-begin)!="maxActiveTasks")continue;
  auto at=json.find_first_not_of(" \t\r\n",i+1);if(at==json.npos||json[at]!=':')continue;
  at=json.find_first_not_of(" \t\r\n",at+1);if(at==json.npos||json[at]<'1'||json[at]>'9')return false;
  at=json.find_first_not_of("0123456789",at);at=json.find_first_not_of(" \t\r\n",at);return at!=json.npos&&(json[at]==','||json[at]=='}');
 }
 return false;
}
int wmain(int argc,wchar_t**argv){
 struct ComScope {HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);~ComScope(){if(SUCCEEDED(hr))CoUninitialize();}} com;
 auto protocol_buf=std::cout.rdbuf();std::ostream protocol(protocol_buf);std::cout.rdbuf(std::cerr.rdbuf());
 try{
  if(argc!=3||std::wstring(argv[1])!=L"--data-dir")throw std::runtime_error("usage: task_service_host --data-dir DIRECTORY");
  core::TaskService service;service.data_dir=fs::absolute(argv[2]).lexically_normal();fs::create_directories(service.data_dir);
  auto dns = service.data_dir / L"secure-dns-hosts.txt";
  std::error_code dnsError;
  if (!fs::exists(dns, dnsError)) {
    wchar_t module[32768];
    auto n = GetModuleFileNameW(nullptr, module, 32768);
    if(n && n < 32768) fs::copy_file(fs::path(module).parent_path()/L"secure-dns-hosts.txt",dns,fs::copy_options::skip_existing,dnsError);
  }
  SetEnvironmentVariableW(L"EEGO_LIBRARY_DNS",dns.c_str());
  service.instance_lock=std::make_unique<core::TaskLock>(service.data_dir/L"ui.lock");service.load_tasks();core::LocalFiles local;
  auto input=GetStdHandle(STD_INPUT_HANDLE);std::string buffer;bool quitting=false;
  while(!quitting){
   service.poll();local.tick(service);
   try {service.remove_stopped([](auto const& plan){managed::recycle(plan,nullptr);});}
   catch(std::exception const&e){protocol<<"{\"requestId\":\"remove-error\",\"ok\":false,\"error\":{\"message\":"<<quote(e.what())<<"}}"<<std::endl;}
   service.start_next();
   DWORD available=0;
   if(!PeekNamedPipe(input,nullptr,0,nullptr,&available,nullptr)){
    auto error=GetLastError();if(error==ERROR_BROKEN_PIPE||error==ERROR_INVALID_HANDLE){break;}throw std::runtime_error("host requires piped stdin");
   }
   if(!available){Sleep(20);continue;}
   char bytes[8192];DWORD read=0;if(!ReadFile(input,bytes,std::min<DWORD>(available,sizeof(bytes)),&read,nullptr))break;buffer.append(bytes,read);
   if(buffer.size()>1024*1024)throw std::runtime_error("request too large");
   size_t at;
   while((at=buffer.find('\n'))!=std::string::npos){
    auto line=buffer.substr(0,at);buffer.erase(0,at+1);std::string requestId,op;
    try{
     boost::property_tree::ptree req;std::istringstream in(line);boost::property_tree::read_json(in,req);requestId=req.get<std::string>("requestId","");op=req.get<std::string>("op");std::ostringstream result;
     if(op=="list"){service.sample();service.publish_changes(true);result<<"\"maxActiveTasks\":"<<service.max_active_tasks()<<",\"settingsError\":"<<quote(service.settings_error())<<",\"schemaVersion\":3,\"instanceId\":"<<quote(service.instance_id())<<",\"latestSeq\":"<<service.latest_seq()<<",\"tasks\":[";bool first=true;for(auto const&t:service.snapshots()){if(!first)result<<',';first=false;result<<snapshot(t);}result<<']';}
     else if(op=="refresh"||op=="verify"||op=="locate"||op=="repair"){
      if(op=="refresh")local.refresh();
      else {
        auto& t=service.find(req.get<int>("id"));
        if(op=="repair")service.repair(t.id);
        else local.request(t,op=="locate"?req.get<std::string>("path"):"");
      }
      result<<"\"accepted\":true";
     }
     else if(op=="settings") {
      auto value=req.get<std::string>("maxActiveTasks");
      if(req.count("maxActiveTasks")!=1||!concurrency_number(line)||value.size()!=1)throw std::runtime_error("maxActiveTasks must be an integer from 1 to 8");
      service.set_max_active_tasks(std::stoi(value));
      result<<"\"maxActiveTasks\":"<<service.max_active_tasks();
     }
     else if(op=="events"){auto batch=service.events(req.get<uint64_t>("afterSeq",0),req.get<std::string>("instanceId",""));result<<"\"schemaVersion\":3,\"instanceId\":"<<quote(batch.instanceId)<<",\"latestSeq\":"<<batch.latestSeq<<",\"resetRequired\":"<<json_bool(batch.resetRequired)<<",\"events\":[";bool first=true;for(auto const&e:batch.events){if(!first)result<<',';first=false;result<<"{\"seq\":"<<e.seq<<",\"type\":"<<quote(e.type)<<",\"taskId\":"<<e.taskId;if(e.task)result<<",\"task\":"<<snapshot(*e.task);result<<'}';}result<<']';}
     else if(op=="browserUpdate"){
      auto url=req.get<std::string>("url");
      auto state=req.get<std::string>("state");
      auto path=fs::u8path(req.get<std::string>("path"));
      auto received=req.get<int64_t>("received");
      auto total=req.get<int64_t>("total");
      int id=req.get<int>("id");
      browser_bridge::normalize(browser_bridge::wide(url));
      if(url.rfind("magnet:",0)==0 || received<0 || total<0 ||
         (state!="complete" && state!="in_progress" && state!="interrupted"))
        throw std::runtime_error("invalid browser transfer");
      if(state=="complete" && (!path.is_absolute() || !fs::is_regular_file(path) ||
         fs::is_symlink(path) || fs::file_size(path)!=uint64_t(received)))
        throw std::runtime_error("browser file unavailable");
      if(id==0 && state=="complete"){
        id=service.create(browser_bridge::wide(url),fs::u8path(req.get<std::string>("destination")),path.filename().wstring()).back();
        auto &fresh=service.find(id);
        fresh.status=4;
        fresh.control.browser_download=true;
      }
      auto &task=service.find(id);
      if(task.removing || task.url!=url || !task.control.browser_download || (task.status!=4 && !(task.status==2 && task.automatic_capture)) ||
         !task.expected.empty() || (!task.automatic_capture && !task.inventory.entries.empty()))
        throw std::runtime_error("browser task changed");
      if(task.status==2)task.status=4;
      task.bytes=received;
      task.total=total;
      task.browser_update=state=="in_progress"?GetTickCount64():0;
      if(state=="complete"){
        task.browser_file=path.u8string();
        task.total=received;
        task.status=7;
        task.error.clear();
      }else task.error="请在浏览器下载记录中查看传输状态";
      if(!task.browser_update)service.persist();
      if(state=="complete" && !service.storage_failed)retire_capture_files(task,path);
      service.publish_changes(true);
      result<<"\"id\":"<<id;
     }
     else if(op=="create"){
      auto url=req.get<std::string>("url");
      if(url.empty()||url.size()>8192)throw std::runtime_error("invalid URL length");
      auto filename=req.get<std::string>("filename", "");
      auto destination=req.get<std::string>("destination", "");
      bool browserDownload=req.get<bool>("browserDownload",false);
      auto ids=service.create(browser_bridge::wide(url),
          destination.empty()?qt_library::downloads(service.data_dir):fs::u8path(destination),
          filename.empty()?std::wstring{}:browser_bridge::wide(filename));
      for(auto id:ids){
        auto& t=service.find(id);
        t.control.browser_download=browserDownload;
        t.automatic_capture=browserDownload && req.get<bool>("automatic",false);
      }
      result<<"\"id\":"<<ids.back();
      service.start_next();
     }
     else if(op=="torrent") {
      auto source=fs::u8path(req.get<std::string>("file"));
      if(!fs::is_regular_file(source)||fs::file_size(source)>16*1024*1024)throw std::runtime_error("invalid torrent file (maximum 16 MiB)");
      std::ifstream input(source,std::ios::binary);std::string bytes((std::istreambuf_iterator<char>(input)),{});
      libtorrent::torrent_info info(libtorrent::span<char const>(bytes.data(),bytes.size()),libtorrent::from_span);
      if(!info.info_hashes().has_v1()||info.info_hashes().has_v2())throw std::runtime_error("only BT v1 torrents supported");
      core::validate_bt_files(info.files());
      auto uri=libtorrent::make_magnet_uri(info);int id=0;
      for(auto const&t:service.legacy_tasks())if(t->url==uri){id=t->id;break;}
      if(!id){
       auto destination=req.get<std::string>("destination", "");
       id=service.create(browser_bridge::wide(uri),destination.empty()?qt_library::downloads(service.data_dir):fs::u8path(destination)).back();
       auto&t=service.find(id);t.status=2;service.persist();
       try {
        auto root=t.magnet_state;core::reject_bt_reparse(root);fs::create_directories(root);
        std::ostringstream owner;owner<<info.info_hashes().v1<<'\n'<<t.path;
        core::save_record(root/L"magnet.owner",owner.str());core::save_record(root/L"metadata.record",bytes);
        t.inventory.event(root/L"magnet.owner",{});t.inventory.event(root/L"metadata.record",{});t.inventory.save();
        t.status=5;t.total=info.total_size();service.persist();service.publish_changes(true);
       }catch(std::exception const&e){t.status=4;t.error=e.what();service.persist();throw;}
      }
      result<<"\"id\":"<<id;
     }
     else if(op=="pause"||op=="resume"||op=="retry"){
      int id=req.get<int>("id");
      service.action(id,op);
      if(op=="retry" && req.get<bool>("browserDownload",false))service.find(id).control.browser_download=true;
      result<<"\"accepted\":true";service.start_next();
     }
     else if(op=="batch") {
      auto action=req.get<std::string>("action");
      if(action!="clearMissing"&&action!="remove"&&action!="pause"&&action!="resume"&&action!="retry")throw std::runtime_error("invalid batch action");
      std::set<int> ids;for(auto const&v:req.get_child("ids"))ids.insert(v.second.get_value<int>());
      if(ids.empty()||ids.size()>10000)throw std::runtime_error("invalid task selection");
      // Resolve every ID before changing state. A stale request cannot target a different row.
      for(int id:ids)service.find(id);
      int accepted=0;
      for(int id:ids){auto s=service.snapshot(service.find(id));
       if(action=="clearMissing"&&s.remove&&core::LocalFiles::all_missing(service,service.find(id))){service.request_remove(id,false);++accepted;}
       else if(action=="remove"&&s.remove){service.request_remove(id,req.get<bool>("deleteFiles",false));++accepted;}
       else if((action=="pause"&&s.pause)||(action=="resume"&&s.resume)||(action=="retry"&&s.retry)){service.action(id,action);++accepted;}
      }
      result<<"\"accepted\":"<<accepted;
     }
     else if(op=="files"){auto&t=service.find(req.get<int>("id"));result<<"\"files\":"<<files_json(service.snapshot(t).files)<<",\"canSelect\":"<<(core::TaskService::can_select(t)?"true":"false");}
     else if(op=="select"){auto&t=service.find(req.get<int>("id"));if(!core::TaskService::can_select(t))throw std::runtime_error("file selection unavailable in current state");std::vector<int>indexes;for(auto const&i:req.get_child("indexes"))indexes.push_back(i.second.get_value<int>());service.apply_selection(t,indexes);result<<"\"accepted\":true";service.start_next();}
     else if(op=="shutdown"){quitting=true;service.begin_shutdown();service.shutdown();service.remove_stopped([](auto const&plan){managed::recycle(plan,nullptr);});result<<"\"accepted\":true";}
     else throw std::runtime_error("unknown operation");
     protocol<<"{\"requestId\":"<<quote(requestId)<<",\"ok\":true,"<<result.str()<<"}"<<std::endl;
    }catch(std::exception const&e){auto code=(op=="pause"||op=="resume"||op=="retry"||op=="select")?"INVALID_STATE":"INVALID_REQUEST";protocol<<"{\"requestId\":"<<quote(requestId)<<",\"ok\":false,\"error\":{\"code\":"<<quote(code)<<",\"message\":"<<quote(e.what())<<",\"retryable\":false}}"<<std::endl;}
    if(quitting)break;
   }
  }
  if(!quitting){service.begin_shutdown();service.shutdown();service.remove_stopped([](auto const&plan){managed::recycle(plan,nullptr);});}
  return 0;
 }catch(std::exception const&e){std::cerr<<"TaskService fatal: "<<e.what()<<std::endl;return 1;}
}
