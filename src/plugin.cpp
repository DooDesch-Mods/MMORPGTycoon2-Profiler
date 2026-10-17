#include "mt2fw/plugin.h"
#include "recorder.h"
#include "raw_feed.h"
#include <objbase.h>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace profiler {
namespace {
using Json=nlohmann::json;
namespace fs=std::filesystem;
const MT2FW_Host* host=nullptr;
uint64_t update_token=0,render_token=0;
DWORD owner_thread=0;
fs::path data_root;
std::mutex state_gate,engine_gate;
std::condition_variable wake;
std::thread writer;
bool closing=false,window_open=false,export_pending=false;
std::deque<std::string> commands;
std::string export_bytes,export_id,last_error,last_export;
uint64_t repeated_errors=0;
Json view={{"state","idle"}},owner;
std::unique_ptr<capture::Scope> interval;
RawFeed raw_feed;
bool reported_stop=false;
struct LastErrorGuard {DWORD saved=GetLastError();~LastErrorGuard(){SetLastError(saved);}};

std::string utf8(const fs::path& path){auto bytes=path.u8string();return {bytes.begin(),bytes.end()};}
Json request(const char* operation,const Json& args){
    thread_local std::vector<char> output(4*1024*1024);
    const auto encoded=args.dump();
    const auto length=host->request(host->context,operation,encoded.c_str(),output.data(),output.size());
    if(!length||length>output.size())throw std::runtime_error(std::string("Framework response unavailable for ")+operation+"; operation was not replayed");
    const auto response=Json::parse(output.data(),output.data()+length-1);
    if(!response.value("ok",false))throw std::runtime_error(response.value("error",std::string("Framework request failed")));
    return response.at("result");
}
void failure(const std::string& cause){
    uint64_t previous_repeats=0;
    {std::lock_guard lock(state_gate);if(last_error==cause){++repeated_errors;return;}previous_repeats=repeated_errors;repeated_errors=0;last_error=cause;}
    const auto text="error: MT2 Profiler: "+cause+"\n";OutputDebugStringA(text.c_str());
    if(host){
        try{request("log",{{"level","error"},{"message",cause+(previous_repeats?"; previous error repeated "+std::to_string(previous_repeats)+" times":"")}});}
        catch(const std::exception& error){OutputDebugStringA((text+"error: Framework error logging failed: "+error.what()+"\n").c_str());}
    }
}
std::string token(){
    GUID id{};const auto result=CoCreateGuid(&id);
    if(FAILED(result))throw std::runtime_error("Capture UUID creation failed: "+std::to_string(result));
    char output[37]{};
    std::snprintf(output,sizeof output,"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        id.Data1,unsigned(id.Data2),unsigned(id.Data3),unsigned(id.Data4[0]),unsigned(id.Data4[1]),
        unsigned(id.Data4[2]),unsigned(id.Data4[3]),unsigned(id.Data4[4]),unsigned(id.Data4[5]),unsigned(id.Data4[6]),unsigned(id.Data4[7]));
    return output;
}
Json process_owner(){
    FILETIME created{},exited{},kernel{},user{};
    if(!GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user))throw std::runtime_error("Process identity read failed: Windows "+std::to_string(GetLastError()));
    return {{"pid",GetCurrentProcessId()},{"process_creation_filetime",(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime},
            {"game_thread_id",GetCurrentThreadId()},{"mod_id","doodesch.profiler"},{"mod_version","0.1.0"},
            {"source","framework_update_intervals"},{"peer_id",nullptr},{"run_id",nullptr}};
}
void enqueue(const std::string& operation){
    std::lock_guard lock(state_gate);
    if(closing)throw std::runtime_error("Profiler is shutting down");
    if(commands.size()>=8)throw std::runtime_error("Profiler command queue is full (8); pending commands retained");
    commands.push_back(operation);
}
void write_new(const fs::path& path,const std::string& bytes){
    const auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)throw std::runtime_error("Create export failed: Windows "+std::to_string(GetLastError()));
    DWORD written=0;
    const bool wrote=WriteFile(handle,bytes.data(),DWORD(bytes.size()),&written,nullptr)!=FALSE;
    const auto write_error=wrote?0:GetLastError();
    const bool flushed=wrote&&written==bytes.size()&&FlushFileBuffers(handle)!=FALSE;
    const auto flush_error=flushed?0:GetLastError();
    const bool closed=CloseHandle(handle)!=FALSE;
    const auto close_error=closed?0:GetLastError();
    if(!wrote||written!=bytes.size()||!flushed||!closed)throw std::runtime_error("Export write failed; partial file retained: bytes="+std::to_string(written)+"/"+std::to_string(bytes.size())+" write="+std::to_string(write_error)+" flush="+std::to_string(flush_error)+" close="+std::to_string(close_error));
    std::ifstream readback(path,std::ios::binary);
    const std::string actual((std::istreambuf_iterator<char>(readback)),std::istreambuf_iterator<char>());
    if(readback.bad()||actual!=bytes)throw std::runtime_error("Export readback differs; file retained for inspection");
}
void writer_loop(){
    while(true){
        std::string bytes,id;
        {std::unique_lock lock(state_gate);wake.wait(lock,[]{return closing||!export_bytes.empty();});
            if(export_bytes.empty()&&closing)return;
            bytes=std::move(export_bytes);export_bytes.clear();id=export_id;}
        try{
            fs::create_directories(data_root/"captures");
            const auto path=data_root/"captures"/(id+".json");
            write_new(path,bytes);
            std::lock_guard lock(state_gate);last_export=utf8(path);export_pending=false;
        }catch(const std::exception& error){
            const std::string cause=std::string("Export ")+id+" failed: "+error.what();
            {std::lock_guard lock(state_gate);last_error=cause;export_pending=false;}
            OutputDebugStringA(("error: MT2 Profiler: "+cause+"\n").c_str());
        }
    }
}
void MT2FW_CALL update(void*,const char*,size_t){
    LastErrorGuard last_error_guard;
    try{
        std::lock_guard engine_lock(engine_gate);
        if(!owner_thread){owner_thread=GetCurrentThreadId();owner=process_owner();}
        if(owner_thread!=GetCurrentThreadId())throw std::runtime_error("Profiler update changed thread: measured="+std::to_string(GetCurrentThreadId())+" required="+std::to_string(owner_thread));
        raw_feed.connect(host);
        interval.reset();
        raw_feed.pump();
        if(!raw_feed.parse_error().empty())failure(raw_feed.parse_error());
        std::deque<std::string> pending;
        {std::lock_guard lock(state_gate);pending.swap(commands);}
        for(const auto& operation:pending){
            try{
            std::string error;
            if(operation=="start"){
                const Json args={{"capture_id",token()},{"max_frames",4096},{"max_seconds",60}};
                const bool accepted=raw_feed.available()?raw_feed.start(args,owner,error):capture::start(args,owner,error);
                if(!accepted)throw std::runtime_error(error);
                reported_stop=false;
                std::lock_guard lock(state_gate);last_error.clear();repeated_errors=0;last_export.clear();
            }else if(operation=="stop"){
                if(!capture::recorder)throw std::runtime_error("No capture has started");
                if(raw_feed.active())raw_feed.stop();
                else if(!capture::stop({{"capture_id",capture::recorder->token}},error))throw std::runtime_error(error);
            }else if(operation=="export"){
                if(!capture::recorder||capture::recorder->state!=capture::Recorder::State::Stopped)throw std::runtime_error("Stop the capture before exporting");
                auto result=capture::read();
                if(raw_feed.recording_mode())raw_feed.decorate(result,true);
                else result["instrumentation"]={{"multiplayer_sections","not instrumented"},{"native_stack_sampling","not available"},
                    {"update_interval","wall and same-thread CPU between successive Framework update callbacks; includes all work in that interval"}};
                const auto bytes=result.dump();
                if(bytes.size()>1024*1024)throw std::runtime_error("Capture export exceeds 1 MiB: measured="+std::to_string(bytes.size())+" required<=1048576; in-memory capture retained");
                std::lock_guard lock(state_gate);
                if(export_pending)throw std::runtime_error("A capture export is already pending; inspect its acknowledgement");
                if(last_export.ends_with(capture::recorder->token+".json"))throw std::runtime_error("Capture is already exported: "+last_export);
                export_pending=true;export_bytes=bytes;export_id=capture::recorder->token;wake.notify_one();
            }else throw std::runtime_error("Unknown profiler command: "+operation);
            }catch(const std::exception& error){failure("Command "+operation+": "+error.what());}
        }
        if(raw_feed.recording_mode())raw_feed.pump();
        else {capture::frame_boundary([]{return Json::object();});
            if(capture::recorder&&capture::recorder->active())interval=std::make_unique<capture::Scope>(0,"game_update_interval",true,true);}

        auto next=capture::summary();
        next["multiplayer_sections"]="not instrumented";
        if(raw_feed.recording_mode())raw_feed.decorate(next);
        if(capture::recorder&&capture::recorder->state==capture::Recorder::State::Stopped&&!reported_stop){
            reported_stop=true;const auto raw=capture::read();const auto& values=raw["frame_intervals_ns"];
            uint64_t total=0,maximum=0;for(const auto& value:values){const auto ns=value.get<uint64_t>();total+=ns;if(ns>maximum)maximum=ns;}
            next["mean_interval_ms"]=values.empty()?Json(nullptr):Json(double(total)/double(values.size())/1e6);
            next["max_interval_ms"]=double(maximum)/1e6;
            if(!raw["nodes"].empty())next["coarse_cpu"]=raw["nodes"][0];
            std::vector<Json> ranked;for(const auto& node:raw["nodes"])if(node.value("calls",uint64_t(0)))ranked.push_back(node);
            std::sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){return a.at("exclusive_ns").template get<uint64_t>()>b.at("exclusive_ns").template get<uint64_t>();});
            next["top_costs"]=Json::array();const auto updates=raw.value("completed_updates",uint64_t(0));
            for(size_t i=0;i<ranked.size()&&i<3;++i)next["top_costs"].push_back({{"name",ranked[i]["name"]},{"exclusive_ms_per_update",updates?double(ranked[i]["exclusive_ns"].get<uint64_t>())/double(updates)/1e6:0.0}});
        }
        {std::lock_guard lock(state_gate);
            if(view.value("capture_id",std::string())==next.value("capture_id",std::string()))
                for(const char* field:{"mean_interval_ms","max_interval_ms","coarse_cpu","top_costs"})if(!next.contains(field)&&view.contains(field))next[field]=view[field];
            view=std::move(next);}
    }catch(const std::exception& error){failure(std::string("Update: ")+error.what());}
}
void MT2FW_CALL render(void*,const char*,size_t){
    LastErrorGuard last_error_guard;
    try{
        auto app=request("ui.app",{{"id","main"},{"title","MT2 Profiler"}});
        if(app.value("open_requested",false))window_open=true;
        if(!window_open)return;
        Json snapshot;std::string error,exported;bool exporting=false;
        {std::lock_guard lock(state_gate);snapshot=view;error=last_error;exported=last_export;exporting=export_pending;if(repeated_errors)error+=" ("+std::to_string(repeated_errors)+" repeats)";}
        const auto state=snapshot.value("state",std::string("idle"));
        const bool active=state=="recording"||state=="stop_requested"||state=="pending";
        Json widgets=Json::array();
        auto item=[&](const char* type,const char* id,int x,int y,int width,int height,const std::string& text,bool disabled=false){
            auto bounded=text;
            if(bounded.size()>1000){size_t end=997;while(end>0&&(static_cast<unsigned char>(bounded[end])&0xc0)==0x80)--end;bounded.resize(end);bounded+="...";}
            widgets.push_back({{"type",type},{"id",id},{"x",x},{"y",y},{"width",width},{"height",height},{"text",bounded},{"visible",true},{"disabled",disabled},{"size",16}});
        };
        item("button","start",20,20,160,36,"Start capture",active||exporting);
        item("button","stop",196,20,160,36,"Stop capture",!active);
        item("button","export",372,20,170,36,exporting?"Exporting...":"Export capture",state!="stopped"||exporting||!exported.empty());
        std::string label=state=="idle"?"Ready":state=="pending"?"Starting...":state=="recording"?"Recording":state=="stop_requested"?"Stopping...":"Capture complete";
        item("text","state",20,82,600,30,label);
        item("text","count",20,124,600,28,"Updates: "+std::to_string(snapshot.value("completed_updates",uint64_t(0)))+" | Raw records dropped: "+std::to_string(snapshot.value("events_dropped",uint64_t(0))));
        const auto mean=snapshot.value("mean_interval_ms",Json());
        item("text","wall",20,164,600,28,mean.is_number()?"Mean update interval: "+std::to_string(mean.get<double>())+" ms":active?"Measuring update intervals":"Nothing recorded yet");
        std::string cpu="Thread CPU: no completed capture";
        if(snapshot.contains("coarse_cpu")){
            const auto& data=snapshot["coarse_cpu"];const auto samples=data.value("cpu_samples",uint64_t(0));
            cpu=samples?"Thread CPU: "+std::to_string(double(data.value("cpu_ns",uint64_t(0)))/double(samples)/1e6)+" ms/interval":"Thread CPU unavailable";
            cpu+=" | Errors: "+std::to_string(data.value("cpu_failed",uint64_t(0)));
        }
        item("text","cpu",20,204,600,50,cpu);
        std::string scope="Measured: game-thread update intervals and CPU.\nMultiplayer sections are not instrumented in this mode.\nNative stack sampling is unavailable.";
        if(snapshot.contains("raw_feed")){const auto& feed=snapshot["raw_feed"];scope="Native sections: "+std::to_string(snapshot.value("named_sections",size_t(0)))+" | Incomplete frames: "+std::to_string(feed.value("incomplete_frames_excluded",uint64_t(0)))+"\n";
            if(snapshot.contains("top_costs"))for(const auto& row:snapshot["top_costs"]){auto name=row.at("name").get<std::string>();if(name.size()>48){size_t end=45;while(end>0&&(static_cast<unsigned char>(name[end])&0xc0)==0x80)--end;name.resize(end);name+="...";}scope+=name+": "+std::to_string(row.at("exclusive_ms_per_update").get<double>())+" ms self time/update\n";}
            else scope+="Recording named native sections.\nThread CPU is unavailable in this mode.";}
        item("text","scope",20,270,600,120,scope);
        item("text","bounds",20,400,600,46,"Stops after 60 seconds or 4096 updates.\nExport includes a limited raw prefix and all measured intervals.");
        item("text","export_path",20,454,600,58,exported.empty()?"No export confirmed yet":"Export confirmed: "+exported);
        item("text","error",20,522,600,72,error);
        auto result=request("ui.native",{{"id","main"},{"open",window_open},{"width",640},{"height",610},{"widgets",std::move(widgets)}});
        if(!result.value("ready",false))return;
        window_open=result.value("open",window_open);
        for(const auto& clicked:result.at("clicked"))enqueue(clicked.get<std::string>());
    }catch(const std::exception& error){failure(std::string("Render: ")+error.what());}
}
}
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginQuery(MT2FW_PluginInfo* info){
    if(!info||info->size<sizeof(*info)||info->abi_version!=MT2FW_ABI_VERSION)return 0;
    info->id="doodesch.profiler";info->version="0.1.0";return 1;
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginLoad(const MT2FW_Host* api){
    using namespace profiler;
    if(!api||api->size<sizeof(*api)||api->abi_version!=MT2FW_ABI_VERSION||!api->request||!api->subscribe||!api->unsubscribe)return 0;
    host=api;
    try{
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&MT2FW_PluginLoad),&module))throw std::runtime_error("Cannot identify profiler module");
        wchar_t filename[32768]{};const auto length=GetModuleFileNameW(module,filename,DWORD(std::size(filename)));
        if(!length||length>=std::size(filename))throw std::runtime_error("Cannot identify profiler directory");
        const auto directory=fs::path(filename).parent_path();
        if(directory.filename()!=L"doodesch.profiler"||directory.parent_path().filename()!=L"mods")throw std::runtime_error("Install in profile mods/doodesch.profiler");
        data_root=directory.parent_path().parent_path()/"data/doodesch.profiler";
        update_token=host->subscribe(host->context,"update",update,nullptr);
        render_token=host->subscribe(host->context,"render",render,nullptr);
        if(!update_token||!render_token)throw std::runtime_error("Profiler callback registration failed");
        writer=std::thread(writer_loop);return 1;
    }catch(const std::exception& error){
        failure(std::string("Load: ")+error.what());
        if(update_token)host->unsubscribe(host->context,update_token);
        if(render_token)host->unsubscribe(host->context,render_token);
        update_token=render_token=0;host=nullptr;return 0;
    }
}
extern "C" MT2FW_EXPORT void MT2FW_CALL MT2FW_PluginShutdown(){
    using namespace profiler;
    try{
        {std::lock_guard engine_lock(engine_gate);raw_feed.retired();}
        if(host){if(update_token)host->unsubscribe(host->context,update_token);if(render_token)host->unsubscribe(host->context,render_token);}
        {std::lock_guard engine_lock(engine_gate);if(interval){interval->abandon();interval.reset();}}
        {std::lock_guard lock(state_gate);closing=true;wake.notify_one();}
        if(writer.joinable())writer.join();
        update_token=render_token=0;host=nullptr;
    }catch(const std::exception& error){OutputDebugStringA((std::string("error: MT2 Profiler shutdown failed: ")+error.what()+"\n").c_str());}
}
