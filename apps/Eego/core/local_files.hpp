#pragma once
#include "task_service.hpp"
#include <future>
#include <fstream>
#include <libtorrent/hasher.hpp>

namespace core {
namespace fs=std::filesystem;
// The worker only receives immutable path/manifest copies. Task mutation stays
// on the host thread. Ignore stale results after a repair, recheck or removal.
class LocalFiles {
  struct Entry {
    std::string path, hash, owner;
    uint64_t size;
  };
  struct Check {
    int id;
    uint64_t revision;
    std::vector<Entry> files;
    std::string state="available",location,baseline;
    std::set<std::string> absent;
    bool force=false;
    uint64_t saved=0;
  };
  struct Cached { std::string stamp,hash; };
  std::map<std::string,Cached> cache;
  std::atomic<bool> stopping{false};
  std::future<std::vector<Check>> job;
  std::set<int> pending;
  std::map<int,std::string> requests;
  std::set<int> known;
  ULONGLONG next=0;
  static bool done(ServiceTask const&t){return !t.removing&&(t.status==3||t.status==7);}
  static std::string probe(fs::path const& file){
    auto attr=GetFileAttributesW(file.c_str());
    if(attr!=INVALID_FILE_ATTRIBUTES)
      return attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)?"changed":"available";
    auto error=GetLastError();
    if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)return "offline";
    if(GetFileAttributesW(file.root_path().c_str())==INVALID_FILE_ATTRIBUTES)return "offline";
    return "missing";
  }
  std::string hash_file(fs::path const& file){
    lt::hasher256 hash;
    std::ifstream in(file,std::ios::binary);
    std::vector<char> buffer(1024*1024);
    while(!stopping){
      in.read(buffer.data(),buffer.size());
      if(in.gcount())hash.update({buffer.data(),in.gcount()});
      if(in.eof())break;
      if(!in)throw std::runtime_error("无法读取文件");
    }
    if(stopping)throw std::runtime_error("停止校验");
    std::string result;
    for(unsigned char c:hash.final()){
      constexpr char hex[]="0123456789abcdef";
      result+=hex[c>>4];result+=hex[c&15];
    }
    return result;
  }
  Check inspect(Check c){
    bool changed=false,offline=false;
    for(auto const& f:c.files){
      if(stopping)break;
      try{
        auto path=fs::u8path(f.path);
        reject_bt_reparse(path);
        auto state=probe(path);
        if(state=="missing"){c.absent.insert(f.path);cache.erase(f.path);continue;}
        if(state=="offline"){offline=true;continue;}
        if(state=="changed"||fs::file_size(path)!=f.size){changed=true;continue;}
        LONGLONG time=0;
        auto identity=managed::identity(path,true,&time);
        auto key=identity+"@"+std::to_string(time);
        auto& hit=cache[f.path];
        if(c.force||!time||hit.stamp!=key){
          // Only trust the durable inventory if both identity and NTFS change
          // time predate its write. Explicit verification always reads bytes.
          bool trusted=!c.force&&!f.hash.empty()&&identity==f.owner&&time>0&&uint64_t(time)<c.saved;
          auto digest=trusted?f.hash:hash_file(path);
          LONGLONG after=0;
          if(managed::identity(path,true,&after)!=identity||time!=after){offline=true;continue;}
          hit={key,digest};
        }
        if(f.hash.empty())c.baseline=hit.hash;
        else if(hit.hash!=f.hash)changed=true;
      }catch(...){offline=true;}
    }
    if(offline)c.state="offline";
    else if(changed)c.state="changed";
    else if(!c.absent.empty())c.state=c.absent.size()==c.files.size()?"missing":"partial";
    return c;
  }
  static Check prepare(TaskService& service,ServiceTask& t,bool force,std::string location){
    Check c{t.id,t.revision};
    c.force=force;c.location=location;
    auto s=service.snapshot(t);
    auto& inv=t.inventory;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if(GetFileAttributesExW(inv.record.c_str(),GetFileExInfoStandard,&info))
      c.saved=uint64_t(info.ftLastWriteTime.dwHighDateTime)<<32|info.ftLastWriteTime.dwLowDateTime;
    if(!inv.magnet){
      auto hash=t.status==7?t.browser_digest:t.digest;
      if(t.status==3&&(hash.size()!=64||(!t.expected.empty()&&hash!=t.expected)))throw std::runtime_error("校验记录无效");
      if(!location.empty()&&hash.empty())throw std::runtime_error("缺少原文件校验值，不能确认新位置");
      auto path=location.empty()?s.path:location;
      auto it=inv.entries.find(fs::u8path(path));
      c.files.push_back({path,hash,it==inv.entries.end()?"":it->second,t.total});
    }else{
      auto raw=load_record(t.magnet_state/L"files.record");
      if(sha256(raw)!=t.digest)throw std::runtime_error("文件清单校验失败");
      std::istringstream in(raw);
      std::string magic,name,hash;
      size_t count;
      if(!(in>>magic>>count)||magic!="BTFILES1"||count==0)throw std::runtime_error("清单无效");
      for(auto const& f:s.files)if(f.selected){
        uint64_t size;
        if(!(in>>std::quoted(name)>>size>>hash)||name!=f.path||hash.size()!=64||size!=f.size)
          throw std::runtime_error("文件清单不匹配");
        auto path=fs::u8path(f.diskPath);
        if(!location.empty()){
          auto relative=fs::u8path(name);
          path=fs::u8path(location);
          if(count>1)path/=relative.lexically_relative(*relative.begin());
        }
        if(!path.is_absolute()||path!=path.lexically_normal())throw std::runtime_error("路径无效");
        auto it=inv.entries.find(path);
        c.files.push_back({path.u8string(),hash,it==inv.entries.end()?"":it->second,size});
      }
      if(count!=c.files.size())throw std::runtime_error("文件清单不完整");
    }
    return c;
  }
  static void apply(TaskService& service,Check const& c){
    auto& t=service.find(c.id);
    if(!done(t)||t.revision!=c.revision)return;
    if(!c.location.empty()&&c.state!="available"){
      t.local_message="所选位置无法通过校验，保留原路径。";return;
    }
    if(!c.location.empty()||!c.baseline.empty()){
      auto path=c.location.empty()?t.location:c.location;
      auto digest=c.baseline.empty()?t.browser_digest:c.baseline;
      std::ostringstream out;
      out<<std::quoted(t.inventory.binding)<<' '<<std::quoted(path)<<' '<<std::quoted(digest);
      save_record(service.data_dir/("location-"+std::to_string(t.id)+".record"),out.str());
      t.location=path;t.browser_digest=digest;
    }
    if(c.force||t.local_state!=c.state)t.local_message.clear();
    t.local_state=c.state;t.absent=c.absent;
  }
public:
  ~LocalFiles(){stopping=true;if(job.valid())job.wait();}
  void refresh(){next=0;}
  void request(ServiceTask& t,std::string path){
    if(!done(t))throw std::runtime_error("只能校验已完成的任务");
    if(!path.empty()&&!fs::u8path(path).is_absolute())throw std::runtime_error("请选择完整路径");
    ++t.revision;t.local_message.clear();
    if(path.empty())t.local_state="checking";
    else t.local_message="正在校验新位置…";
    pending.insert(t.id);requests[t.id]=path;
  }
  static bool all_missing(TaskService& service,ServiceTask& t){
    if(!done(t)||t.local_state!="missing")return false;
    auto c=prepare(service,t,false,{});
    for(auto const& f:c.files)if(probe(fs::u8path(f.path))!="missing")return false;
    return true;
  }
  void tick(TaskService& service){
    if(job.valid()){
      if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
      for(auto const& c:job.get()){
        try{apply(service,c);}
        catch(...){
          for(auto const& p:service.legacy_tasks())if(p->id==c.id){
            p->local_state="offline";p->local_message="无法保存校验记录，请检查任务库。";
          }
        }
      }
    }
    auto now=GetTickCount64();
    if(now>=next&&pending.empty()){
      for(auto const& p:service.legacy_tasks())if(done(*p))pending.insert(p->id);
      next=now+5000;
    }
    for(auto const& p:service.legacy_tasks()){
      if(!done(*p))known.erase(p->id);
      else if(known.insert(p->id).second)pending.insert(p->id);
    }
    std::vector<Check> batch;
    while(!pending.empty()&&batch.size()<16){
      int id=requests.empty()?*pending.begin():requests.begin()->first;
      pending.erase(id);
      bool force=requests.count(id);
      auto location=force?requests.at(id):std::string{};
      requests.erase(id);
      try{
        auto& t=service.find(id);if(!done(t))continue;
        try{
          batch.push_back(prepare(service,t,force,location));
          if(force||t.inventory.magnet||t.status==7)break;
        }catch(std::exception const& e){t.local_state="offline";t.local_message=e.what();}
      }catch(...){/* No longer in the library. */}
    }
    if(!batch.empty())job=std::async(std::launch::async,[this,batch=std::move(batch)]()mutable{
      for(auto& c:batch)c=inspect(std::move(c));
      return std::move(batch);
    });
  }
};
}
