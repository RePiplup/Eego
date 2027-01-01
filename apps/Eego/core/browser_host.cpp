#ifdef HBT_VERSIONED_DESKTOP
#include <windows.h>
#include "task_libraries.hpp"
#endif
// Native messaging transport only. It never downloads data or runs a shell.
#include "browser_bridge.hpp"
#include "qt_library.hpp"
#include "browser_identity.hpp"
#include "browser_session.hpp"
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <sstream>
int wmain(int argc,wchar_t **argv) {
  _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
  bool accepted=false;unsigned task_id=0,status=0;bool query=false;
  std::string library;
  try {
    if(argc<2||std::wstring(argv[1])!=browser_bridge::wide(HBT_EXTENSION_ORIGIN))throw std::runtime_error("unapproved extension origin");
    uint32_t length=0;if(!std::cin.read(reinterpret_cast<char*>(&length),4)||length==0||length>65536)throw std::runtime_error("invalid frame");
    std::string bytes(length,0);if(!std::cin.read(bytes.data(),length))throw std::runtime_error("truncated frame");
    std::istringstream stream(bytes);boost::property_tree::ptree json;boost::property_tree::read_json(stream,json);
    if(json.empty())throw std::runtime_error("invalid message");
#ifdef HBT_VERSIONED_DESKTOP
    auto cls=browser_bridge::window_class(libraries::initial(browser_bridge::home()));
#elif defined(HBT_QT_DESKTOP)
    auto cls=browser_bridge::window_class(qt_library::resolve(browser_bridge::home()));
#else
    auto cls=browser_bridge::window_class(browser_bridge::home()/L"userdata");
#endif
#ifdef HBT_QT_DESKTOP
    if(auto existing=FindWindowW(cls.c_str(),nullptr);existing&&!browser_bridge::qt_target(existing))throw std::runtime_error("another version owns the task library");
#endif
    library=browser_bridge::utf8(cls);
    if(json.get_child_optional("browserState")) {
      browser_session::fields(json,{"url","task_id","library","browserState","path","received","total"});
      if(json.get<std::string>("library",library)!=library)throw std::runtime_error("library changed");
      auto url=browser_session::text(json,"url",8192);
      task_id=unsigned(browser_bridge::handoff(browser_bridge::wide(url),browser_bridge::wide(bytes),cls));
      accepted=task_id>0;
    } else if(json.get_child_optional("task_id")) {
      browser_session::fields(json,{"task_id","library","withdraw"});
      if(auto token=json.get_optional<std::string>("library");token && *token!=library)
        throw std::runtime_error("task library changed");
      auto value=json.get<std::string>("task_id");
      if(value.empty()||value.size()>9||value.find_first_not_of("0123456789")!=value.npos)throw std::runtime_error("invalid task id");
      task_id=std::stoul(value);query=true;if(json.get<bool>("withdraw",false)) {
        auto target=FindWindowW(cls.c_str(),nullptr);
        if(!task_id || !browser_bridge::qt_target(target))throw std::runtime_error("no desktop");
        status=unsigned(browser_bridge::exchange(target,std::to_wstring(task_id),0x48425441));
      } else status=unsigned(browser_bridge::task_status(task_id,cls));
      accepted=true;
    } else if(json.get_child_optional("url")) {
      bool automatic=json.get<bool>("automatic",false);
      json.erase("automatic");
      auto request=browser_session::parse(json);
      if(automatic)json.put("automatic","1");
      std::ostringstream canonical;boost::property_tree::write_json(canonical,json,false);
      task_id=unsigned(browser_bridge::handoff(browser_bridge::wide(request.url),browser_bridge::wide(canonical.str()),cls));accepted=task_id>0;
    } else throw std::runtime_error("unsupported message");
  }catch(std::exception const&){}
  std::string result=accepted?"{\"accepted\":true}":"{\"accepted\":false,\"error\":\"handoff_rejected\"}";
  if(accepted)result="{\"accepted\":true,\"task_id\":"+std::to_string(task_id)+",\"status\":"+std::to_string(status)+",\"library\":\""+library+"\"}";
  uint32_t size=uint32_t(result.size());std::cout.write(reinterpret_cast<char*>(&size),4);std::cout.write(result.data(),result.size());std::cout.flush();return accepted?0:1;
}
