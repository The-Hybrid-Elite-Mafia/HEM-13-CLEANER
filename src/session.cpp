#include "hem/session.hpp"
#include <algorithm>
#include <stdexcept>

namespace hem {
RenderResult render(const Paths& paths,const Parameters& state,const std::atomic_bool* cancel,
                    const std::function<void(const Meters&)>& update) {
    std::array<Track,stemCount> tracks;RenderResult result;std::size_t frames=0,total=0;
    constexpr std::size_t maxTotal=64000000;
    for(unsigned i=0;i<stemCount;++i)if(!paths[i].empty()){
        if(cancel&&cancel->load(std::memory_order_relaxed))throw std::runtime_error("Cancelled");
        tracks[i]=loadWav(paths[i]);if(!result.rate)result.rate=tracks[i].rate;
        if(result.rate!=tracks[i].rate)throw std::runtime_error("All stems must have the same sample rate");
        total+=tracks[i].samples.size();
        if(total>maxTotal)throw std::runtime_error("Combined input exceeds the 64 million frame memory limit");
        frames=std::max(frames,tracks[i].samples.size());
    }
    if(!frames)throw std::runtime_error("No input audio");
    RackStateBridge bridge;bridge.replace(state);Engine e(bridge,result.rate);
    constexpr std::size_t block=256;
    std::array<std::array<Stereo,block>,stemCount> input{};
    std::array<Stereo,block> out{};
    result.samples.resize(frames);
    for(std::size_t pos=0;pos<frames+Engine::latencySamples();pos+=block){
        if(cancel&&cancel->load(std::memory_order_relaxed))throw std::runtime_error("Cancelled");
        const std::size_t size=std::min(block,frames+Engine::latencySamples()-pos);Inputs buf{};
        for(unsigned k=0;k<stemCount;++k){
            const auto& x=tracks[k].samples;
            if(pos>=x.size())continue;
            if(x.size()-pos>=size){buf[k]=x.data()+pos;continue;}
            input[k].fill({});std::copy_n(x.data()+pos,x.size()-pos,input[k].data());buf[k]=input[k].data();
        }
        e.process(buf,out.data(),size);
        if(update && (pos%(block*16)==0))update(bridge.telemetry.latest());
        for(std::size_t k=0;k<size;++k)if(pos+k>=Engine::latencySamples())
            result.samples[pos+k-Engine::latencySamples()]=out[k];
    }
    result.telemetry=bridge.telemetry.latest();return result;
}
void applyStemPreset(Parameters& p,unsigned s,unsigned preset) noexcept {
    if(s>=stemCount||preset>=presetNames.size())return;
    p.set(s*stemSlots+5,static_cast<float>(preset),s);
    for(unsigned i=stemCount*stemSlots;i<sensorBegin;++i)p.set(i,slots[i].neutral,s);
    const auto set=[&](std::string_view id,float x){p.set(static_cast<unsigned>(slotIndex(id)),x,s);};
    if(preset==1){set("filter.highpass",70);set("deess.depth",6);set("deess.threshold",-25);}
    if(preset==2){set("declick.reduction",.45f);set("mcra.attenuation",6);set("mcra.threshold",-44);}
}
}
