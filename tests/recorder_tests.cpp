#include "recorder.h"
#include <iostream>
#include <stdexcept>
#include <thread>

namespace c=profiler::capture;
uint64_t now_ns=1000,cpu_ns=100;
bool cpu_valid=true;
uint64_t fake_wall(){return now_ns;}
c::Cpu fake_cpu(){return {cpu_ns,cpu_valid?0u:5u,cpu_valid};}
int checks=0;
void need(bool value,const char* cause){++checks;if(!value)throw std::runtime_error(cause);}
const char* id="00000000-0000-0000-0000-000000000001";
c::json args(const char* token=id,uint64_t frames=4096,uint64_t seconds=60){return {{"capture_id",token},{"max_frames",frames},{"max_seconds",seconds}};}
void begin(uint64_t frames=4096,uint64_t seconds=60){
    c::recorder.reset();std::string error;
    need(c::start(args(id,frames,seconds),{{"pid",1}},error),"start accepted");
    c::recorder->wall=fake_wall;c::recorder->cpu=fake_cpu;
    c::frame_boundary([]{return c::json{{"value",1}};});
}
int main(){try{
    std::string error;
    c::recorder.reset();
    {c::Scope disabled(0,"disabled",true,true);need(!c::recorder,"disabled path does not allocate a recorder");}
    need(!c::start(args("invalid"),{{"pid",1}},error)&&!error.empty(),"invalid UUID rejected with cause");
    need(!c::start(args(id,4097),{{"pid",1}},error),"frame bound enforced");
    need(!c::start(args(id,1,121),{{"pid",1}},error),"duration bound enforced");
    begin();
    need(c::recorder->state==c::Recorder::State::Recording,"start takes effect at boundary");
    need(c::start(args(),{{"pid",1}},error),"same capture start is idempotent");
    need(!c::start(args(id,3),{{"pid",1}},error),"same capture cannot change bounds");
    need(!c::start(args("00000000-0000-0000-0000-000000000002"),{{"pid",1}},error),"foreign capture cannot replace active capture");
    {
        c::Scope root(0,"root",true,true);
        now_ns=1100;
        {c::Scope child(1,"child");now_ns=1300;}
        now_ns=2000;cpu_ns=900;
    }
    auto& r=*c::recorder;
    need(r.nodes[1].calls==1&&r.nodes[1].inclusive_ns==1000&&r.nodes[1].exclusive_ns==800,"nested wall attribution is inclusive and exclusive");
    need(r.nodes[2].inclusive_ns==200&&r.nodes[2].exclusive_ns==200&&r.nodes[2].parent==1,"child path belongs to current parent");
    need(r.nodes[1].cpu_samples==1&&r.nodes[1].cpu_ns==800,"coarse CPU samples use independent thread clock");
    need(!r.nodes[2].cpu_samples&&!r.nodes[2].cpu_failed,"fine sections do not query thread CPU");
    need(r.events[0].node==2&&r.events[1].node==1,"raw spans retain completion order");
    need(!c::stop({{"capture_id","wrong"}},error),"foreign stop rejected");
    need(c::stop({{"capture_id",id}},error),"owned stop requested");
    need(r.state==c::Recorder::State::StopRequested,"stop acknowledged before boundary completion");
    now_ns=2100;c::frame_boundary([]{return c::json{{"value",2}};});
    need(r.state==c::Recorder::State::Stopped&&r.frames==1&&r.intervals[0]==1100,"stop completes at exact boundary");
    const auto data=c::read();
    need(data["nodes"][0]["max_ns"]==1000&&data["counter_start"]["value"]==1&&data["counter_end"]["value"]==2,"export contains interval maxima and baselines");
    need(c::stop({{"capture_id",id}},error)&&c::read()==data,"repeated stop does not alter retained capture");
    begin(1);cpu_valid=false;
    {c::Scope root(0,"root",true,true);now_ns+=100;}
    c::frame_boundary([]{return c::json::object();});
    need(c::recorder->reason=="frame_limit"&&c::recorder->nodes[1].cpu_failed==1&&c::recorder->nodes[1].first_cpu_error==5,"auto frame stop and CPU failure remain visible");
    cpu_valid=true;begin(4096,1);now_ns+=1000000000ULL;
    c::frame_boundary([]{return c::json::object();});
    need(c::recorder->reason=="duration_limit","auto duration stop");
    begin();
    for(size_t i=0;i<c::event_limit+3;++i){c::Scope scope(0,"bounded");++now_ns;}
    need(c::recorder->event_count==c::event_limit&&c::recorder->events_dropped==3&&c::recorder->nodes[1].calls==c::event_limit+3,"raw cap retains aggregates and exact drop count");
    // Distinct recursive paths fill the bounded tree without unbounded allocation.
    std::array<std::unique_ptr<c::Scope>,c::node_limit+3> scopes;
    for(auto& scope:scopes)scope=std::make_unique<c::Scope>(1,"nested");
    for(size_t i=scopes.size();i>0;--i)scopes[i-1].reset();
    need(c::recorder->node_count==c::node_limit&&c::recorder->nodes_dropped>0&&!c::recorder->top,"tree overflow is counted and nesting unwinds");
    bool isolated=false;std::thread other([&]{isolated=!c::recorder;});other.join();
    need(isolated,"foreign thread has no active capture");
    SetLastError(12345);const auto real=c::thread_cpu();
    need(GetLastError()==12345&&real.valid,"thread CPU preserves LastError");
    c::recorder.reset();
    need(c::start(args(),{{"pid",1}},error),"pending start");
    need(c::stop({{"capture_id",id}},error)&&c::recorder->reason=="cancelled_before_first_update","pending capture can cancel without simulation");
    c::recorder.reset();
    constexpr size_t repetitions=4096;
    auto elapsed=c::wall_now();
    for(size_t i=0;i<repetitions;++i){c::Scope disabled(0,"fixture",true,true);}
    const auto disabled_ns=c::wall_now()-elapsed;
    need(c::start(args(),{{"pid",1}},error),"overhead fixture start");
    c::frame_boundary([]{return c::json::object();});
    elapsed=c::wall_now();
    for(size_t i=0;i<repetitions;++i){c::Scope enabled(0,"fixture",true,true);}
    const auto enabled_ns=c::wall_now()-elapsed;
    need(c::recorder->nodes[1].calls==repetitions&&c::recorder->nodes[1].cpu_samples==repetitions,"overhead fixture really records every coarse span");
    std::cout<<c::json{{"fixture_only",true},{"game_performance_claim",false},{"scope_iterations",repetitions},
        {"disabled_empty_scope_ns_per_iteration",double(disabled_ns)/double(repetitions)},
        {"enabled_empty_coarse_scope_ns_per_iteration",double(enabled_ns)/double(repetitions)},
        {"raw_events_dropped",c::recorder->events_dropped}}.dump()<<"\n";
    std::cout<<"profiler recorder checks="<<checks<<"\n";return 0;
}catch(const std::exception& error){std::cerr<<"error: profiler recorder: "<<error.what()<<"\n";return 1;}}
