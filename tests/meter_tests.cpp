#include "meter.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace profiler;
namespace {
int checks=0;
void need(bool value,const char* reason){++checks;if(!value)throw std::runtime_error(reason);}
bool near(const Json& value,double expected){return std::abs(value.get<double>()-expected)<1e-6;}
constexpr uint64_t one_ms=1000000,game=7;
uint64_t token=0;
MT2FW_MT2_TraceEvent make(uint32_t kind,uint32_t section,uint64_t at,uint64_t id,uint64_t thread=game){return {1,0,at,thread,id,0,section,kind};}
struct Run {
    Meter meter;Stats stats;uint64_t now=one_ms;
    Run(){meter.lookup=[](uint32_t id){
            if(id==1)return Section{"a.mod","event:update main.lua:3"};if(id==2)return Section{"a.mod","api:objects.list"};
            if(id==3)return Section{"b.mod","patch:game.update watch"};return Section{own_id,"event:render"};};
        Frame out;need(!meter.close(now,out),"the first render callback only sets the start");}
    void scope(uint32_t section,uint64_t begin,uint64_t end,uint64_t thread=game){const auto id=++token;meter.event(make(MT2FW_MT2_SCOPE_BEGIN,section,now+begin,id,thread),game);meter.event(make(MT2FW_MT2_SCOPE_END,section,now+end,id,thread),game);}
    void close(uint64_t length){now+=length;Frame out;need(meter.close(now,out),"a frame closes");stats.add(out,meter.names());}
};
const Json& mod(const Json& report,const std::string& id){for(const auto& m:report.at("mods"))if(m.at("id")==id)return m;throw std::runtime_error("mod missing: "+id);}
}
int main(){try{
    {Run run;
        const auto frame=++token,outer=++token,inner=++token,foreign=++token;auto& m=run.meter;
        m.event(make(MT2FW_MT2_FRAME_BEGIN,0,run.now,frame),game);
        m.event(make(MT2FW_MT2_SCOPE_BEGIN,1,run.now+1*one_ms,outer),game);
        m.event(make(MT2FW_MT2_SCOPE_BEGIN,2,run.now+2*one_ms,inner),game);
        m.event(make(MT2FW_MT2_SCOPE_BEGIN,3,run.now+3*one_ms,foreign),game);
        m.event(make(MT2FW_MT2_SCOPE_END,3,run.now+4*one_ms,foreign),game);
        m.event(make(MT2FW_MT2_SCOPE_END,2,run.now+5*one_ms,inner),game);
        m.event(make(MT2FW_MT2_SCOPE_END,1,run.now+7*one_ms,outer),game);
        m.event(make(MT2FW_MT2_FRAME_END,0,run.now+10*one_ms,frame),game);
        run.scope(1,11*one_ms,12*one_ms,99);
        run.close(20*one_ms);const auto r=run.stats.snapshot(m.names());
        need(near(r["game_update_ms"],4),"game update excludes mod time");
        need(near(mod(r,"a.mod")["ms_per_frame"],5)&&near(mod(r,"b.mod")["ms_per_frame"],1),"nested mod code counts for the mod that ran it");
        need(near(r["mods_ms"],6)&&near(r["fps"],50),"mod sum and frame rate");
        const auto& parts=mod(r,"a.mod")["sections"];
        need(parts[0]["name"]=="event:update main.lua:3"&&near(parts[0]["ms_per_frame"],3)&&near(parts[1]["ms_per_frame"],2),"self time per place");
        need(near(mod(r,"a.mod")["background_sections"][0]["ms_per_frame"],1),"another thread is listed apart from the frame");
        need(!m.automatic(),"no own section means the Framework measures nothing by itself");
    }
    {Run run;for(int i=0;i<50;++i){run.scope(1,0,one_ms);run.scope(4,2*one_ms,3*one_ms);run.close(16*one_ms);}
        run.scope(1,0,60*one_ms);run.close(80*one_ms);
        for(int i=0;i<50;++i)run.close(16*one_ms);
        run.close(90*one_ms);
        const auto r=run.stats.snapshot(run.meter.names());
        need(r["stutter_count"]==2&&r["stutters"][0]["mod"].is_null()&&near(r["stutters"][0]["frame_ms"],90),"a stutter without mod work names no mod");
        need(r["stutters"][1]["mod"]=="a.mod"&&near(r["stutters"][1]["section_ms"],60),"a stutter names the mod and the place");
        need(near(mod(r,"a.mod")["worst_frame_ms"],60),"worst frame of a mod");
        need(run.meter.automatic()&&near(r["mods_ms"],110.0/102),"the Profiler is not part of the mod sum");
        const auto text=markdown(r);
        need(text.find("a.mod, update, main.lua:3 60.0 ms")!=std::string::npos&&text.find("not caused by measured mod code")!=std::string::npos,"report names both stutters");
    }
    {Run run;for(int i=0;i<200;++i)run.close(16*one_ms);const auto before=run.stats.snapshot(run.meter.names())["stutter_count"].get<int>();
        for(int i=0;i<200;++i)run.close(50*one_ms);const auto after=run.stats.snapshot(run.meter.names())["stutter_count"].get<int>();
        need(before==0&&after>0&&after<40,"a lasting slowdown stops counting as stutter");}
    {Run run;const auto lost=++token;run.meter.event(make(MT2FW_MT2_SCOPE_BEGIN,1,run.now,lost),game);run.meter.lost();run.close(16*one_ms);
        run.meter.event(make(MT2FW_MT2_SCOPE_END,1,run.now,lost),game);run.scope(3,0,2*one_ms);run.close(16*one_ms);
        const auto r=run.stats.snapshot(run.meter.names());
        need(r["frames"]==2&&r["frames_incomplete"]==1&&near(mod(r,"b.mod")["ms_per_frame"],2),"a frame with lost events does not lower the averages");}
    {Run run;const auto open=++token;run.meter.event(make(MT2FW_MT2_SCOPE_BEGIN,4,run.now+14*one_ms,open),game);run.close(16*one_ms);
        run.meter.event(make(MT2FW_MT2_SCOPE_END,4,run.now+one_ms,open),game);run.close(16*one_ms);
        need(near(mod(run.stats.snapshot(run.meter.names()),own_id)["worst_frame_ms"],3),"a scope open at the frame boundary keeps its full length");}
    need(readable("patch:game.update watch")=="patch game.update watch"&&readable("snapshot.apply")=="snapshot.apply","readable names");
    need(Stats{}.snapshot({})["fps"]==0.0,"empty statistics");
    std::cout<<checks<<" meter checks passed\n";return 0;
}catch(const std::exception& error){std::cerr<<"error: after "<<checks<<" checks: "<<error.what()<<"\n";return 1;}}
