#include "hem/dsp.hpp"
#include "hem/wav.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <new>
#include <numbers>
#include <thread>
namespace {
thread_local bool audio=false;
std::atomic<unsigned> allocations{0};
unsigned passed=0,failed=0;
void check(bool ok,const char* label) {
    if(ok){++passed;std::cout<<"PASS ";}else{++failed;std::cout<<"FAIL ";}
    std::cout<<label<<'\n';
}
constexpr unsigned idx(std::string_view s){return static_cast<unsigned>(hem::slotIndex(s));}
using namespace hem;
constexpr unsigned N=512;
using Block=std::array<Stereo,N>;
float magnitude(Stereo s){return std::max(std::abs(s.l),std::abs(s.r));}
float avg(const Block& b){float a=0;for(auto x:b)a+=magnitude(x);return a/N;}
float diff(const Block& a,const Block& b){float d=0;for(unsigned i=0;i<N;++i)d+=magnitude(a[i]-b[i]);return d/N;}
void run(Engine& e,const Inputs& i,Block& a) {audio=true;e.process(i,a.data(),a.size());audio=false;}
void fillSine(Block& block,unsigned hz,float k,float second=1.f,float dc=0){for(unsigned i=0;i<N;++i){
    const float v=k*std::sin(2*std::numbers::pi_v<float>*static_cast<float>(i*hz)/48000.f);
    block[i]={dc+v,dc+v*second};
}}
Block stimulus(Block& b,const Parameters& p,unsigned cycles=32) {
    RackStateBridge br;br.replace(p);Engine e(br);Inputs i{};i[0]=b.data();Block o{};
    for(unsigned k=0;k<cycles;++k) run(e,i,o);
    return o;
}
void writeControl(Parameters& p,std::string_view key,float x,unsigned s=0){p.set(idx(key),x,s);}
}
void* operator new(std::size_t n){
    if(audio)allocations.fetch_add(1,std::memory_order_relaxed);
    if(void* p=std::malloc(n?n:1))return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept{std::free(p);}
void operator delete[](void* p) noexcept{std::free(p);}
void operator delete(void* p,std::size_t) noexcept{std::free(p);}
void operator delete[](void* p,std::size_t) noexcept{std::free(p);}
int main(){
    using namespace hem;
    bool layout=true;
    for(unsigned i=0;i<slots.size();++i){
        const auto& a=slots[i];
        layout&=a.x>=0&&a.y>=0&&a.w>0&&a.h>0&&a.x+a.w<=plateWidth&&a.y+a.h<=plateHeight;
        for(unsigned j=0;j<i;++j){auto b=slots[j];layout&=a.id!=b.id;
            layout&=std::max(a.x,b.x)>=std::min(a.x+a.w,b.x+b.w)||
                     std::max(a.y,b.y)>=std::min(a.y+a.h,b.y+b.h);}
    }
    check(layout&&slots.size()==130&&slotIndex("stem_13.trim")>=0,"130 unique bounded non-overlapping control and display slots");
    auto p=Parameters::neutral();bool neutral=true;
    for(unsigned j=0;j<stemCount;++j)for(unsigned k=0;k<slots.size();++k)neutral&=p.get(k,j)==slots[k].neutral;
    check(neutral,"neutral C++ snapshot matches every manifest parameter on every strip");
    bool gainsAndSwitchesOff=p.get(idx("master.gain"),0)==0;
    for(unsigned k=0;k<slots.size();++k) {
        const auto& s=slots[k];
        if(s.kind=="toggle" || s.kind=="select" || s.id.ends_with(".trim"))
            gainsAndSwitchesOff&=s.neutral==0;
    }
    check(gainsAndSwitchesOff,"0 dB trims and master, no toggled state or active preset");
    for(unsigned j=0;j<stemCount;++j) {
        gainsAndSwitchesOff &= p.get(idx("dc.enabled"),j)==0
           && p.get(idx("filter.highpass"),j)==0 && p.get(idx("filter.lowpass"),j)==24000
           && p.get(idx("mcra.attenuation"),j)==0 && p.get(idx("gate.range"),j)==0
           && p.get(idx("declick.reduction"),j)==0 && p.get(idx("notch.cut"),j)==0
           && p.get(idx("deess.depth"),j)==0 && p.get(idx("limiter.threshold"),j)==0
           && p.get(idx("limiter.ceiling"),j)==0;
    }
    check(gainsAndSwitchesOff,"all eight cleanup stages are inert at reset on every stem");
    RackStateBridge br;Engine engine(br);Inputs in{};Block out{};
    run(engine,in,out);
    const auto& first=br.telemetry.latest();
    check(avg(out)==0&&first.master[0]==0&&first.master[1]==0&&first.advice==Advice::Ready&&!first.valid[0],"cold boot silence, meters and advisor");
    for(unsigned j=0;j<stemCount;++j){
        RackStateBridge one;Engine e(one);Block d{};d[7]={.25f,-.17f};in.fill(nullptr);in[j]=d.data();
        run(e,in,out);
        bool exact=out[8].l==.25f&&out[8].r==-.17f;
        for(unsigned k=0;k<N;++k)if(k!=8)exact&=magnitude(out[k])==0;
        check(exact,"individual stereo stem dry null after fixed 1-sample alignment");
    }
    check(Engine::latencySamples()==1,"fixed, reported PDC");
    Block tone{};fillSine(tone,1500,.2f);
    br.set(idx("stem_01.trim"),24,0);br.set(idx("master.true_bypass"),1,0);
    br.set(idx("gate.range"),40,12);const auto g=br.generation();
    br.resetAllToZero();
    const auto& published=br.commands.latest();
    bool reset=br.generation()==g+1&&published.resetEpoch==1&&published.selected==0;
    for(unsigned j=0;j<stemCount;++j)for(unsigned k=0;k<slots.size();++k)reset&=published.get(k,j)==slots[k].neutral;
    in.fill(nullptr);run(engine,in,out);
    reset&=br.telemetry.latest().resetEpoch==1&&br.telemetry.latest().master[0]==0;
    check(reset,"reset publishes one coherent epoch across UI, DSP and telemetry");
    bool silentMeters=first.master==std::array<float,2>{};
    for(unsigned j=0;j<stemCount;++j) silentMeters &= first.level[j]==0 && !first.valid[j]
        && first.reduction[j]==std::array<float,3>{} && first.sensors[j]==std::array<float,5>{};
    check(silentMeters,"all channel, diagnostic and master meters are dark on silence");

    struct Tagged{std::uint32_t tag{};std::array<std::uint32_t,31> proof{};};
    TripleMailbox<Tagged> box;std::atomic<bool> done{false};bool intact=true;unsigned last=0;
    std::thread writer([&]{for(std::uint32_t i=1;i<=100000;++i){Tagged t{i,{}};t.proof.fill(i^0xA5A5A5A5u);box.publish(t);}done.store(true,std::memory_order_release);});
    do {const auto& t=box.latest();if(t.tag){intact&=t.tag>=last;last=t.tag;
        for(auto x:t.proof)intact&=x==(t.tag^0xA5A5A5A5u);}
    } while(!done.load(std::memory_order_acquire));
    writer.join();check(intact&&box.latest().tag==100000,"triple mailbox coherent under 100000 cross-thread publishes");

    fillSine(tone,1500,.04f,1,.3f);p=Parameters::neutral();const auto dryDc=stimulus(tone,p);
    writeControl(p,"dc.enabled",1);writeControl(p,"dc.cutoff",40);
    check(avg(stimulus(tone,p,120))<avg(dryDc)*.3f,"DC Block rejects offset");
    p=Parameters::neutral();tone.fill({.12f,.12f});const auto dryHp=stimulus(tone,p);
    writeControl(p,"filter.highpass",900);check(avg(stimulus(tone,p))<avg(dryHp)*.2f,"HPF removes stationary low-frequency component");
    p=Parameters::neutral();fillSine(tone,12000,.15f);const auto dryLp=stimulus(tone,p);
    writeControl(p,"filter.lowpass",1500);writeControl(p,"filter.steep",1);
    check(avg(stimulus(tone,p))<avg(dryLp)*.2f,"LPF and second stage attenuate high band");

    p=Parameters::neutral();std::uint32_t seed=412449u;
    for(auto& s:tone){seed=seed*1664525u+1013904223u;
        const float v=(static_cast<float>((seed>>16)&65535u)/65535-.5f)*.003f;s={v,v};}
    const auto dryNoise=stimulus(tone,p);
    writeControl(p,"mcra.threshold",-18);writeControl(p,"mcra.attenuation",24);
    check(avg(stimulus(tone,p,96))<avg(dryNoise)*.94f,"MCRA band noise attenuation changes stationary residual");
    p=Parameters::neutral();const auto unGated=stimulus(tone,p);
    writeControl(p,"gate.threshold",-24);writeControl(p,"gate.range",40);writeControl(p,"gate.release",10);
    check(avg(stimulus(tone,p,96))<avg(unGated)*.1f,"gate attenuates below threshold");
    p=Parameters::neutral();tone.fill({});tone[255]={.8f,-.8f};const auto dryClick=stimulus(tone,p);
    writeControl(p,"declick.reduction",1);check(magnitude(stimulus(tone,p)[256])<magnitude(dryClick[256])*.35f,"isolated spike repaired and aligned");
    p=Parameters::neutral();fillSine(tone,3000,.4f);
    const auto dryNotch=stimulus(tone,p);writeControl(p,"notch.frequency",3000);writeControl(p,"notch.cut",22);writeControl(p,"notch.q",3);
    check(avg(stimulus(tone,p))<avg(dryNotch)*.75f,"dynamic notch attenuates in-band energy");
    p=Parameters::neutral();fillSine(tone,6750,.45f);
    const auto dryEss=stimulus(tone,p);writeControl(p,"deess.depth",16);writeControl(p,"deess.threshold",-26);
    check(avg(stimulus(tone,p))<avg(dryEss)*.65f,"de-esser lowers strong sibilant band");
    p=Parameters::neutral();fillSine(tone,3000,.85f);
    writeControl(p,"limiter.ceiling",-12);
    auto limited=stimulus(tone,p,160);float peak=0;
    for(auto x:limited)peak=std::max(peak,magnitude(x));
    check(peak<=.25121f,"brick-wall sample ceiling in steady state");

    p=Parameters::neutral();fillSine(tone,1500,.24f);
    writeControl(p,"master.gain",-12);writeControl(p,"stem_01.trim",-6);
    const auto dry=stimulus(tone,Parameters::neutral());
    const auto wet=stimulus(tone,p);
    writeControl(p,"master.true_bypass",1);const auto bypass=stimulus(tone,p,160);
    check(diff(dry,bypass)<1e-5f&&avg(wet)<avg(dry)*.25f,"true bypass bypasses processing and trims");
    p=Parameters::neutral();writeControl(p,"stem_01.mute",1);
    check(avg(stimulus(tone,p,160))<1e-6f,"mute slews to silence");
    p=Parameters::neutral();writeControl(p,"stem_13.solo",1);
    check(avg(stimulus(tone,p,160))<1e-6f,"solo gates other strips");
    p=Parameters::neutral();writeControl(p,"declick.reduction",1);tone.fill({});tone[255]={.8f,-.8f};
    writeControl(p,"master.compare",1);check(magnitude(stimulus(tone,p,160)[256])>.799f,"A/B dry branch is latency-aligned");
    p=Parameters::neutral();writeControl(p,"stem_01.trim",std::numeric_limits<float>::quiet_NaN());
    writeControl(p,"master.gain",1e9f);tone.fill({});tone[0]={std::numeric_limits<float>::infinity(),1e-38f};
    check(std::isfinite(p.get(idx("stem_01.trim"),0))&&p.get(idx("master.gain"),0)==24&&avg(stimulus(tone,p))==0,
          "finite clamp and denormal/invalid audio handling");
    {
        RackStateBridge sensors;Engine es(sensors);Inputs k{};k[0]=tone.data();
        fillSine(tone,1500,.2f,-1.f);
        for(unsigned i=0;i<48;++i)run(es,k,out);
        const auto& m=sensors.telemetry.latest();
        check(m.valid[0]&&m.sensors[0][3]<-.999f&&m.sensors[0][2]>0&&m.sensors[0][0]>0,
              "live noise, high-band and negative phase telemetry");
        check(m.advice==Advice::Phase&&std::string_view(advisorText(m.advice)).find("mono")!=std::string_view::npos,
              "advisor emits a read-only phase recommendation");
        sensors.set(idx("master.dsp_only"),1,0);run(es,k,out);
        check(sensors.telemetry.latest().advice==Advice::Ready&&avg(out)>0,"DSP-only hides advisor without muting audio");
    }
    {
        RackStateBridge ramp;Engine es(ramp);Inputs k{};tone.fill({.2f,.2f});k[0]=tone.data();
        ramp.set(idx("master.gain"),-24,0);
        for(unsigned i=0;i<32;++i)run(es,k,out);
        const float start=out.back().l;
        ramp.resetAllToZero();run(es,k,out);
        float jump=std::abs(out[0].l-start);
        for(unsigned i=1;i<N;++i)jump=std::max(jump,std::abs(out[i].l-out[i-1].l));
        check(jump<.002f&&out.back().l>.15f,"active reset slews master without a discontinuity");
    }
    {
        RackStateBridge sensor;Engine e(sensor);Block sample{};Inputs k{};k[0]=sample.data();
        sample.fill({.5f,.5f});run(e,k,out);
        sample.fill({.03f,.03f});
        for(unsigned i=0;i<13;++i)run(e,k,out);
        check(sensor.telemetry.latest().sensors[0][1]>100.f,"tail sensor measures the duration of a synthetic quiet tail");
        sample.fill({});sample[200]={.8f,.8f};run(e,k,out);
        check(sensor.telemetry.latest().sensors[0][4]>.75f,"click sensor detects an isolated synthetic impulse");
    }
    check(allocations.load()==0,"zero observed standard heap allocations on the process path");
    std::cout<<passed<<" passed, "<<failed<<" failed\n";
    return failed?1:0;
}
