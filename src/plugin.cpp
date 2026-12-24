#include "mt2fw/plugin.h"
#include "meter.h"
#include <windows.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace profiler {
namespace {
namespace fs=std::filesystem;
constexpr size_t row_count=8;
constexpr double recording_seconds=600;
const MT2FW_Host* host=nullptr;
uint64_t render_token=0;
fs::path data_root;
MT2FW_MT2_ServiceV1 service{};
bool service_ready=false,capturing=false,window_open=false,recording=false;
uint64_t epoch=0,dropped=0,view_until=0,retry_at=0,draw_at=0;
Meter meter;
Stats live;
std::unique_ptr<Stats> record;
Json view,result;            // view: the last full second. result: the finished recording.
std::string selected,status,problem;
std::array<std::string,row_count> row_mods;
struct LastErrorGuard {DWORD saved=GetLastError();~LastErrorGuard(){SetLastError(saved);}};

uint64_t clock_ns(){return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
std::string utf8(const fs::path& path){auto bytes=path.u8string();return {bytes.begin(),bytes.end()};}
Json request(const char* operation,const Json& args){
    static std::vector<char> output(4*1024*1024);
    const auto encoded=args.dump();
    const auto length=host->request(host->context,operation,encoded.c_str(),output.data(),output.size());
    if(!length||length>output.size())throw std::runtime_error(std::string("Framework gave no answer to ")+operation);
    const auto response=Json::parse(output.data(),output.data()+length-1);
    if(!response.value("ok",false))throw std::runtime_error(response.value("error",std::string("Framework request failed")));
    return response.at("result");
}
void log(const char* level,const std::string& message){
    try{request("log",{{"level",level},{"message",message}});}
    catch(const std::exception& error){OutputDebugStringA(("error: MT2 Profiler: "+message+"; logging failed: "+error.what()+"\n").c_str());}
}
void failure(const std::string& cause){if(problem==cause)return;problem=cause;log("error",cause);}

Section section(uint32_t id){
    MT2FW_MT2_Section value{};value.size=sizeof value;
    const auto code=service.section_read(service.context,id,&value);
    if(code!=MT2FW_MT2_OK)throw std::runtime_error("Section "+std::to_string(id)+" is unreadable: result "+std::to_string(code));
    value.owner[sizeof value.owner-1]=0;value.name[sizeof value.name-1]=0;return {value.owner,value.name};
}
void connect(){
    if(service_ready)return;
    const auto module=GetModuleHandleW(L"MT2Framework.dll");
    const auto query=module?reinterpret_cast<MT2FW_MT2_QueryServiceFn>(GetProcAddress(module,"MT2FW_MT2_QueryService")):nullptr;
    if(!query)throw std::runtime_error("This Framework has no profiling service. Update the MT2 Mod Framework.");
    const auto code=query(host,MT2FW_MT2_SERVICE_VERSION,&service,sizeof service);
    if(code!=MT2FW_MT2_OK)throw std::runtime_error("The Framework refused the profiling service: result "+std::to_string(code));
    meter.lookup=section;service_ready=true;
}
void start_capture(){
    connect();const auto code=service.capture_start(service.context,65536,&epoch);
    if(code==MT2FW_MT2_BUSY)throw std::runtime_error("Another mod is recording. Measuring starts when it stops.");
    if(code!=MT2FW_MT2_OK)throw std::runtime_error("The Framework did not start measuring: result "+std::to_string(code));
    capturing=true;dropped=0;meter.restart();live={};view=Json();view_until=clock_ns()+1000000000;problem.clear();
}
void stop_capture(){
    capturing=false;const auto code=service.capture_stop(service.context);
    if(code!=MT2FW_MT2_OK)throw std::runtime_error("The Framework did not stop measuring: result "+std::to_string(code));
}
void finish_recording(const char* reason){
    recording=false;result=record->snapshot(meter.names());record.reset();result["stopped_by"]=reason;selected.clear();
    status=std::string(reason)+" Recorded "+number(result["seconds"],1)+" s.";
    std::string line="Recording finished: "+number(result["seconds"],1)+" s, "+number(result["fps"],1)+" FPS, mods "+number(result["mods_ms"])+" ms per frame";
    for(const auto& mod:result["mods"])line+="; "+mod["id"].get<std::string>()+" "+number(mod["ms_per_frame"],3)+" ms, worst frame "+number(mod["worst_frame_ms"])+" ms";
    log("info",line);
}
void measure(){
    const auto now=clock_ns();
    if(!capturing){
        if((!window_open&&!recording)||now<retry_at)return;
        retry_at=now+1000000000;start_capture();
        return;
    }
    if(!window_open&&!recording){stop_capture();return;}
    static std::array<MT2FW_MT2_TraceEvent,1024> events;
    const auto thread=uint64_t(GetCurrentThreadId());
    for(int batch=0;batch<128;++batch){
        MT2FW_MT2_TraceStatus state{};state.size=sizeof state;
        const auto code=service.capture_read(service.context,events.data(),uint32_t(events.size()),&state);
        if(code!=MT2FW_MT2_OK||state.epoch!=epoch){capturing=false;throw std::runtime_error("The Framework stopped the measurement: result "+std::to_string(code));}
        if(state.dropped!=dropped){dropped=state.dropped;meter.lost();}
        for(uint32_t i=0;i<state.written;++i)meter.event(events[i],thread);
        if(!state.queued)break;
    }
    Frame frame;
    if(!meter.close(now,frame))return;
    live.add(frame,meter.names());
    if(record){record->add(frame,meter.names());if(record->seconds()>=recording_seconds||record->full())finish_recording("Stopped at the 10 minute limit.");}
    if(now>=view_until){
        view_until=now+1000000000;view=live.snapshot(meter.names());
        if(!meter.automatic())failure("This Framework version does not measure mods. Update the MT2 Mod Framework.");
        live={};
    }
}
void write_file(const fs::path& path,const std::string& bytes){
    if(fs::exists(path))throw std::runtime_error("The report exists already: "+utf8(path));
    {std::ofstream stream(path,std::ios::binary);stream<<bytes;stream.close();if(!stream)throw std::runtime_error("Cannot write "+utf8(path));}
    std::ifstream stream(path,std::ios::binary);const std::string actual((std::istreambuf_iterator<char>(stream)),{});
    if(actual!=bytes)throw std::runtime_error("The written file differs: "+utf8(path));
}
void save_report(){
    std::array<char,32> name{};const auto now=std::time(nullptr);std::tm local{};
    if(localtime_s(&local,&now)||!std::strftime(name.data(),name.size(),"%Y%m%d-%H%M%S",&local))throw std::runtime_error("Cannot read the local time");
    const auto folder=data_root/"reports";fs::create_directories(folder);
    result["schema"]=2;result["profiler_version"]=PROFILER_VERSION;result["recorded_at"]=name.data();
    write_file(folder/(std::string(name.data())+".json"),result.dump(1)+"\n");
    write_file(folder/(std::string(name.data())+".md"),markdown(result));
    status="Report saved: "+utf8(folder/(std::string(name.data())+".md"));log("info",status);
}
void clicked(const std::string& id){
    if(id=="record"){
        if(recording)finish_recording("Recording stopped.");
        else {if(!capturing)start_capture();result=Json();selected.clear();record=std::make_unique<Stats>();recording=true;status="Recording. You can close this window and play.";log("info","Recording started");}
    }else if(id=="save")save_report();
    else if(id=="live"){result=Json();selected.clear();status.clear();}
    else if(id=="back")selected.clear();
    else if(id.starts_with("row")){const auto index=size_t(id.at(3)-'0');if(selected.empty()&&index<row_count)selected=row_mods[index];}
    else throw std::runtime_error("Unknown button: "+id);
}
std::string shorten(std::string text,size_t limit){
    if(text.size()<=limit)return text;
    size_t end=limit-3;while(end&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)--end;
    text.resize(end);return text+"...";
}
std::string verdict(const Json& data,bool& bad){
    bad=false;
    const Json* top=nullptr;const Json* peak=nullptr;
    for(const auto& mod:data["mods"])if(mod["id"]!=own_id){
        if(!top)top=&mod;
        if(!peak||mod["worst_frame_ms"]>(*peak)["worst_frame_ms"])peak=&mod;
    }
    if(!top)return "No other mod ran code.";
    const double cost=(*top)["ms_per_frame"];const auto id=shorten((*top)["id"],40);
    if(cost>=2){bad=true;return id+" costs "+number(cost,1)+" ms per frame, "+number(cost/16.667*100,0)+"% of a frame at 60 FPS.";}
    if((*peak)["worst_frame_ms"].get<double>()>=8){bad=true;return shorten((*peak)["id"],40)+" took "+number((*peak)["worst_frame_ms"],1)+" ms in one frame. That can be a visible stutter.";}
    if(cost>=0.5)return id+" is noticeable with "+number(cost,2)+" ms per frame.";
    return "No mod slows the game down. All mods together: "+number(data["mods_ms"])+" ms per frame.";
}
Json widgets(){
    Json out=Json::array();
    const auto put=[&](const char* type,const std::string& id,int x,int y,int width,int height,const std::string& text,bool visible=true,int size=16)->Json&{
        out.push_back({{"type",type},{"id",id},{"x",x},{"y",y},{"width",width},{"height",height},{"text",shorten(text,1000)},{"visible",visible},{"size",size}});return out.back();};
    const Json& data=result.is_null()?view:result;const bool ready=!data.is_null();
    bool bad=false;const auto verdict_text=ready?verdict(data,bad):std::string("Measuring...");
    put("text","headline",20,14,720,32,ready?number(data["fps"],0)+" FPS, "+number(data["frame_ms"]["average"],1)+" ms per frame"+(recording?"  -  Recording":result.is_null()?"":"  -  Recorded result"):"",true,24);
    put("text","verdict",20,50,720,24,verdict_text,!bad);
    put("text","verdict_bad",20,50,720,24,verdict_text,bad)["tone"]="error";
    const Json* rows=nullptr;
    if(ready){rows=&data["mods"];if(!selected.empty()){rows=nullptr;for(const auto& mod:data["mods"])if(mod["id"]==selected)rows=&mod["sections"];}}
    put("text","head_name",24,88,350,20,selected.empty()?"Mod":selected,true,14)["tone"]="muted";
    put("text","head_cost",384,88,200,20,"Per frame",true,14)["tone"]="muted";
    put("text","head_worst",620,88,120,20,"Worst frame",true,14)["tone"]="muted";
    for(size_t i=0;i<row_count;++i){
        const auto n=std::to_string(i);const int y=112+int(i)*34;const bool shown=rows&&i<rows->size();std::string name,cost,worst,bar="assets/bar_00.png";row_mods[i].clear();
        if(shown){const auto& row=(*rows)[i];const double value=row["ms_per_frame"];
            if(selected.empty()){row_mods[i]=row["id"];name=row_mods[i]==own_id?row_mods[i]+" (this window)":row_mods[i];}else name=readable(row["name"]);
            cost=number(value,value<0.1?3:2)+" ms";worst=number(row["worst_frame_ms"])+" ms";
            // Square root: 0.1 ms is still visible and 8 ms, half a frame at 60 FPS, fills the bar.
            char file[32]{};std::snprintf(file,sizeof file,"assets/bar_%02d.png",(std::min)(20,int(std::sqrt(value/8)*20+0.5)));bar=file;}
        put("button","row"+n,20,y,350,30,shorten(name,46),shown,14)["style"]="row";
        put("image","bar"+n,384,y+8,120,14,"",shown)["path"]=bar;
        put("text","cost"+n,514,y+5,100,22,cost,shown);put("text","worst"+n,620,y+5,120,22,worst,shown);
    }
    std::string details;
    if(ready){
        details="Slowest 1 percent of frames: "+number(data["fps_low_1_percent"],0)+" FPS. Game update without mods: "+number(data["game_update_ms"])+" ms.";
        if(rows&&rows->size()>row_count)details+=" "+std::to_string(rows->size()-row_count)+" more rows are in the report.";
        if(data["stutters"].empty())details+="\nNo stutter.";
        else {const auto& s=data["stutters"][0];details+="\nLongest stutter: "+number(s["frame_ms"],0)+" ms, "+(s["mod"].is_null()?std::string("not caused by measured mod code."):"mostly "+s["mod"].get<std::string>()+", "+readable(s["section"])+".");}
    }
    put("text","details",20,392,720,48,details,true,14)["tone"]="muted";
    put("button","record",20,448,180,34,recording?"Stop recording":"Start recording");
    put("button","save",210,448,150,34,"Save report",!result.is_null());
    put("button","live",370,448,150,34,"Back to live",!result.is_null());
    put("button","back",590,448,150,34,"All mods",!selected.empty());
    put("text","status",20,492,720,40,status,problem.empty(),14);
    put("text","problem",20,492,720,40,problem,!problem.empty(),14)["tone"]="error";
    return out;
}
void MT2FW_CALL render(void*,const char*,size_t){
    LastErrorGuard last_error;
    try{measure();}catch(const std::exception& error){failure(error.what());}
    try{
        if(request("ui.app",{{"id","main"},{"title","MT2 Profiler"}}).value("open_requested",false)){window_open=true;draw_at=0;}
        // The game keeps the window on screen between calls. Ten updates per second keep the own cost low.
        if(!window_open||clock_ns()<draw_at)return;
        draw_at=clock_ns()+100000000;
        const auto answer=request("ui.native",{{"id","main"},{"open",true},{"width",760},{"height",544},{"widgets",widgets()}});
        if(!answer.value("ready",false))return;
        window_open=answer.value("open",true);
        for(const auto& id:answer.at("clicked")){problem.clear();draw_at=0;clicked(id.get<std::string>());}
    }catch(const std::exception& error){failure(error.what());}
}
}
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginQuery(MT2FW_PluginInfo* info){
    if(!info||info->size<sizeof(*info)||info->abi_version!=MT2FW_ABI_VERSION)return 0;
    info->id=profiler::own_id;info->version=PROFILER_VERSION;return 1;
}
extern "C" MT2FW_EXPORT int MT2FW_CALL MT2FW_PluginLoad(const MT2FW_Host* api){
    using namespace profiler;
    if(!api||api->size<sizeof(*api)||api->abi_version!=MT2FW_ABI_VERSION||!api->request||!api->subscribe||!api->unsubscribe)return 0;
    host=api;
    try{
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&MT2FW_PluginLoad),&module))throw std::runtime_error("Cannot identify the profiler module");
        std::vector<wchar_t> filename(32768);const auto length=GetModuleFileNameW(module,filename.data(),DWORD(filename.size()));
        if(!length||length>=filename.size())throw std::runtime_error("Cannot identify the profiler folder");
        const auto directory=fs::path(filename.data()).parent_path();
        if(directory.filename()!=L"doodesch.profiler"||directory.parent_path().filename()!=L"mods")throw std::runtime_error("Install the Profiler in mods/doodesch.profiler of the Framework profile");
        data_root=directory.parent_path().parent_path()/"data"/own_id;
        render_token=host->subscribe(host->context,"render",render,nullptr);
        if(!render_token)throw std::runtime_error("The Framework refused the render callback");
        return 1;
    }catch(const std::exception& error){log("error",std::string("Load failed: ")+error.what());host=nullptr;return 0;}
}
// The Framework retires the service context before this call, which also ends a running capture.
extern "C" MT2FW_EXPORT void MT2FW_CALL MT2FW_PluginShutdown(){
    using namespace profiler;
    if(host&&render_token)host->unsubscribe(host->context,render_token);
    render_token=0;host=nullptr;record.reset();
}
