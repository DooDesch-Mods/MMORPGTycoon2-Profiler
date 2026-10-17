#pragma once
#include "native_services.h"
#include "recorder.h"
#include <algorithm>
#include <cstring>
#include <new>
#include <type_traits>

namespace profiler {
// This consumer retains only a bounded raw artifact prefix. The Framework owns
// the sole transport queue; drain uses one small temporary transfer array.
class RawFeed {
    static constexpr size_t depth_limit=64,raw_limit=2048;
    struct Section {uint32_t native=0;std::array<char,3*(MT2FW_MT2_ID_BYTES+MT2FW_MT2_NAME_BYTES)+2> label{};
        std::array<char,MT2FW_MT2_ID_BYTES> owner{};std::array<char,MT2FW_MT2_NAME_BYTES> name{};};
    struct Open {MT2FW_MT2_TraceEvent event{};alignas(capture::Scope) std::array<std::byte,sizeof(capture::Scope)> memory{};
        capture::Scope* scope(){return std::launder(reinterpret_cast<capture::Scope*>(memory.data()));}};
    struct Saved {uint64_t calls=0,inclusive=0,exclusive=0,maximum=0;};
    MT2FW_MT2_ServiceV1 api_{};
    capture::Recorder* owned_=nullptr;
    bool checked_=false,available_=false,started_=false,stopping_=false,frame_open_=false;
    uint64_t epoch_=0,thread_=0,last_sequence_=0,last_time_=0,last_drop_=0,frame_id_=0,frame_start_=0;
    uint64_t prior_valid_id_=0,prior_valid_start_=0,raw_count_=0,raw_dropped_=0,invalid_frames_=0,sequence_errors_=0,foreign_events_=0,outside_events_=0,interval_gaps_=0;
    uint64_t limit_frames_=0;
    size_t depth_=0,section_count_=1,saved_nodes_=0;
    std::array<Open,depth_limit> open_{};
    std::array<Section,capture::section_limit> sections_{};
    std::array<Saved,capture::node_limit> saved_{};
    std::array<MT2FW_MT2_TraceEvent,raw_limit> raw_{};
    std::string stop_reason_;
    std::string query_error_,first_parse_error_;
    inline static thread_local uint64_t event_time_=0;
    static uint64_t event_clock(){return event_time_;}
    capture::Recorder& recorder(){return *owned_;}
    uint16_t section(uint32_t native){
        for(size_t i=1;i<section_count_;++i)if(sections_[i].native==native)return uint16_t(i);
        if(section_count_==sections_.size())throw std::runtime_error("Raw feed named-section budget exceeded (95)");
        MT2FW_MT2_Section value{};value.size=sizeof(value);
        const auto result=api_.section_read(api_.context,native,&value);
        if(result!=MT2FW_MT2_OK)throw std::runtime_error("Raw feed section_read failed: section="+std::to_string(native)+" result="+std::to_string(result));
        if(value.size<sizeof(value)||value.id!=native||!std::memchr(value.owner,0,sizeof value.owner)||!std::memchr(value.name,0,sizeof value.name)||!value.owner[0]||!value.name[0])throw std::runtime_error("Raw feed section metadata lacks the requested ID or bounded owner/name");
        const auto encode=[](const char* input){std::string output;constexpr char hex[]="0123456789ABCDEF";
            for(const auto* p=reinterpret_cast<const unsigned char*>(input);*p;++p){const auto c=*p;
                if(c<32||c==127||c=='/'||c=='%'||c=='|'||c=='\\'||c=='`'){output+='%';output+=hex[c>>4];output+=hex[c&15];}
                else output+=char(c);}return output;};
        const std::string label=encode(value.owner)+":"+encode(value.name);
        const auto id=uint16_t(section_count_++);auto& stored=sections_[id];stored.native=native;
        std::memcpy(stored.label.data(),label.c_str(),label.size()+1);std::memcpy(stored.owner.data(),value.owner,sizeof value.owner);std::memcpy(stored.name.data(),value.name,sizeof value.name);return id;
    }
    void push(const MT2FW_MT2_TraceEvent& event,uint16_t local,const char* name,bool root){
        if(depth_==depth_limit)throw std::runtime_error("Raw feed nesting exceeds 64; frame is incomplete");
        auto& entry=open_[depth_++];entry.event=event;
        event_time_=event.nanoseconds;new(entry.memory.data())capture::Scope(local,name,false,root);
    }
    void pop(const MT2FW_MT2_TraceEvent& event){event_time_=event.nanoseconds;open_[--depth_].scope()->~Scope();}
    void rollback(){
        while(depth_){auto* scope=open_[--depth_].scope();scope->abandon();scope->~Scope();}
        auto& r=recorder();
        for(size_t i=0;i<r.node_count;++i){auto& node=r.nodes[i];const auto value=i<saved_nodes_?saved_[i]:Saved{};
            node.calls=value.calls;node.inclusive_ns=value.inclusive;node.exclusive_ns=value.exclusive;node.max_ns=value.maximum;}
        ++invalid_frames_;frame_open_=false;prior_valid_id_=0;prior_valid_start_=0;
    }
    void event(const MT2FW_MT2_TraceEvent& value,bool batch_loss){
        if(raw_count_<raw_.size())raw_[raw_count_++]=value;else ++raw_dropped_;
        if(value.epoch!=epoch_)throw std::runtime_error("Raw feed capture epoch mismatch");
        const bool sequence_bad=value.sequence!=last_sequence_+1;
        const bool time_bad=last_time_&&value.nanoseconds<last_time_;
        if(sequence_bad||time_bad){++sequence_errors_;if(frame_open_)rollback();}
        last_sequence_=value.sequence;last_time_=value.nanoseconds;
        if(value.thread!=thread_){++foreign_events_;return;}
        if(batch_loss){if(frame_open_)rollback();if(value.kind==MT2FW_MT2_FRAME_BEGIN)++invalid_frames_;return;}
        if(!frame_open_&&(recorder().frames>=recorder().max_frames||(value.nanoseconds>=recorder().started&&value.nanoseconds-recorder().started>=recorder().max_ns))){
            if(value.kind==MT2FW_MT2_FRAME_BEGIN)++limit_frames_;return;
        }
        if(value.kind==MT2FW_MT2_FRAME_BEGIN){
            if(frame_open_)rollback();
            if(!value.frame||value.token!=value.frame)throw std::runtime_error("Raw feed frame begin identity differs");
            auto& r=recorder();saved_nodes_=r.node_count;
            for(size_t i=0;i<saved_nodes_;++i){const auto& n=r.nodes[i];saved_[i]={n.calls,n.inclusive_ns,n.exclusive_ns,n.max_ns};}
            frame_id_=value.frame;frame_start_=value.nanoseconds;frame_open_=true;
            push(value,0,"native_game_update",true);return;
        }
        if(!frame_open_){++outside_events_;return;}
        if(value.frame!=frame_id_){rollback();return;}
        if(value.kind==MT2FW_MT2_SCOPE_BEGIN){
            const auto local=section(value.section);push(value,local,sections_[local].label.data(),false);return;
        }
        if(value.kind==MT2FW_MT2_SCOPE_END){
            const auto& top=open_[depth_-1].event;
            if(depth_<=1||top.token!=value.token||top.section!=value.section){rollback();return;}
            pop(value);return;
        }
        if(value.kind==MT2FW_MT2_FRAME_END){
            if(depth_!=1||value.token!=frame_id_){rollback();return;}
            pop(value);frame_open_=false;
            auto& r=recorder();
            if(prior_valid_id_&&frame_id_==prior_valid_id_+1&&frame_start_>=prior_valid_start_){
                if(r.interval_count<capture::frame_limit)r.intervals[r.interval_count++]=frame_start_-prior_valid_start_;
            }else if(prior_valid_id_)++interval_gaps_;
            prior_valid_id_=frame_id_;prior_valid_start_=frame_start_;return;
        }
        rollback();throw std::runtime_error("Raw feed kind is unknown: "+std::to_string(value.kind));
    }
    void finish(){
        if(frame_open_)rollback();
        auto& r=recorder();r.state=capture::Recorder::State::Stopped;r.reason=stop_reason_;r.ended=capture::wall_now();
        started_=false;stopping_=false;
    }
public:
    ~RawFeed(){if(frame_open_&&owned_)rollback();}
    bool available()const{return available_;}
    bool active()const{return started_;}
    bool recording_mode()const{return epoch_!=0;}
    const std::string& parse_error()const{return first_parse_error_;}
    void connect(const MT2FW_Host* host){
        if(checked_){if(!query_error_.empty())throw std::runtime_error(query_error_);return;}checked_=true;
        const auto module=GetModuleHandleW(L"MT2Framework.dll");
        if(!module)return;
        const auto query=reinterpret_cast<MT2FW_MT2_QueryServiceFn>(GetProcAddress(module,"MT2FW_MT2_QueryService"));
        if(!query)return;
        const auto result=query(host,MT2FW_MT2_SERVICE_VERSION,&api_,sizeof api_);
        if(result!=MT2FW_MT2_OK){query_error_="MT2 native service query failed: result="+std::to_string(result);throw std::runtime_error(query_error_);}
        if(api_.size<sizeof(api_)||api_.version!=MT2FW_MT2_SERVICE_VERSION||!api_.capture_start||!api_.capture_read||!api_.capture_stop||!api_.section_read){query_error_="MT2 native service returned an incomplete version-1 interface";throw std::runtime_error(query_error_);}
        available_=true;
    }
    bool start(const capture::json& args,const capture::json& owner,std::string& error){
        if(!available_){error="Native raw service is unavailable";return false;}
        if(started_||(capture::recorder&&capture::recorder->state!=capture::Recorder::State::Stopped)){error="A capture is already pending or recording";return false;}
        uint64_t epoch=0;const auto result=api_.capture_start(api_.context,8192,&epoch);
        if(result!=MT2FW_MT2_OK){error="Native capture_start failed: result="+std::to_string(result);return false;}
        if(!epoch){const auto stopped=api_.capture_stop(api_.context);error="Native capture_start acknowledged a zero epoch; capture_stop result="+std::to_string(stopped);return false;}
        bool accepted=false;
        try{accepted=capture::start(args,owner,error);}
        catch(const std::exception& problem){error=std::string("Recorder start failed: ")+problem.what();}
        if(!accepted){
            const auto stopped=api_.capture_stop(api_.context);
            if(stopped!=MT2FW_MT2_OK)error+="; native capture_stop failed result="+std::to_string(stopped);
            return false;
        }
        owned_=capture::recorder.get();epoch_=epoch;thread_=owner.at("game_thread_id").get<uint64_t>();started_=true;stopping_=false;
        last_sequence_=last_time_=last_drop_=raw_count_=raw_dropped_=invalid_frames_=sequence_errors_=foreign_events_=outside_events_=interval_gaps_=0;
        prior_valid_id_=prior_valid_start_=limit_frames_=0;section_count_=1;depth_=0;frame_open_=false;stop_reason_.clear();first_parse_error_.clear();
        auto& r=recorder();r.state=capture::Recorder::State::Recording;r.started=capture::wall_now();r.wall=event_clock;r.retain_spans=false;r.baseline=capture::json::object();r.counter_end=capture::json::object();
        return true;
    }
    void stop(const std::string& reason="requested"){
        if(!started_||stopping_)return;
        const auto result=api_.capture_stop(api_.context);
        if(result!=MT2FW_MT2_OK)throw std::runtime_error("Native capture_stop failed: result="+std::to_string(result));
        stopping_=true;stop_reason_=reason;recorder().state=capture::Recorder::State::StopRequested;
    }
    void pump(){
        if(!started_)return;
        std::array<MT2FW_MT2_TraceEvent,256> transfer{};
        for(size_t batch=0;batch<16;++batch){
            MT2FW_MT2_TraceStatus status{};status.size=sizeof status;
            const auto result=api_.capture_read(api_.context,transfer.data(),uint32_t(transfer.size()),&status);
            if(result!=MT2FW_MT2_OK)throw std::runtime_error("Native capture_read failed: result="+std::to_string(result));
            if(status.size<sizeof(status)||status.epoch!=epoch_||status.written>transfer.size()||status.dropped<last_drop_)throw std::runtime_error("Native capture_read status identity/count differs");
            const bool lost=status.dropped!=last_drop_;last_drop_=status.dropped;
            if(lost&&frame_open_)rollback();
            for(uint32_t i=0;i<status.written;++i){
                try{event(transfer[i],lost);}
                catch(const std::exception& error){if(frame_open_)rollback();++sequence_errors_;if(first_parse_error_.empty())first_parse_error_=std::string("Native trace sequence ")+std::to_string(transfer[i].sequence)+": "+error.what();}
            }
            auto& r=recorder();r.events_dropped=raw_dropped_;
            if(!stopping_&&(r.frames>=r.max_frames||capture::wall_now()-r.started>=r.max_ns))stop(r.frames>=r.max_frames?"frame_limit":"duration_limit");
            if(!status.queued){
                if(stopping_)finish();
                else if(!status.running)throw std::runtime_error("Native capture stopped without an owned stop acknowledgement");
                break;
            }
        }
    }
    void decorate(capture::json& output,bool raw=false){
        if(!epoch_)return;
        output["instrumentation"]={{"multiplayer_sections",section_count_>1?"named producer sections":"not instrumented"},
            {"native_stack_sampling","not available"},{"cpu","native raw feed reports thread CPU unavailable"},
            {"frame_wall","Framework FRAME_BEGIN to FRAME_END around original native GameUpdate and subscribed pairs"}};
        output["raw_feed"]={{"epoch",epoch_},{"producer_dropped",last_drop_},{"raw_retained",raw_count_},{"raw_artifact_dropped",raw_dropped_},
            {"incomplete_frames_excluded",invalid_frames_},{"sequence_errors",sequence_errors_},{"foreign_thread_events",foreign_events_},
            {"outside_frame_events",outside_events_},{"nonadjacent_interval_gaps",interval_gaps_},{"thread_cpu_available",false}};
        output["raw_feed"]["frames_after_limit_excluded"]=limit_frames_;
        output["raw_feed"]["first_parse_error"]=first_parse_error_;
        output["scope_complete"]=last_drop_==0&&sequence_errors_==0&&invalid_frames_==0&&recorder().nodes_dropped==0;
        output["named_sections"]=section_count_-1;
        if(raw){
            output["definitions"]["cpu_ns"]="Unavailable in the native raw feed; no CPU samples are synthesized";
            output["native_trace_events"]=capture::json::array();
            for(size_t i=0;i<raw_count_;++i){const auto& e=raw_[i];output["native_trace_events"].push_back({{"epoch",e.epoch},{"sequence",e.sequence},{"nanoseconds",e.nanoseconds},{"thread",e.thread},{"token",e.token},{"frame",e.frame},{"section",e.section},{"kind",e.kind}});}
            output["native_sections"]=capture::json::array();
            for(size_t i=1;i<section_count_;++i)output["native_sections"].push_back({{"section",sections_[i].native},{"label",sections_[i].label.data()},{"owner",sections_[i].owner.data()},{"name",sections_[i].name.data()}});
        }
    }
    // Framework retires its owned producer before PluginShutdown, invalidating
    // the service context. Local cleanup makes no request through that context.
    void retired(){if(frame_open_)rollback();if(started_){auto& r=recorder();++r.boundary_errors;r.state=capture::Recorder::State::Stopped;r.reason="owner_retired_incomplete";r.ended=capture::wall_now();}started_=stopping_=false;}
#ifdef MT2_PROFILER_TEST
    void fixture_bind(const MT2FW_MT2_ServiceV1& api){api_=api;available_=true;checked_=true;}
#endif
};
}
