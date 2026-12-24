#pragma once
#include "native_services.h"
#include "nlohmann/json.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace profiler {
using Json=nlohmann::json;
inline constexpr const char* own_id="doodesch.profiler";
inline constexpr size_t frame_limit=100000,stutter_limit=10;
struct Section {std::string mod,name;};
struct Cost {
    uint64_t calls=0,total=0,worst=0;
    void add(uint64_t count,uint64_t ns){calls+=count;total+=ns;worst=(std::max)(worst,ns);}
};
// What one rendered frame spent, split by section. Every value is self time, so
// the sections of a frame can be added up.
struct Frame {
    uint64_t start=0,interval=0,typical=0;
    bool complete=true,stutter=false;
    std::map<uint32_t,Cost> sections,background;
};
struct Stutter {uint64_t at=0,interval=0,typical=0,mod_ns=0,section_ns=0;std::string mod,section;};

inline double ms(uint64_t ns){return double(ns)/1e6;}
// "event:update main.lua:4" -> "update, main.lua:4"; a section a mod registered itself stays as it is.
inline std::string readable(const std::string& name){
    const auto split=name.find(':');if(split==std::string::npos)return name;
    const auto kind=name.substr(0,split);auto rest=name.substr(split+1);
    if(kind=="event"){const auto space=rest.find(' ');if(space!=std::string::npos)rest.replace(space,1,", ");return rest;}
    if(kind=="api")return "API call "+rest;
    if(kind=="patch")return "patch "+rest;
    if(kind=="frame")return "native frame "+rest;
    return name;
}

class Stats {
    uint64_t begin_=0,end_=0,frames_=0,measured_=0;
    std::vector<uint64_t> intervals_;
    std::map<uint32_t,Cost> sections_,background_;
    std::map<std::string,Cost> mods_;
    std::vector<Stutter> stutters_;
    uint64_t stutter_count_=0;
public:
    uint64_t frames()const{return frames_;}
    double seconds()const{return double(end_-begin_)/1e9;}
    bool full()const{return intervals_.size()>=frame_limit;}
    void add(const Frame& frame,const std::map<uint32_t,Section>& names){
        if(!frames_)begin_=frame.start;
        end_=frame.start+frame.interval;++frames_;
        if(!full())intervals_.push_back(frame.interval);
        Stutter stutter{frame.start-begin_,frame.interval,frame.typical,0,0,{},{}};
        if(frame.complete){
            ++measured_;std::map<std::string,Cost> mods;std::map<std::string,std::pair<uint64_t,uint32_t>> largest;
            for(const auto& [id,cost]:frame.sections){
                sections_[id].add(cost.calls,cost.total);const auto& mod=names.at(id).mod;
                mods[mod].calls+=cost.calls;mods[mod].total+=cost.total;
                if(cost.total>=largest[mod].first)largest[mod]={cost.total,id};
            }
            for(const auto& [id,cost]:frame.background)background_[id].add(cost.calls,cost.total);
            for(const auto& [mod,cost]:mods){
                mods_[mod].add(cost.calls,cost.total);
                // A mod gets the blame only when it explains at least half of the extra time.
                if(!mod.empty()&&cost.total>stutter.mod_ns&&cost.total*2>=frame.interval-(std::min)(frame.typical,frame.interval)){
                    stutter.mod=mod;stutter.mod_ns=cost.total;stutter.section=names.at(largest[mod].second).name;stutter.section_ns=largest[mod].first;
                }
            }
        }
        if(!frame.stutter)return;
        ++stutter_count_;stutters_.push_back(std::move(stutter));
        std::sort(stutters_.begin(),stutters_.end(),[](const auto& a,const auto& b){return a.interval>b.interval;});
        if(stutters_.size()>stutter_limit)stutters_.pop_back();
    }
    Json snapshot(const std::map<uint32_t,Section>& names)const{
        auto sorted=intervals_;std::sort(sorted.begin(),sorted.end());
        const auto at=[&](double share){return sorted.empty()?0.0:ms(sorted[(std::min)(sorted.size()-1,size_t(double(sorted.size())*share))]);};
        uint64_t sum=0;for(auto value:sorted)sum+=value;
        const double average=sorted.empty()?0.0:ms(sum)/double(sorted.size()),slow=at(.99);
        const double divide=measured_?double(measured_):1.0;
        const auto row=[&](const Cost& cost)->Json{return {{"ms_per_frame",ms(cost.total)/divide},{"worst_frame_ms",ms(cost.worst)},{"calls_per_frame",double(cost.calls)/divide}};};
        Json mods=Json::array();double others=0;Json game=0.0;
        for(const auto& [mod,cost]:mods_){
            if(mod.empty()){game=ms(cost.total)/divide;continue;}
            auto item=row(cost);item["id"]=mod;item["sections"]=Json::array();item["background_sections"]=Json::array();
            if(mod!=own_id)others+=ms(cost.total)/divide;
            for(const auto& [id,part]:sections_)if(names.at(id).mod==mod){auto entry=row(part);entry["name"]=names.at(id).name;item["sections"].push_back(std::move(entry));}
            for(const auto& [id,part]:background_)if(names.at(id).mod==mod){auto entry=row(part);entry["name"]=names.at(id).name;item["background_sections"].push_back(std::move(entry));}
            order(item["sections"]);order(item["background_sections"]);mods.push_back(std::move(item));
        }
        order(mods);
        Json stutters=Json::array();
        for(const auto& s:stutters_)stutters.push_back({{"at_seconds",double(s.at)/1e9},{"frame_ms",ms(s.interval)},{"usual_ms",ms(s.typical)},
            {"mod",s.mod.empty()?Json(nullptr):Json(s.mod)},{"mod_ms",ms(s.mod_ns)},{"section",s.section},{"section_ms",ms(s.section_ns)}});
        return {{"seconds",seconds()},{"frames",frames_},{"frames_measured",measured_},{"frames_incomplete",frames_-measured_},
            {"fps",average>0?1000/average:0.0},{"fps_low_1_percent",slow>0?1000/slow:0.0},
            {"frame_ms",{{"average",average},{"p95",at(.95)},{"p99",slow},{"worst",sorted.empty()?0.0:ms(sorted.back())}}},
            {"game_update_ms",game},{"mods_ms",others},{"mods",std::move(mods)},{"stutter_count",stutter_count_},{"stutters",std::move(stutters)}};
    }
private:
    static void order(Json& rows){std::sort(rows.begin(),rows.end(),[](const Json& a,const Json& b){return a.at("ms_per_frame").get<double>()>b.at("ms_per_frame").get<double>();});}
};

// Turns the Framework event feed into frames. A frame runs from one render
// callback of the Profiler to the next, so its length is a displayed frame.
class Meter {
    struct Open {uint32_t section;uint64_t token,begin,child;};
    std::map<uint32_t,Section> names_;
    std::map<uint64_t,std::vector<Open>> stacks_;
    Frame frame_;
    uint64_t last_=0;
    double typical_=0;
    bool automatic_=false;
public:
    std::function<Section(uint32_t)> lookup;
    const std::map<uint32_t,Section>& names()const{return names_;}
    // True once the Framework reported a call into the Profiler without the Profiler asking for it.
    bool automatic()const{return automatic_;}
    void restart(){stacks_.clear();frame_={};last_=0;typical_=0;automatic_=false;}
    void lost(){stacks_.clear();frame_.complete=false;}
    void event(const MT2FW_MT2_TraceEvent& e,uint64_t game_thread){
        auto& stack=stacks_[e.thread];
        if(e.kind==MT2FW_MT2_SCOPE_BEGIN||e.kind==MT2FW_MT2_FRAME_BEGIN){
            const uint32_t id=e.kind==MT2FW_MT2_FRAME_BEGIN?0:e.section;
            if(!names_.contains(id))names_[id]=id?lookup(id):Section{"","game update"};
            if(names_[id].mod==own_id)automatic_=true;
            stack.push_back({id,e.token,e.nanoseconds,0});return;
        }
        // Scopes that began before the capture have no begin event; their end is ignored.
        auto found=std::find_if(stack.rbegin(),stack.rend(),[&](const Open& open){return open.token==e.token&&open.section==(e.kind==MT2FW_MT2_FRAME_END?0:e.section);});
        if(found==stack.rend())return;
        while(true){
            const auto open=stack.back();stack.pop_back();
            const uint64_t elapsed=e.nanoseconds>open.begin?e.nanoseconds-open.begin:0;
            auto& cost=(e.thread==game_thread?frame_.sections:frame_.background)[open.section];
            ++cost.calls;cost.total+=elapsed>open.child?elapsed-open.child:0;
            if(!stack.empty())stack.back().child+=elapsed;
            if(open.token==e.token)break;
        }
    }
    // Ends the current frame. Returns false for the first call, which only sets the start.
    bool close(uint64_t now,Frame& out){
        const bool ready=last_!=0&&now>last_;
        if(ready){
            frame_.start=last_;frame_.interval=now-last_;
            if(typical_==0)typical_=double(frame_.interval);
            frame_.typical=uint64_t(typical_);
            frame_.stutter=frame_.interval>25000000&&double(frame_.interval)>2*typical_;
            // The bound lets the usual frame time follow a lasting slowdown without one long frame moving it.
            typical_+=((std::min)(double(frame_.interval),2*typical_)-typical_)*0.05;
            out=std::move(frame_);
        }
        frame_={};last_=now;return ready;
    }
};

inline std::string number(double value,int digits=2){char text[64]{};std::snprintf(text,sizeof text,"%.*f",digits,value);return text;}
// Limits relate to the 16.7 ms a frame has at 60 FPS.
inline const char* rating(double per_frame){return per_frame<0.5?"fine":per_frame<2.0?"noticeable":"heavy";}
inline std::string markdown(const Json& r){
    std::string out="# MT2 Profiler report\n\n";
    out+="- Recorded: "+number(r.at("seconds"),1)+" s, "+std::to_string(r.at("frames").get<uint64_t>())+" frames\n";
    out+="- Frame rate: "+number(r.at("fps"),1)+" FPS average, "+number(r.at("fps_low_1_percent"),1)+" FPS in the slowest 1 percent\n";
    const auto& f=r.at("frame_ms");
    out+="- Frame time: "+number(f.at("average"))+" ms average, "+number(f.at("p95"))+" ms p95, "+number(f.at("p99"))+" ms p99, "+number(f.at("worst"))+" ms worst\n";
    out+="- Mods without the Profiler: "+number(r.at("mods_ms"))+" ms per frame. Game update without mods: "+number(r.at("game_update_ms"))+" ms per frame\n";
    out+="- Frames without mod costs because events were lost: "+std::to_string(r.at("frames_incomplete").get<uint64_t>())+"\n\n";
    out+="## Mods\n\n| Mod | ms per frame | Worst frame ms | Calls per frame | Rating |\n|---|---:|---:|---:|---|\n";
    for(const auto& m:r.at("mods"))out+="| "+m.at("id").get<std::string>()+" | "+number(m.at("ms_per_frame"),3)+" | "+number(m.at("worst_frame_ms"))+" | "+number(m.at("calls_per_frame"),1)+" | "+rating(m.at("ms_per_frame"))+" |\n";
    for(const auto& m:r.at("mods")){
        out+="\n### "+m.at("id").get<std::string>()+"\n\n| Where | ms per frame | Worst frame ms | Calls per frame |\n|---|---:|---:|---:|\n";
        for(const char* group:{"sections","background_sections"})for(const auto& s:m.at(group))
            out+="| "+readable(s.at("name"))+(group[0]=='b'?" (other thread)":"")+" | "+number(s.at("ms_per_frame"),3)+" | "+number(s.at("worst_frame_ms"))+" | "+number(s.at("calls_per_frame"),1)+" |\n";
    }
    out+="\n## Longest stutters ("+std::to_string(r.at("stutter_count").get<uint64_t>())+" in total)\n\n";
    if(r.at("stutters").empty())return out+"None.\n";
    out+="| At | Frame ms | Usual ms | Cause |\n|---:|---:|---:|---|\n";
    for(const auto& s:r.at("stutters"))out+="| "+number(s.at("at_seconds"),1)+" s | "+number(s.at("frame_ms"),1)+" | "+number(s.at("usual_ms"),1)+" | "+
        (s.at("mod").is_null()?std::string("not caused by measured mod code"):s.at("mod").get<std::string>()+", "+readable(s.at("section"))+" "+number(s.at("section_ms"),1)+" ms")+" |\n";
    return out;
}
}
