#include "hem/session.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace {
void param(hem::Parameters& p,int slot,unsigned stem,float v){p.set(static_cast<unsigned>(slot),v,stem);}
void usage(){
    std::cerr<<"HEM-13-CLEANER render --out mix.wav [--set slot.id=value] [--stem-set N:slot.id=value] <01.wav> ... <13.wav>\n"
    "Use '-' for an empty strip. Paths are positional. Output is stereo float WAV; input sample rates must match.\n";
}
}
int main(int argc,char** argv) {
    try{
        if(argc<2||std::string_view(argv[1])!="render"){usage();return 2;}
        std::filesystem::path output;
        hem::Paths source;
        auto state=hem::Parameters::neutral();unsigned n=0;
        for(int i=2;i<argc;++i){
            std::string_view a=argv[i];
            if(a=="--out"){
                if(++i==argc)throw std::runtime_error("Missing --out path");
                output=argv[i];
            }else if(a=="--set"||a=="--stem-set"){
                if(++i==argc)throw std::runtime_error("Missing setting");
                unsigned stem=0;std::string_view expr=argv[i];
                if(a=="--stem-set"){
                    const auto c=expr.find(':');if(c==expr.npos)throw std::runtime_error("Use stem index N:");
                    auto rr=std::from_chars(expr.data(),expr.data()+c,stem);
                    if(rr.ec!=std::errc()||rr.ptr!=expr.data()+c||!stem||stem>hem::stemCount)
                        throw std::runtime_error("Stem index must be 1-13");
                    --stem;expr.remove_prefix(c+1);
                }
                const auto e=expr.find('=');if(e==expr.npos)throw std::runtime_error("Expected id=value");
                const int s=hem::slotIndex(expr.substr(0,e));
                if(s<0||(hem::slots[static_cast<unsigned>(s)].kind!="knob"&&hem::slots[static_cast<unsigned>(s)].kind!="toggle"))
                    throw std::runtime_error("Not a writable control ID");
                float x{};auto rr=std::from_chars(expr.data()+e+1,expr.data()+expr.size(),x);
                if(rr.ec!=std::errc()||rr.ptr!=expr.data()+expr.size()||!std::isfinite(x))throw std::runtime_error("Invalid setting");
                param(state,s,stem,x);
            }else{
                if(n==source.size())throw std::runtime_error("At most 13 positional stems");
                if(a!="-")source[n]=argv[i];
                ++n;
            }
        }
        if(output.empty())throw std::runtime_error("Missing --out");
        if(std::filesystem::exists(output))throw std::runtime_error("Output already exists; refusing to overwrite");
        const auto mix=hem::render(source,state);
        hem::saveWav(output,mix.rate,mix.samples);
        std::cout<<"Rendered "<<mix.samples.size()<<" frames @ "<<mix.rate<<" Hz; "
                 <<hem::Engine::latencySamples()<<" samples compensated.\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
