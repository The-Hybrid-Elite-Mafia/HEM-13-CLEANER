#include "hem/wav.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
namespace hem {
namespace {
using B=unsigned char;
std::uint32_t u(const B* p,unsigned n) noexcept {
    std::uint32_t v=0;for(unsigned i=0;i<n;++i)v|=std::uint32_t(p[i])<<(8*i);return v;
}
void put(std::ostream& f,std::uint32_t v,unsigned n) {
    for(unsigned i=0;i<n;++i)f.put(static_cast<char>((v>>(8*i))&255u));
}
float value(const B* b,unsigned n,bool floating) noexcept {
    auto v=u(b,n);float x{};
    if(floating)x=std::bit_cast<float>(v);
    else if(n==1)x=(static_cast<float>(v)-128.f)/128.f;
    else {
        if(n<4&&(v&(std::uint32_t(1)<<(n*8-1))))v|=(0xffffffffu<<(n*8));
        x=static_cast<float>(std::bit_cast<std::int32_t>(v))/std::ldexp(1.f,static_cast<int>(n*8-1));
    }
    return std::isfinite(x)?std::clamp(x,-64.f,64.f):0.f;
}
}
Track loadWav(const std::filesystem::path& path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if(!f)throw std::runtime_error("Could not open input WAV");
    const auto bytes=f.tellg();
    B h[40]{};
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(h),12)||std::memcmp(h,"RIFF",4)||std::memcmp(h+8,"WAVE",4))
        throw std::runtime_error("Expected little-endian RIFF WAVE");
    const auto limit=std::min<std::uint64_t>(static_cast<std::uint64_t>(bytes),u(h+4,4)+8ull);
    std::uint64_t offset=12,start=0,n=0; unsigned enc=0,channels=0,rate=0,align=0,bits=0;
    while(offset+8<=limit){
        f.seekg(static_cast<std::streamoff>(offset));
        if(!f.read(reinterpret_cast<char*>(h),8))break;
        const auto size=u(h+4,4);offset+=8;
        if(size>limit-offset)throw std::runtime_error("Truncated WAV chunk");
        if(!std::memcmp(h,"fmt ",4)&&size>=16){
            if(!f.read(reinterpret_cast<char*>(h),std::min(size,40u)))break;
            enc=u(h,2);channels=u(h+2,2);rate=u(h+4,4);align=u(h+12,2);bits=u(h+14,2);
            if(enc==0xfffe&&size>=40){
                constexpr B guidTail[]{0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
                const auto tag=u(h+24,4);
                if(std::memcmp(h+28,guidTail,12)||(tag!=1&&tag!=3))throw std::runtime_error("Unsupported WAV extensible subformat");
                enc=tag;
            }
        }else if(!std::memcmp(h,"data",4)&&!start){start=offset;n=size;}
        offset+=size+(size&1u);
    }
    if((enc!=1&&enc!=3)||(enc==3&&bits!=32)||bits<8||bits>32||bits%8||
       (channels!=1&&channels!=2)||align!=channels*(bits/8)||rate<32000||rate>192000||
       !start||!n||n%align)throw std::runtime_error("Use mono/stereo PCM or 32-bit float WAV at 32-192 kHz");
    constexpr std::size_t cap=16000000; // explicit per-stem memory bound
    if(n/align>cap)throw std::runtime_error("WAV exceeds 16 million frames");
    Track t{rate,{}};t.samples.resize(static_cast<std::size_t>(n/align));f.seekg(static_cast<std::streamoff>(start));
    std::array<B,8192> buf{};
    for(std::size_t i=0;i<t.samples.size();){
        const auto count=std::min(t.samples.size()-i,buf.size()/align);
        if(!f.read(reinterpret_cast<char*>(buf.data()),static_cast<std::streamsize>(count*align)))
            throw std::runtime_error("Truncated WAV data");
        for(std::size_t j=0;j<count;++j){
            const B* p=buf.data()+j*align;const float a=value(p,bits/8,enc==3);
            t.samples[i+j]={a,channels==2?value(p+bits/8,bits/8,enc==3):a};
        }
        i+=count;
    }
    return t;
}
void saveWav(const std::filesystem::path& p,unsigned rate,const std::vector<Stereo>& audio) {
    if(audio.size()>(0xffffffffu-48u)/8u)throw std::runtime_error("Output exceeds RIFF limit");
    std::ofstream f(p,std::ios::binary|std::ios::trunc);
    if(!f)throw std::runtime_error("Could not open output WAV");
    const auto bytes=static_cast<std::uint32_t>(audio.size()*8);
    f.write("RIFF",4);put(f,bytes+48u,4);f.write("WAVEfmt ",8);put(f,16,4);
    put(f,3,2);put(f,2,2);put(f,rate,4);put(f,rate*8,4);put(f,8,2);put(f,32,2);
    f.write("fact",4);put(f,4,4);put(f,static_cast<std::uint32_t>(audio.size()),4);
    f.write("data",4);put(f,bytes,4);
    for(auto x:audio){
        put(f,std::bit_cast<std::uint32_t>(x.l),4);
        put(f,std::bit_cast<std::uint32_t>(x.r),4);
    }
    if(!f)throw std::runtime_error("Incomplete output WAV write");
}
}
