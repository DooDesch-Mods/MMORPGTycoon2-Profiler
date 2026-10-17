#define MT2_PROFILER_TEST
#include "raw_feed.h"
#include <deque>
#include <iostream>
#include <stdexcept>

namespace c=profiler::capture;
std::deque<MT2FW_MT2_TraceEvent> queue;
uint64_t epoch=0,dropped=0;
bool running=false;
MT2FW_MT2_Result start_result=MT2FW_MT2_OK,read_result=MT2FW_MT2_OK,stop_result=MT2FW_MT2_OK;
int checks=0;
void need(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
MT2FW_MT2_Result MT2FW_CALL start(void*,uint32_t capacity,uint64_t* output){
    need(capacity==8192,"owned producer has a fixed 8192-event queue");
    if(start_result!=MT2FW_MT2_OK)return start_result;
    running=true;*output=++epoch;dropped=0;return MT2FW_MT2_OK;
}
MT2FW_MT2_Result MT2FW_CALL read(void*,MT2FW_MT2_TraceEvent* events,uint32_t capacity,MT2FW_MT2_TraceStatus* status){
    if(read_result!=MT2FW_MT2_OK)return read_result;
    uint32_t written=0;while(written<capacity&&!queue.empty()){events[written++]=queue.front();queue.pop_front();}
    *status={sizeof(*status),running?1u:0u,epoch,dropped,uint64_t(queue.size()),written,0};return MT2FW_MT2_OK;
}
MT2FW_MT2_Result MT2FW_CALL stop(void*){if(stop_result==MT2FW_MT2_OK)running=false;return stop_result;}
MT2FW_MT2_Result MT2FW_CALL section(void*,uint32_t id,MT2FW_MT2_Section* value){
    if(id<1||id>2)return MT2FW_MT2_INVALID;
    *value={};value->size=sizeof(*value);value->id=id;
    std::memcpy(value->owner,"doodesch.multiplayer",20);
    const char* name=id==1?"client_take":"npc_stores";
    std::memcpy(value->name,name,std::strlen(name)+1);return MT2FW_MT2_OK;
}
MT2FW_MT2_ServiceV1 api(){MT2FW_MT2_ServiceV1 value{};value.size=sizeof value;value.version=1;value.capture_start=start;value.capture_read=read;value.capture_stop=stop;value.section_read=section;return value;}
c::json args(){return {{"capture_id","00000000-0000-0000-0000-000000000001"},{"max_frames",4096},{"max_seconds",60}};}
c::json owner(){return {{"pid",1},{"process_creation_filetime",123},{"game_thread_id",77}};}
void event(uint64_t sequence,uint64_t ns,uint64_t token,uint64_t frame,uint32_t section_id,uint32_t kind,uint64_t thread=77){queue.push_back({epoch,sequence,ns,thread,token,frame,section_id,kind});}
void frame(uint64_t sequence,uint64_t begin,uint64_t id){
    event(sequence,begin,id,id,0,MT2FW_MT2_FRAME_BEGIN);
    event(sequence+1,begin+100,10+id,id,1,MT2FW_MT2_SCOPE_BEGIN);
    event(sequence+2,begin+200,20+id,id,2,MT2FW_MT2_SCOPE_BEGIN);
    event(sequence+3,begin+400,20+id,id,2,MT2FW_MT2_SCOPE_END);
    event(sequence+4,begin+600,10+id,id,1,MT2FW_MT2_SCOPE_END);
    event(sequence+5,begin+900,id,id,0,MT2FW_MT2_FRAME_END);
}
int main(){try{
    static_assert(sizeof(MT2FW_MT2_TraceEvent)==56);
    std::string error;
    {
        profiler::RawFeed feed;feed.fixture_bind(api());
        need(feed.start(args(),owner(),error),"real-interface consumer starts capture");
        const auto time=c::wall_now();frame(1,time+100,1);frame(7,time+1100,2);feed.pump();
        need(c::recorder->frames==2,"two balanced native frames accepted");
        need(c::recorder->nodes[1].inclusive_ns==1800&&c::recorder->nodes[1].exclusive_ns==800,"native root inclusive/exclusive use producer timestamps");
        need(c::recorder->nodes[2].inclusive_ns==1000&&c::recorder->nodes[2].exclusive_ns==600,"nested Take excludes NPC child");
        need(c::recorder->nodes[3].inclusive_ns==400&&c::recorder->nodes[3].exclusive_ns==400,"nested NPC leaf cost");
        need(c::recorder->interval_count==1&&c::recorder->intervals[0]==1000,"update begin-to-begin rate is distinct from wrapped frame wall");
        need(c::recorder->event_count==0,"no duplicate completed-span event buffer");
        feed.stop();feed.pump();auto capture=c::read();feed.decorate(capture,true);
        need(capture["native_trace_events"].size()==12&&capture["native_sections"].size()==2,"native prefix and section catalog retained");
        need(capture["raw_feed"]["thread_cpu_available"]==false&&capture["nodes"][0]["cpu_samples"]==0,"raw CPU unavailable remains explicit");
        need(capture["scope_complete"]==true&&capture["state"]=="stopped","owned stop acknowledged after final drain");
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());need(feed.start(args(),owner(),error),"drop fixture start");
        const auto time=c::wall_now();frame(1,time+100,1);dropped=1;feed.pump();
        need(c::recorder->frames==0,"a producer-drop batch contributes no complete frame");
        frame(7,time+1100,2);feed.pump();
        need(c::recorder->frames==1&&c::recorder->nodes[1].inclusive_ns==900,"next balanced frame recovers without summing incomplete costs");
        feed.stop();feed.pump();auto out=c::read();feed.decorate(out,true);
        need(out["scope_complete"]==false&&out["raw_feed"]["incomplete_frames_excluded"]==1&&out["raw_feed"]["producer_dropped"]==1,"loss count and excluded frame stay visible");
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());need(feed.start(args(),owner(),error),"mismatched token fixture start");
        const auto time=c::wall_now();event(1,time+100,1,1,0,MT2FW_MT2_FRAME_BEGIN);event(2,time+200,88,1,1,MT2FW_MT2_SCOPE_BEGIN);
        event(3,time+250,77,1,2,MT2FW_MT2_SCOPE_BEGIN);event(4,time+350,77,1,2,MT2FW_MT2_SCOPE_END);
        event(5,time+400,99,1,1,MT2FW_MT2_SCOPE_END);event(6,time+900,1,1,0,MT2FW_MT2_FRAME_END);
        feed.pump();need(c::recorder->frames==0&&!c::recorder->top,"unbalanced native scope invalidates and unwinds the full frame");
        frame(7,time+1100,2);feed.pump();feed.stop();feed.pump();
        need(c::recorder->frames==1&&c::recorder->nodes[1].inclusive_ns==900,"rollback removes already closed child contributions and maxima");
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());start_result=MT2FW_MT2_BUSY;
        need(!feed.start(args(),owner(),error)&&!c::recorder&&error.find("result=3")!=std::string::npos,"busy capture owner is not replaced");start_result=MT2FW_MT2_OK;
        need(feed.start(args(),owner(),error),"busy recovery start");read_result=MT2FW_MT2_FAILED;
        bool failed=false;try{feed.pump();}catch(const std::exception& problem){failed=std::string(problem.what()).find("result=4")!=std::string::npos;}
        need(failed,"native read failure preserves original result code");read_result=MT2FW_MT2_OK;
        feed.stop();feed.pump();
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());need(feed.start(args(),owner(),error),"sequence/foreign fixture start");
        const auto time=c::wall_now();event(1,time+100,1,1,0,MT2FW_MT2_FRAME_BEGIN);event(3,time+200,42,1,1,MT2FW_MT2_SCOPE_BEGIN);
        event(4,time+400,42,1,1,MT2FW_MT2_SCOPE_END);event(5,time+900,1,1,0,MT2FW_MT2_FRAME_END);
        event(6,time+1000,42,1,1,MT2FW_MT2_SCOPE_BEGIN,999);frame(7,time+1100,2);feed.pump();feed.stop();feed.pump();
        auto out=c::read();feed.decorate(out,true);
        need(c::recorder->frames==1&&out["raw_feed"]["sequence_errors"]==1&&out["raw_feed"]["foreign_thread_events"]==1,"sequence holes and foreign thread events remain distinct");
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());auto bounded=args();bounded["max_frames"]=1;
        need(feed.start(bounded,owner(),error),"frame bound fixture start");
        const auto time=c::wall_now();frame(1,time+100,1);frame(7,time+1100,2);feed.pump();
        auto out=c::read();feed.decorate(out,true);
        need(c::recorder->frames==1&&out["stop_reason"]=="frame_limit"&&out["raw_feed"]["frames_after_limit_excluded"]==1,"queued frames cannot overshoot the accepted frame bound");
    }
    c::recorder.reset();
    {
        profiler::RawFeed feed;feed.fixture_bind(api());need(feed.start(args(),owner(),error),"raw cap fixture start");
        const auto time=c::wall_now();for(uint64_t i=0;i<350;++i)frame(i*6+1,time+i*1000+100,i+1);
        feed.pump();feed.stop();feed.pump();auto out=c::read();feed.decorate(out,true);
        need(c::recorder->frames==350&&out["native_trace_events"].size()==2048&&out["raw_feed"]["raw_artifact_dropped"]==52,"artifact cap does not truncate complete aggregates");
        need(out.dump().size()<1024*1024,"bounded native fixture export remains below one MiB");
    }
    std::cout<<"profiler raw feed checks="<<checks<<"\n";return 0;
}catch(const std::exception& problem){std::cerr<<"error: raw feed consumer: "<<problem.what()<<"\n";return 1;}}
