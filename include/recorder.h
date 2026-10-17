#pragma once
#include "nlohmann/json.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace profiler::capture {
using json=nlohmann::json;
inline constexpr size_t section_limit=96,node_limit=256,event_limit=2048,frame_limit=4096;
inline uint64_t wall_now(){return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
struct Cpu {uint64_t ns=0;uint32_t error=0;bool valid=false;};
inline Cpu thread_cpu(){
#ifdef _WIN32
    const auto incoming=GetLastError();
    FILETIME created{},exited{},kernel{},user{};
    const bool valid=GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user)!=FALSE;
    const auto error=valid?0:GetLastError();
    const auto ticks=[](FILETIME value){return (uint64_t(value.dwHighDateTime)<<32)|value.dwLowDateTime;};
    SetLastError(incoming);
    return {(ticks(kernel)+ticks(user))*100,error,valid};
#else
    return {0,1,false};
#endif
}
struct Scope;
struct Node {
    uint16_t parent=0,section=0;
    const char* name="";
    std::array<uint16_t,section_limit> children{};
    uint64_t calls=0,inclusive_ns=0,exclusive_ns=0,max_ns=0,cpu_ns=0,cpu_samples=0,cpu_failed=0;
    uint32_t first_cpu_error=0;
};
struct Event {uint64_t start_ns=0,wall_ns=0,cpu_ns=0;uint32_t frame=0;uint16_t node=0;bool cpu_valid=false;};
struct Recorder {
    enum class State {Pending,Recording,StopRequested,Stopped};
    State state=State::Pending;
    std::string token,reason;
    json owner,baseline,counter_end;
    uint64_t started=0,ended=0,last_boundary=0,max_ns=0,frames=0,event_count=0,events_dropped=0,nodes_dropped=0;
    uint64_t boundary_errors=0,clock_errors=0;
    size_t node_count=1,interval_count=0,max_frames=0;
    std::array<Node,node_limit> nodes{};
    std::array<Event,event_limit> events{};
    std::array<uint64_t,frame_limit> intervals{};
    bool retain_spans=true;
    Scope* top=nullptr;
    uint64_t (*wall)()=wall_now;
    Cpu (*cpu)()=thread_cpu;
    bool active()const{return state==State::Recording||state==State::StopRequested;}
    const char* state_name()const{
        switch(state){case State::Pending:return "pending";case State::Recording:return "recording";
        case State::StopRequested:return "stop_requested";default:return "stopped";}
    }
    json summary()const{return {{"schema",1},{"capture_id",token},{"state",state_name()},{"stop_reason",reason},
        {"owner",owner},{"started_monotonic_ns",started},{"ended_monotonic_ns",ended},{"completed_updates",frames},
        {"events_retained",event_count},{"events_dropped",events_dropped},{"nodes_dropped",nodes_dropped},
        {"boundary_errors",boundary_errors},{"clock_errors",clock_errors},
        {"scope_complete",nodes_dropped==0&&boundary_errors==0&&clock_errors==0},
        {"max_frames",max_frames},{"max_duration_ns",max_ns},{"max_events",event_limit},{"max_nodes",node_limit}};}
};
inline thread_local std::unique_ptr<Recorder> recorder;
struct Scope {
    Recorder* r=nullptr;
    Scope* parent=nullptr;
    uint16_t node=0;
    uint64_t start=0,child_ns=0;
    Cpu cpu_start;
    bool cpu_enabled=false,frame_root=false;
    // Names are producer-owned static literals, valid through capture export.
    Scope(size_t section,const char* name,bool coarse_cpu=false,bool update=false){
        if(!recorder||!recorder->active())return;
        r=recorder.get();parent=r->top;frame_root=update;cpu_enabled=coarse_cpu;
        uint16_t parent_node=0;if(parent)parent_node=parent->node;
        if(section>=section_limit||parent_node==UINT16_MAX)node=UINT16_MAX;
        else {
            auto& child=r->nodes[parent_node].children[section];
            if(!child){
                if(r->node_count==node_limit)node=uint16_t(UINT16_MAX);
                else {child=uint16_t(r->node_count++);auto& n=r->nodes[child];n.parent=parent_node;n.section=uint16_t(section);n.name=name;}
            }
            if(node!=UINT16_MAX)node=child;
        }
        if(node==UINT16_MAX)++r->nodes_dropped;
        start=r->wall();
        if(cpu_enabled)cpu_start=r->cpu();
        r->top=this;
    }
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
    void abandon()noexcept{if(r){r->top=parent;r=nullptr;}}
    ~Scope(){
        if(!r)return;
        const auto cpu_end=cpu_enabled?r->cpu():Cpu{};
        const auto end=r->wall();
        if(end<start)++r->clock_errors;
        const auto elapsed=end>=start?end-start:0;
        const bool cpu_valid=cpu_enabled&&cpu_start.valid&&cpu_end.valid&&cpu_end.ns>=cpu_start.ns;
        const auto cpu_ns=cpu_valid?cpu_end.ns-cpu_start.ns:0;
        if(node!=UINT16_MAX){
            auto& n=r->nodes[node];++n.calls;n.inclusive_ns+=elapsed;n.exclusive_ns+=elapsed>=child_ns?elapsed-child_ns:0;
            if(elapsed>n.max_ns)n.max_ns=elapsed;
            if(cpu_valid){n.cpu_ns+=cpu_ns;++n.cpu_samples;}
            else if(cpu_enabled){++n.cpu_failed;if(!n.first_cpu_error)n.first_cpu_error=cpu_start.error?cpu_start.error:cpu_end.error;}
            if(r->retain_spans){
                if(r->event_count<event_limit)r->events[r->event_count++]={start-r->started,elapsed,cpu_ns,uint32_t(r->frames),node,cpu_valid};
                else ++r->events_dropped;
            }
        }
        if(parent)parent->child_ns+=elapsed;
        r->top=parent;
        if(frame_root)++r->frames;
    }
};
inline bool valid_token(const std::string& token){
    if(token.size()!=36)return false;
    for(size_t i=0;i<token.size();++i){const char c=token[i];if(i==8||i==13||i==18||i==23){if(c!='-')return false;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;}
    return true;
}
inline bool start(const json& args,const json& owner,std::string& error){
    if(!args.is_object()||args.size()!=3||!args.contains("capture_id")||!args.contains("max_frames")||!args.contains("max_seconds")||
       !args["capture_id"].is_string()||!valid_token(args["capture_id"].get<std::string>())||
       !args["max_frames"].is_number_integer()||!args["max_seconds"].is_number_integer()){
        error="profiler start requires lowercase UUID capture_id and integer max_frames/max_seconds";return false;
    }
    const auto frames=args["max_frames"].get<uint64_t>(),seconds=args["max_seconds"].get<uint64_t>();
    if(!frames||frames>frame_limit||!seconds||seconds>120){error="profiler bounds require max_frames=1..4096 and max_seconds=1..120";return false;}
    const auto token=args["capture_id"].get<std::string>();
    if(recorder){
        if(recorder->token==token){
            if(recorder->max_frames!=frames||recorder->max_ns!=seconds*1000000000ULL||recorder->owner!=owner){error="profiler capture_id already has different parameters or owner";return false;}
            error.clear();return true;
        }
        if(recorder->state!=Recorder::State::Stopped){error="profiler capture is already pending or recording; stop and read its capture_id first";return false;}
    }
    recorder=std::make_unique<Recorder>();recorder->token=token;recorder->owner=owner;
    recorder->max_frames=size_t(frames);recorder->max_ns=seconds*1000000000ULL;error.clear();return true;
}
inline bool match(const json& args,std::string& error){
    if(!args.is_object()||args.size()!=1||!args.contains("capture_id")||!args["capture_id"].is_string()||!recorder||args["capture_id"]!=recorder->token){
        error="profiler capture_id does not match the retained capture on this game thread";return false;}
    return true;
}
inline bool stop(const json& args,std::string& error){
    if(!match(args,error))return false;
    auto& r=*recorder;
    if(r.state==Recorder::State::Pending){r.state=Recorder::State::Stopped;r.reason="cancelled_before_first_update";}
    else if(r.active()){r.state=Recorder::State::StopRequested;r.reason="requested";}
    error.clear();return true;
}
// Called before Update's timing scope, so every retained Update and nested scope
// belongs wholly to one capture. Commands only arm a transition at this boundary.
template<class Snapshot> inline void frame_boundary(Snapshot counters){
    if(!recorder)return;
    auto& r=*recorder;
    if(r.state==Recorder::State::Stopped)return;
    const auto now=r.wall();
    if(r.state==Recorder::State::Pending){r.baseline=counters();r.started=now;r.last_boundary=now;r.state=Recorder::State::Recording;return;}
    if(r.top){++r.boundary_errors;return;}
    if(now<r.last_boundary){++r.clock_errors;return;}
    if(r.interval_count<frame_limit)r.intervals[r.interval_count++]=now-r.last_boundary;
    r.last_boundary=now;
    if(r.state==Recorder::State::StopRequested||r.frames>=r.max_frames||now-r.started>=r.max_ns){
        if(r.state!=Recorder::State::StopRequested)r.reason=r.frames>=r.max_frames?"frame_limit":"duration_limit";
        r.ended=now;r.state=Recorder::State::Stopped;r.counter_end=counters();
    }
}
inline json summary(){return recorder?recorder->summary():json{{"schema",1},{"state","idle"}};}
inline json read(){
    if(!recorder)return summary();
    auto& r=*recorder;auto out=r.summary();
    if(r.state!=Recorder::State::Stopped)return out;
    out["definitions"]={
        {"mode","instrumented existing named scopes; no arbitrary native stack sampling"},
        {"inclusive_ns","wall time including nested named scopes; overlapping rows must not be added"},
        {"exclusive_ns","wall time minus immediate instrumented children; includes uninstrumented callees and profiler overhead"},
        {"cpu_ns","GetThreadTimes kernel+user delta only for coarse Update and Take; inclusive; failures explicit"},
        {"wall_minus_cpu","not scheduler Ready/Waiting attribution; other processes remain active"},
        {"raw_events","completed spans in completion order; bounded prefix; aggregate nodes continue after event cap"},
        {"counters","existing cumulative snapshots at boundary start/end; direct record counters are overlapping diagnostics, not tree children"}};
    out["nodes"]=json::array();out["events"]=json::array();out["frame_intervals_ns"]=json::array();
    for(size_t i=1;i<r.node_count;++i){const auto& n=r.nodes[i];out["nodes"].push_back({{"id",i},{"parent",n.parent},{"section",n.section},{"name",n.name},
        {"calls",n.calls},{"inclusive_ns",n.inclusive_ns},{"exclusive_ns",n.exclusive_ns},{"max_ns",n.max_ns},
        {"cpu_ns",n.cpu_ns},{"cpu_samples",n.cpu_samples},{"cpu_failed",n.cpu_failed},{"first_cpu_error",n.first_cpu_error}});}
    for(size_t i=0;i<r.event_count;++i){const auto& e=r.events[i];out["events"].push_back({{"node",e.node},{"frame",e.frame},
        {"start_ns",e.start_ns},{"wall_ns",e.wall_ns},{"cpu_ns",e.cpu_ns},{"cpu_valid",e.cpu_valid}});}
    for(size_t i=0;i<r.interval_count;++i)out["frame_intervals_ns"].push_back(r.intervals[i]);
    out["counter_start"]=r.baseline;out["counter_end"]=r.counter_end;
    return out;
}
}
