#include "hem/dsp.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace hem {
namespace {
constexpr unsigned idx(std::string_view id) {return static_cast<unsigned>(slotIndex(id));}
float clean(float x) noexcept {
    return std::isfinite(x) && std::abs(x)>=1e-30f ? std::clamp(x,-64.0f,64.0f):0.0f;
}
float zap(float x) noexcept { return std::abs(x)>1e-24f?x:0.0f; }
float mag(Stereo x) noexcept {return std::max(std::abs(x.l),std::abs(x.r));}
float db(float x) noexcept {return 20*std::log10(std::max(x,1e-8f));}
float gain(float x) noexcept {return std::pow(10.f,x*0.05f);}
float pole(double fs,float ms) noexcept {return 1.f-std::exp(-1000.f/(static_cast<float>(fs)*ms));}
float track(float a,float b,float k) noexcept {
    if(std::abs(a-b)<1e-6f) return b;
    return a+k*(b-a);
}
Stereo lerp(Stereo a,Stereo b,float k) noexcept {return a+(b-a)*k;}
std::array<float,5> coeff(double fs,float hz,float q,unsigned mode) noexcept {
    const auto w=2.f*std::numbers::pi_v<float>*std::clamp(hz,1.f,static_cast<float>(fs)*.46f)/static_cast<float>(fs);
    const float c=std::cos(w),s=std::sin(w),alpha=s/(2*q),d=1/(1+alpha);
    if(mode==0) return {(1+c)*.5f*d,-(1+c)*d,(1+c)*.5f*d,-2*c*d,(1-alpha)*d};
    if(mode==1) return {(1-c)*.5f*d,(1-c)*d,(1-c)*.5f*d,-2*c*d,(1-alpha)*d};
    return {alpha*d,0,-alpha*d,-2*c*d,(1-alpha)*d};
}
}
float BandNoise::run(float x,float threshold,float amount,float smooth,float release,bool rollover) noexcept {
    // Minimum-controlled recursive averaging, evaluated in each of four bands:
    // two overlapping minima windows drive signal-presence probability.
    const float p=x*x;
    power=zap(power+smooth*(p-power));
    minNow=std::min(minNow,power);
    if(rollover){minPrev=minNow;minNow=power;}
    const auto m=std::min(minNow,minPrev);
    const float prob=std::clamp((power/(m+1e-14f)-1.35f)*.3f,0.f,1.f);
    const float alpha=smooth*(1-.97f*prob);
    floor=zap(floor+alpha*(power-floor));
    const float ratio=floor/(power+1e-14f);
    const float reduction=(floor<=threshold)?std::clamp(ratio*.85f,0.f,1.f):0.f;
    const float target=1.f-amount*reduction;
    gain=track(gain,target,target<gain?.025f:release);
    return x*gain;
}
float Bq::run(float x,const std::array<float,5>& c) noexcept {
    const float y=c[0]*x+z1;
    z1=zap(c[1]*x-c[3]*y+z2);
    z2=zap(c[2]*x-c[4]*y);
    if(!std::isfinite(y)){z1=z2=0;return 0;}
    return zap(y);
}
Engine::Engine(RackStateBridge& b,double sr) noexcept:
    bridge_(b),sr_(std::isfinite(sr)?std::clamp(sr,32000.0,192000.0):48000.0) {}
void Engine::process(const Inputs& in,Stereo* out,std::size_t frames) noexcept {
    if(!out||frames==0) return;
    const auto& p=bridge_.commands.latest();
    const unsigned selection=std::min(p.selected,stemCount-1);
    if(p.resetEpoch!=seen_){ // Preserve IIR history and delayed audio, slew targets; clear diagnostic history.
        seen_=p.resetEpoch; hold_=cool_=0; advice_=Advice::Ready;
        for(auto& s:stems_){s.envelope=s.hiEnergy=s.energy=s.ll=s.rr=s.lr=s.tailPeak=s.tailMs=0;}
    }
    Meters m; m.selected=selection; m.resetEpoch=seen_;
    const auto ctl=[&](unsigned id){return p.get(id,selection);};
    const float slew=pole(sr_,6), sensorK=pole(sr_,80);
    const float hiK=pole(sr_,0.035f), peakFall=1-pole(sr_,130);
    const float splitK[3]{pole(sr_,.80f),pole(sr_,.15f),pole(sr_,.033f)};
    const auto minWindow=static_cast<unsigned>(sr_*.18);
    const float outG=gain(ctl(idx("master.gain")));
    const bool trueBypass=ctl(idx("master.true_bypass"))>.5f;
    const float wetTarget=(trueBypass||ctl(idx("master.compare"))>.5f)?0.f:1.f;
    bool solo=false;
    for(unsigned s=0;s<stemCount;++s) solo|=ctl(s*stemSlots+2)>.5f;
    std::fill_n(out,frames,Stereo{});
    // Aligned dry sum is kept independently: true bypass skips DSP and master trim.
    // Compute master gains per frame after folding tracks; apply master gain per stem using
    // the same sample-indexed ramp computed from the starting value for each stem.
    float wetEnd=wet_, masterEnd=master_,hardEnd=hardDry_;
    for(unsigned j=0;j<stemCount;++j) {
        auto& s=stems_[j];const auto v=[&](unsigned id){return p.get(id,j);};
        const auto off=[&](unsigned id){return v(id)>.5f;};
        const bool noData=in[j]==nullptr;
        const float trim=gain(v(j*stemSlots+4));
        const float route=(v(j*stemSlots+3)>.5f||(solo&&v(j*stemSlots+2)<.5f))?0.f:1.f;
        const float hp=v(idx("filter.highpass")),lp=v(idx("filter.lowpass"));
        const bool steep=off(idx("filter.steep"));
        const auto dc=coeff(sr_,v(idx("dc.cutoff")),.707f,0);
        const auto high=coeff(sr_,hp,.707f,0),low=coeff(sr_,lp,.707f,1);
        const auto n=coeff(sr_,v(idx("notch.frequency")),v(idx("notch.q")),2);
        const auto ess=coeff(sr_,v(idx("deess.frequency")),1.15f,2);
        const float noiseThr=gain(v(idx("mcra.threshold")));
        const float noiseAmount=1-gain(-v(idx("mcra.attenuation")));
        const float noiseSmooth=.0005f+.016f*(1-v(idx("mcra.smoothing")));
        const float noiseRelease=pole(sr_,v(idx("mcra.release")));
        const float gateThr=gain(v(idx("gate.threshold"))), gateFloor=gain(-v(idx("gate.range")));
        const float gateOpen=pole(sr_,v(idx("gate.attack"))),gateClose=pole(sr_,v(idx("gate.release")));
        const float clickThr=gain(v(idx("declick.sensitivity"))), width=v(idx("declick.width"));
        const float notchMax=1-gain(-v(idx("notch.cut")));
        const float deessThreshold=gain(v(idx("deess.threshold")));
        const float deessDepth=1-gain(-v(idx("deess.depth")));
        const float essRelease=pole(sr_,45);
        const float limThreshold=gain(std::min(v(idx("limiter.threshold")),v(idx("limiter.ceiling"))));
        const float limCeil=gain(v(idx("limiter.ceiling")));
        const float limRelease=pole(sr_,v(idx("limiter.release")));
        const std::array<float,8> enabled{
            off(idx("dc.enabled"))&&!off(idx("dc.bypass"))?1.f:0.f,
            (hp>0||lp<24000)&&!off(idx("filter.bypass"))?1.f:0.f,
            noiseAmount,gateFloor<1?1.f:0.f,
            off(idx("declick.bypass"))?0.f:v(idx("declick.reduction")),
            off(idx("notch.bypass"))?0.f:notchMax,
            off(idx("deess.bypass"))?0.f:deessDepth,
            !off(idx("limiter.bypass"))&&limThreshold<1?1.f:0.f};
        float noiseReduction=0,essReduction=0,limReduction=0,clickMax=0;
        float wet=wet_,master=master_,hard=hardDry_;
        // The user can process all tracks or leave the same rack in dry audition.
        for(std::size_t i=0;i<frames;++i){
            const Stereo raw=noData?Stereo{}:Stereo{clean(in[j][i].l),clean(in[j][i].r)};
            const Stereo delayed=s.rawDelay;s.rawDelay=raw;
            const float inp=mag(delayed);
            s.envelope=std::max(inp,s.envelope*peakFall);
            s.trim=track(s.trim,trim,slew);s.route=track(s.route,route,slew);
            wet=track(wet,wetTarget,slew); hard=track(hard,trueBypass?1.f:0.f,slew); master=track(master,trueBypass?1.f:outG,slew);
            for(unsigned k=0;k<enabled.size();++k) s.blend[k]=track(s.blend[k],enabled[k],slew);

            // De-click aligned with the universal one-sample dry latency. A lone
            // outlier is interpolated between neighbors; width sets the guard tolerance.
            const Stereo mid=(s.older+raw)*.5f;
            const Stereo spike=delayed-mid;
            const float departure=mag(spike);
            const float threshold=std::max(clickThr,width*mag(raw-s.older)+.015f);
            const float clickCandidate=std::max(0.f,departure-width*mag(raw-s.older));
            clickMax=std::max(clickMax,clickCandidate);
            Stereo x=delayed;
            if(departure>threshold)x=lerp(x,mid,s.blend[4]*std::clamp((departure-threshold)/(threshold+.015f),0.f,1.f));
            s.older=delayed;
            const Stereo dcOut=s.dc.run(x,dc);
            if(s.blend[0]>0)x=lerp(x,dcOut,s.blend[0]);
            Stereo filtered=x;
            if(hp>0 || s.blend[1]>0) {
                const Stereo f1=s.hp[0].run(filtered,high),f2=s.hp[1].run(f1,high);
                if(hp>0) filtered=steep?f2:f1;
            }
            const Stereo l1=s.lp[0].run(filtered,low),l2=s.lp[1].run(l1,low);
            if(lp<24000) filtered=steep?l2:l1;
            if(s.blend[1]>0) x=lerp(x,filtered,s.blend[1]);

            const bool roll=++s.clock>=minWindow;
            if(roll)s.clock=0;
            for(unsigned k=0;k<3;++k) s.split[k]=lerp(s.split[k],x,splitK[k]);
            const std::array<Stereo,4> band{s.split[0],s.split[1]-s.split[0],s.split[2]-s.split[1],x-s.split[2]};
            Stereo noise{};float nr=0;
            for(unsigned k=0;k<4;++k){
                noise.l+=s.bands[k][0].run(band[k].l,noiseThr*noiseThr,s.blend[2],noiseSmooth,noiseRelease,roll);
                noise.r+=s.bands[k][1].run(band[k].r,noiseThr*noiseThr,s.blend[2],noiseSmooth,noiseRelease,roll);
                nr+=2-s.bands[k][0].gain-s.bands[k][1].gain;
            }
            noiseReduction=std::max(noiseReduction,nr*.125f);
            if(s.blend[2]>0||nr>1e-6f)x=noise;

            const float gateWant=s.envelope<gateThr?1-(1-gateFloor)*s.blend[3]:1.f;
            s.duck=track(s.duck,gateWant,gateWant>s.duck?gateOpen:gateClose); if(s.duck!=1)x=x*s.duck;
            const Stereo nx=s.notch.run(x,n);
            if(s.blend[5]>0)x=x-nx*(s.blend[5]*std::clamp(mag(nx)*5.f,0.f,1.f));
            const Stereo ex=s.ess.run(x,ess);
            const float pk=mag(ex);
            const float eg=1-s.blend[6]*std::max(0.f,1-deessThreshold/(pk+1e-12f));
            s.essGain=track(s.essGain,eg,eg<s.essGain?.24f:essRelease);
            essReduction=std::max(essReduction,1-s.essGain);
            if(s.essGain!=1)x=x-ex*(1-s.essGain);
            const float peak=mag(x);
            const float target=(peak>limThreshold)?limThreshold/std::max(peak,1e-12f):1.f;
            s.limit=target<s.limit?target:track(s.limit,target,limRelease);
            if(s.blend[7]>0){const Stereo limited{
                std::clamp(x.l*s.limit,-limCeil,limCeil),std::clamp(x.r*s.limit,-limCeil,limCeil)};
                x=lerp(x,limited,s.blend[7]);limReduction=std::max(limReduction,(1-s.limit)*s.blend[7]);}

            s.hiLow=lerp(s.hiLow,delayed,hiK);
            const float hi=mag(delayed-s.hiLow);
            s.hiEnergy=zap(s.hiEnergy+sensorK*(hi*hi-s.hiEnergy));
            s.energy=zap(s.energy+sensorK*(inp*inp-s.energy));
            s.ll=zap(s.ll+sensorK*(delayed.l*delayed.l-s.ll));
            s.rr=zap(s.rr+sensorK*(delayed.r*delayed.r-s.rr));
            s.lr=zap(s.lr+sensorK*(delayed.l*delayed.r-s.lr));
            if(inp>s.tailPeak*.65f && inp>.004f){
                s.tailPeak=std::max(inp,s.tailPeak*peakFall); s.tailMs=0;
            }else if(inp>s.tailPeak*.025f&&s.tailPeak>.008f&&inp>.0006f) {
                s.tailMs=std::min(2000.f,s.tailMs+1000.f/static_cast<float>(sr_));
            }else {s.tailPeak*=peakFall;s.tailMs*=1-sensorK;}
            const Stereo dry=delayed*(s.trim*s.route);
            const Stereo processed=x*(s.trim*s.route);
            const Stereo bypass=lerp(dry,delayed*s.route,hard);
            out[i]=out[i]+lerp(bypass,processed,wet)*master;
        }
        wetEnd=wet; masterEnd=master;hardEnd=hard;
        m.level[j]=std::clamp(s.envelope*s.trim*s.route,0.f,1.f);
        m.reduction[j]={noiseReduction,essReduction,limReduction};
        const bool valid=s.energy>1e-11f;
        m.valid[j]=valid;
        float floor=0;for(unsigned k=0;k<4;++k) floor+=s.bands[k][0].floor+s.bands[k][1].floor;
        const float corr=(s.ll>1e-11f&&s.rr>1e-11f)?std::clamp(s.lr/std::sqrt(s.ll*s.rr),-1.f,1.f):0.f;
        m.sensors[j]=valid?std::array<float,5>{std::sqrt(floor*.5f),s.tailMs,
            std::clamp(std::sqrt(s.hiEnergy/(s.energy+1e-12f)),0.f,1.f),corr,clickMax}:std::array<float,5>{};
    }
    wet_=wetEnd; master_=masterEnd;hardDry_=hardEnd;
    for(std::size_t i=0;i<frames;++i){out[i]={clean(out[i].l),clean(out[i].r)};
        m.master[0]=std::max(m.master[0],std::abs(out[i].l));
        m.master[1]=std::max(m.master[1],std::abs(out[i].r));}
    // "DSP only" retains audio/DSP and meters but suppresses advisor decisions.
    const auto x=m.sensors[selection]; Advice candidate=Advice::Ready;
    if(m.valid[selection]&&ctl(idx("master.dsp_only"))<.5f){
        if(db(x[4])>ctl(idx("sensor.click.threshold")))candidate=Advice::Click;
        else if(x[3]<ctl(idx("sensor.phase.threshold"))&&x[3]<0)candidate=Advice::Phase;
        else if(x[2]>ctl(idx("sensor.shimmer.threshold")))candidate=Advice::Shimmer;
        else if(x[1]>=ctl(idx("sensor.echo.threshold")))candidate=Advice::Tail;
        else if(db(x[0])>=ctl(idx("sensor.noise.threshold")))candidate=Advice::Noise;
    }
    const auto step=static_cast<unsigned>(std::min<std::size_t>(frames,static_cast<unsigned>(sr_)));
    cool_=cool_>step?cool_-step:0;
    if(!m.valid[selection]||ctl(idx("master.dsp_only"))>.5f){advice_=Advice::Ready;hold_=0;}
    else if(candidate!=Advice::Ready&&candidate==advice_)hold_=static_cast<unsigned>(sr_*.45);
    else if(candidate!=Advice::Ready&&!cool_){advice_=candidate;hold_=static_cast<unsigned>(sr_*.45);cool_=static_cast<unsigned>(sr_*.65);}
    else if(hold_>step) hold_-=step;
    else {hold_=0;advice_=Advice::Ready;}
    m.advice=advice_;bridge_.telemetry.publish(m);
}
const char* advisorText(Advice a) noexcept {
    switch(a){
    case Advice::Noise:return "NOISE FLOOR ELEVATED: audition modest noise attenuation.";
    case Advice::Tail:return "LONG TAIL: audition quiet gaps before changing the gate.";
    case Advice::Shimmer:return "HIGH-BAND ENERGY: audition a shallow de-ess or narrow notch.";
    case Advice::Phase:return "NEGATIVE CORRELATION: check this stem in mono.";
    case Advice::Click:return "ISOLATED SPIKE: audition a small de-click reduction.";
    default:return "READY / ZEROED (NO FAULT)";
    }
}
} // namespace hem
