#ifdef _WIN32
#include "hem/session.hpp"
#include "rack/PluginRackWindow.hpp"
#include "vst/InsertChain.hpp"
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <stdexcept>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace Gdiplus;
using namespace hem;
constexpr UINT refresh=WM_APP+1, finished=WM_APP+2, rackTimer=WM_APP+3;
constexpr unsigned resetId=1, exportId=2, analyzeId=3, auditionId=4, stopId=5, pluginsId=6;
float magnitude(Stereo v){return std::max(std::abs(v.l),std::abs(v.r));}
constexpr unsigned index(std::string_view id){return static_cast<unsigned>(slotIndex(id));}
std::wstring ww(std::string_view x){return {x.begin(),x.end()};}
std::wstring fromUtf8(const char* x){
    int n=MultiByteToWideChar(CP_UTF8,0,x,-1,nullptr,0);
    if(n<=1)return L"Operation failed.";
    std::wstring ret(static_cast<std::size_t>(n),0);MultiByteToWideChar(CP_UTF8,0,x,-1,ret.data(),n);
    ret.pop_back();return ret;
}
struct ImageTransform {
    float scale=1,x{},y{};
    RectF rect(const Slot& s) const {return {x+scale*s.x,y+scale*s.y,scale*s.w,scale*s.h};}
    int hit(int px,int py) const {
        for(unsigned i=0;i<slots.size();++i){const auto r=rect(slots[i]);
            if(px>=r.X&&px<r.GetRight()&&py>=r.Y&&py<r.GetBottom())return static_cast<int>(i);}
        return -1;
    }
};
struct Notice {int mode{};std::wstring error;std::vector<char> playback;int plugins{};};
class Window {
    HWND hwnd_{};
    std::filesystem::path assets_;
    std::unique_ptr<Bitmap> plate_,atlas_;
    Paths paths_{};
    RackStateBridge bridge_;
    TripleMailbox<Meters> uiMeters_;
    Meters meters_{};
    std::atomic_bool cancel_{false};
    std::jthread worker_;
    bool busy_{false};
    unsigned selected_{};
    int hover_=-1, drag_=-1, startY_{};
    float initial_{};
    ImageTransform t_;
    std::vector<char> playback_;
    // Plug-in rack: up to 6 of the user's VST3 plug-ins on the master output,
    // applied to Audition and Export (Analyze meters show the cleanup alone).
    hem::vst::InsertChain chain_;
    std::unique_ptr<hem::rack::PluginRackWindow> rack_;
    std::wstring status_=L"Load WAV stems by clicking the upper black slots.  F1 Reset   F2 Export   F3 Analyze   F4 Audition   F5 Plug-ins   Esc Stop";
    void text(Graphics& g,const std::wstring& s,RectF r,float size,Color c,bool vertical=false) {
        FontFamily family(L"Segoe UI");Font font(&family,std::clamp(size,7.f,17.f),FontStyleRegular,UnitPixel);
        SolidBrush ink(c);StringFormat fmt;fmt.SetAlignment(StringAlignmentCenter);
        fmt.SetLineAlignment(StringAlignmentCenter);fmt.SetTrimming(StringTrimmingEllipsisCharacter);
        if(vertical){
            auto state=g.Save();g.TranslateTransform(r.X+r.Width*.5f,r.Y+r.Height*.5f);
            g.RotateTransform(-90.f);
            g.DrawString(s.c_str(),-1,&font,RectF(-r.Height*.5f,-r.Width*.5f,r.Height,r.Width),&fmt,&ink);
            g.Restore(state);
        }else g.DrawString(s.c_str(),-1,&font,r,&fmt,&ink);
    }
    void sprite(Graphics& g,std::string_view id,RectF box,float angle=0,float brightness=1.f) {
        if(!atlas_)return;
        for(const auto& a:sprites)if(a.id==id){
            const auto state=g.Save();g.TranslateTransform(box.X+box.Width*.5f,box.Y+box.Height*.5f);g.RotateTransform(angle);
            RectF r(-box.Width*.5f,-box.Height*.5f,box.Width,box.Height);
            ImageAttributes attr;
            if(brightness!=1.f) {
                const ColorMatrix matrix{{{brightness,0,0,0,0},{0,brightness,0,0,0},{0,0,brightness,0,0},
                    {0,0,0,1,0},{0,0,0,0,1}}};
                attr.SetColorMatrix(&matrix);
            }
            g.DrawImage(atlas_.get(),r,static_cast<float>(a.x),static_cast<float>(a.y),
                static_cast<float>(a.w),static_cast<float>(a.h),UnitPixel,brightness==1.f?nullptr:&attr);
            g.Restore(state);break;
        }
    }
    void fill(Graphics& g,RectF r,Color col){SolidBrush b(col);g.FillRectangle(&b,r);}
    void drawMeter(Graphics& g,const Slot& s,RectF r,float q) {
        sprite(g,s.sprite,r);
        const bool vert=s.sprite=="meter_v";const bool phase=s.sprite=="correlation";
        r.Inflate(-r.Width*.12f,-r.Height*.18f);
        if(phase){
            if(meters_.valid[selected_]){
                auto x=r.X+(std::clamp(q,-1.f,1.f)+1.f)*.5f*r.Width;
                fill(g,{x-1,r.Y,2,r.Height},Color(255,236,184,72));
            }return;
        }
        const int n=vert?11:s.sprite=="meter_gr"?8:12;
        const int count=static_cast<int>(std::ceil(std::clamp(q,0.f,1.f)*n));
        for(int i=0;i<count;++i){
            const auto color=i<n*2/3?Color(255,54,214,230):i<n-1?Color(255,255,180,55):Color(255,241,93,60);
            if(vert){float h=r.Height/n;fill(g,{r.X,r.GetBottom()-(i+1)*h,r.Width,h*.58f},color);}
            else{float w=r.Width/n;fill(g,{r.X+i*w,r.Y,w*.66f,r.Height},color);}
        }
    }
    float readDisplay(unsigned id) const {
        if(id<stemCount*stemSlots)return meters_.level[id/stemSlots];
        const auto s=slots[id].id;
        if(s=="mcra.reduction")return meters_.reduction[selected_][0];
        if(s=="deess.reduction")return meters_.reduction[selected_][1];
        if(s=="limiter.reduction")return meters_.reduction[selected_][2];
        const auto a=meters_.sensors[selected_];
        if(s=="sensor.noise.meter")return a[0]<=0?0:std::clamp((80+20*std::log10(a[0]))/80,0.f,1.f);
        if(s=="sensor.echo.meter")return a[1]/2000;
        if(s=="sensor.shimmer.meter")return a[2];
        if(s=="sensor.phase.meter")return a[3];
        if(s=="sensor.click.meter")return a[4];
        return 0;
    }
    static float angle(float value,const Slot& s) {
        // 12 o'clock is the exact reset anchor, even for parameters with a safe
        // nonzero neutral value. Each interval is independently normalized.
        if(value==s.neutral)return 0;
        return value<s.neutral ? -130*(s.neutral-value)/(s.neutral-s.min):
            130*(value-s.neutral)/(s.max-s.neutral);
    }
    void renderFrame(HDC dc,RECT r) {
        const auto w=r.right-r.left,h=r.bottom-r.top;
        if(w<=0||h<=26)return;
        Bitmap buffer(w,h,PixelFormat32bppPARGB);
        Graphics g(&buffer);g.Clear(Color(255,8,8,10));
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetSmoothingMode(SmoothingModeAntiAlias);g.SetPixelOffsetMode(PixelOffsetModeHalf);
        t_.scale=std::min(static_cast<float>(w)/plateWidth,static_cast<float>(h-26)/plateHeight);
        t_.x=(w-t_.scale*plateWidth)*.5f;t_.y=(h-26-t_.scale*plateHeight)*.5f;
        if(plate_)g.DrawImage(plate_.get(),RectF(t_.x,t_.y,t_.scale*plateWidth,t_.scale*plateHeight));
        for(unsigned i=0;i<slots.size();++i){
            const auto& s=slots[i];auto b=t_.rect(s);
            const float v=bridge_.edit().get(i,selected_);
            if(s.kind=="knob")sprite(g,s.sprite,b,angle(v,s));
            else if(s.kind=="toggle"){
                sprite(g,s.sprite,b,v>.5f&&s.sprite=="toggle"?180.f:0.f);
                if(v>.5f){Pen line(Color(255,48,213,233),1.f);g.DrawRectangle(&line,b);}
            }else if(s.kind=="meter")drawMeter(g,s,b,readDisplay(i));
            else if(s.kind=="vu"){
                const auto meter=meters_.master[s.id=="master.vu_left"?0:1];
                // The VU has a printed scale at rest; illuminate it only after a signal.
                sprite(g,"vu",b,0.f,meter>0.f?1.f:.43f);
                auto p=b;
                p.X=b.X+b.Width*.19f;p.Y=b.Y+b.Height*.50f;p.Width=b.Width*.60f;p.Height=b.Height*.09f;
                auto state=g.Save();const float ox=b.X+b.Width*.50f,oy=b.Y+b.Height*.86f;
                g.TranslateTransform(ox,oy);g.RotateTransform(-40+75*std::clamp(meter,0.f,1.f));g.TranslateTransform(-ox,-oy);
                p.X=ox-p.Width;p.Y=oy-p.Height*.5f;
                sprite(g,"needle",p);g.Restore(state);
                sprite(g,"pivot",{ox-1.8f,oy-1.8f,3.6f,3.6f});
            }else if(s.kind=="advisor"){
                text(g,ww(advisorText(meters_.advice)),b,t_.scale*11.5f,Color(255,218,229,234));
            }else if(s.kind=="input"){
                const unsigned channel=i/stemSlots;
                if(!paths_[channel].empty())text(g,paths_[channel].stem().wstring(),b,t_.scale*10.f,Color(255,152,227,239),true);
                if(channel==selected_){Pen p(Color(255,28,148,167),1.f);g.DrawRectangle(&p,b);}
            }else if(s.kind=="select"){
                text(g,presetNames[static_cast<unsigned>(v)],b,t_.scale*10.f,Color(255,205,218,225),true);
            }else if(s.kind=="value"){
                const auto a=bridge_.edit().get(index("notch.frequency"),selected_);
                if(a!=s.neutral)text(g,std::to_wstring(static_cast<int>(a)),b,t_.scale*11.f,Color(255,157,222,236));
            }
        }
        std::wstring current=status_;
        if(hover_>=0&&!busy_){
            const auto& s=slots[static_cast<unsigned>(hover_)];
            if(s.kind=="knob"){
                wchar_t number[64]{};std::swprintf(number,64,L"%.2f",bridge_.edit().get(static_cast<unsigned>(hover_),selected_));
                current=ww(s.id)+L": "+number+L" "+ww(s.unit)+L"    |    drag or mouse wheel; right-click to reset";
            }else if(s.kind=="input")current=L"Click to choose a WAV for this stem.  Right-click to clear.";
            else if(s.kind=="select")current=L"Click to cycle this stem's neutral, vocal or repair preset.";
        }
        text(g,current,{5,static_cast<float>(h)-26,static_cast<float>(w-10),25},12,Color(255,210,219,224));
        Graphics target(dc);target.DrawImage(&buffer,0,0);
    }
    std::filesystem::path choose(bool save){
        wchar_t filename[4096]{};
        if(save)wcscpy_s(filename,L"HEM-13-CLEANER-Mix.wav");
        OPENFILENAMEW d{};d.lStructSize=sizeof(d);d.hwndOwner=hwnd_;
        d.lpstrFilter=L"Wave audio (*.wav)\0*.wav\0\0";d.lpstrFile=filename;
        d.nMaxFile=static_cast<DWORD>(std::size(filename));d.lpstrDefExt=L"wav";
        d.Flags=OFN_NOCHANGEDIR|OFN_EXPLORER|OFN_PATHMUSTEXIST|(save?0:OFN_FILEMUSTEXIST);
        if(!(save?GetSaveFileNameW(&d):GetOpenFileNameW(&d)))return {};
        return filename;
    }
    void stopSound(){PlaySoundW(nullptr,nullptr,0);playback_.clear();}
    static std::vector<char> previewWave(const RenderResult& R){
        const auto n=std::min(R.samples.size(),static_cast<std::size_t>(R.rate)*40);
        const auto bytes=static_cast<std::uint32_t>(n*4);
        std::vector<char> data;data.reserve(static_cast<std::size_t>(bytes)+44);
        auto id=[&](const char* s){data.insert(data.end(),s,s+4);};
        auto put=[&](std::uint32_t v,unsigned count){for(unsigned i=0;i<count;++i)data.push_back(static_cast<char>((v>>(i*8))&255u));};
        id("RIFF");put(bytes+36,4);id("WAVE");id("fmt ");put(16,4);put(1,2);put(2,2);
        put(R.rate,4);put(R.rate*4,4);put(4,2);put(16,2);id("data");put(bytes,4);
        float peak=0;for(std::size_t i=0;i<n;++i)peak=std::max(peak,magnitude(R.samples[i]));
        const float scale=peak>.85f?.85f/peak:1.f;
        for(std::size_t i=0;i<n;++i)for(float v:{R.samples[i].l,R.samples[i].r})
            put(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(v*scale*32767))),2);
        return data;
    }
    void start(unsigned mode){
        if(busy_)return;
        std::filesystem::path save;
        if(mode==exportId){save=choose(true);if(save.empty())return;}
        stopSound();cancel_.store(false);busy_=true;status_=L"Rendering current settings locally.  Esc cancels.";
        const auto path=paths_;const auto p=bridge_.edit();
        worker_=std::jthread([this,path,p,save,mode]{
            auto notice=std::make_unique<Notice>();notice->mode=static_cast<int>(mode);
            try{
                auto result=hem::render(path,p,&cancel_,[this](const auto& m){uiMeters_.publish(m);});
                if(cancel_.load())throw std::runtime_error("Cancelled");
                if(mode!=analyzeId)notice->plugins=applyRack(result);
                if(mode==exportId){
                    if(std::filesystem::exists(save))throw std::runtime_error("Output already exists; pick a new name.");
                    hem::saveWav(save,result.rate,result.samples);
                }else if(mode==auditionId)notice->playback=previewWave(result);
            }catch(const std::exception& e){notice->error=fromUtf8(e.what());}
            if(PostMessageW(hwnd_,finished,0,reinterpret_cast<LPARAM>(notice.get())))notice.release();
        });
        InvalidateRect(hwnd_,nullptr,FALSE);
    }
    // Runs the rendered mix through the plug-in rack (worker thread; the rack
    // window refuses edits while busy_). Latency is compensated so the
    // result lines up with the original. Returns how many plug-ins ran.
    int applyRack(RenderResult& R){
        const int count=chain_.occupiedCount();
        if(count==0||R.samples.empty()||R.rate==0)return 0;
        std::string err;
        if(!chain_.setProcessSetup({static_cast<double>(R.rate),512,true},err))
            throw std::runtime_error("A plug-in refused the sample rate: "+err);
        const auto lat=static_cast<std::size_t>(std::max(0,chain_.latencySamples()));
        const std::size_t n=R.samples.size(), total=n+lat;
        std::vector<float> l(512),r(512);
        std::vector<Stereo> out;out.reserve(n);
        hem::vst::TransportInfo t;t.playing=true;
        for(std::size_t off=0;off<total&&!cancel_.load();off+=512){
            const std::size_t k=std::min<std::size_t>(512,total-off);
            for(std::size_t i=0;i<k;++i){const bool in=off+i<n;l[i]=in?R.samples[off+i].l:0.f;r[i]=in?R.samples[off+i].r:0.f;}
            chain_.process(l.data(),r.data(),static_cast<int>(k),t);
            t.samplePosition+=static_cast<std::int64_t>(k);
            for(std::size_t i=0;i<k;++i)if(off+i>=lat&&out.size()<n)out.push_back({l[i],r[i]});
        }
        if(cancel_.load())throw std::runtime_error("Cancelled");
        R.samples=std::move(out);
        return count;
    }
    void showRack(){if(rack_)rack_->show(hwnd_);}
    void action(unsigned command) {
        if(command==stopId){cancel_.store(true);stopSound();return;}
        if(command==pluginsId){showRack();return;}
        if(busy_)return;
        if(command==resetId){
            stopSound();bridge_.resetAllToZero();selected_=0;meters_={};status_=L"READY / ZEROED. Loaded WAV files kept.";
            InvalidateRect(hwnd_,nullptr,FALSE);
        }else if(command==analyzeId||command==auditionId||command==exportId)start(command);
    }
    void click(int x,int y,bool right) {
        if(busy_)return;
        const int k=t_.hit(x,y);if(k<0)return;
        const unsigned id=static_cast<unsigned>(k);const Slot& s=slots[id];
        if(id<stemCount*stemSlots){selected_=id/stemSlots;bridge_.select(selected_);}
        if(s.kind=="input"){
            if(right)paths_[selected_].clear();
            else{auto f=choose(false);if(!f.empty())paths_[selected_]=std::move(f);}
        }else if(s.kind=="select"){
            auto p=bridge_.edit();const unsigned v=right?0:(static_cast<unsigned>(p.get(id,selected_))+1)%3;
            applyStemPreset(p,selected_,v);bridge_.replace(p);
        }else if(s.kind=="toggle")bridge_.set(id,right?s.neutral:1-bridge_.edit().get(id,selected_),selected_);
        else if(s.kind=="knob"){
            if(right)bridge_.set(id,s.neutral,selected_);
            else {drag_=k;startY_=y;initial_=bridge_.edit().get(id,selected_);SetCapture(hwnd_);}
        }
        InvalidateRect(hwnd_,nullptr,FALSE);
    }
public:
    explicit Window(std::filesystem::path assets):assets_(std::move(assets)){}
    bool open(HINSTANCE h){
        auto read=[](const std::filesystem::path& p){return std::make_unique<Bitmap>(p.c_str());};
        plate_=read(assets_/L"faceplate.png");atlas_=read(assets_/L"control_atlas.png");
        if(plate_->GetLastStatus()!=Ok||atlas_->GetLastStatus()!=Ok){
            MessageBoxW(nullptr,L"The faceplate or control atlas could not be opened. Keep the assets folder with the executable.",
                L"HEM-13-CLEANER",MB_ICONERROR);return false;
        }
        WNDCLASSW c{};c.lpfnWndProc=route;c.hInstance=h;c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        c.lpszClassName=L"HEM13CleanerWindow";
        if(!RegisterClassW(&c))return false;
        const auto menu=CreateMenu();
        AppendMenuW(menu,MF_STRING,resetId,L"Reset (F1)");
        AppendMenuW(menu,MF_STRING,exportId,L"Export WAV (F2)");
        AppendMenuW(menu,MF_STRING,analyzeId,L"Analyze (F3)");
        AppendMenuW(menu,MF_STRING,auditionId,L"Audition (F4)");
        AppendMenuW(menu,MF_STRING,stopId,L"Stop (Esc)");
        AppendMenuW(menu,MF_STRING,pluginsId,L"Plug-ins (F5)");
        hwnd_=CreateWindowExW(0,c.lpszClassName,L"THE HYBRID ELITE MAFIA | HEM-13-CLEANER GPT 0.1.4",
            WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,1380,810,nullptr,menu,h,this);
        if(!hwnd_)return false;
        std::string err;
        chain_.setProcessSetup({48000.0,512,true},err);
        rack_=std::make_unique<hem::rack::PluginRackWindow>(chain_,
            hem::rack::appDataFile(L"HEM-13-CLEANER GPT",L"vst3_cache.json"),
            hem::rack::PluginRackWindow::Callbacks{
                [this]{return busy_;},
                [this](const std::string& m){if(!busy_){status_=fromUtf8(m.c_str());InvalidateRect(hwnd_,nullptr,FALSE);}}});
        rack_->startScan(false);
        SetTimer(hwnd_,rackTimer,40,nullptr);
        return true;
    }
    static LRESULT CALLBACK route(HWND h,UINT m,WPARAM w,LPARAM l){
        Window* self=reinterpret_cast<Window*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(m==WM_NCCREATE){
            self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd_=h;SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        return self?self->message(m,w,l):DefWindowProcW(h,m,w,l);
    }
    LRESULT message(UINT m,WPARAM w,LPARAM l){
        switch(m){
        case WM_CREATE:SetTimer(hwnd_,refresh,80,nullptr);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_SIZE:InvalidateRect(hwnd_,nullptr,FALSE);return 0;
        case WM_PAINT:{
            RECT r;GetClientRect(hwnd_,&r);PAINTSTRUCT p;HDC dc=BeginPaint(hwnd_,&p);renderFrame(dc,r);EndPaint(hwnd_,&p);return 0;
        }
        case WM_KEYDOWN:
            if(w>=VK_F1&&w<=VK_F4)action(static_cast<unsigned>(w-VK_F1+1));
            else if(w==VK_F5)action(pluginsId);
            else if(w==VK_ESCAPE)action(stopId);
            return 0;
        case WM_COMMAND:action(LOWORD(w));return 0;
        case WM_MOUSEMOVE:
            hover_=t_.hit(GET_X_LPARAM(l),GET_Y_LPARAM(l));
            if(drag_>=0&&(w&MK_LBUTTON)){
                const auto id=static_cast<unsigned>(drag_);const auto& s=slots[id];
                bridge_.set(id,initial_+(startY_-GET_Y_LPARAM(l))*(s.max-s.min)/150.f,selected_);
            }
            InvalidateRect(hwnd_,nullptr,FALSE);return 0;
        case WM_MOUSEWHEEL:
            if(!busy_){
                POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ScreenToClient(hwnd_,&pt);
                const auto hit=t_.hit(pt.x,pt.y);
                if(hit>=0&&slots[static_cast<unsigned>(hit)].kind=="knob"){
                    const auto u=static_cast<unsigned>(hit);const auto& s=slots[u];
                    bridge_.set(u,bridge_.edit().get(u,selected_)+(s.max-s.min)*GET_WHEEL_DELTA_WPARAM(w)/12000.f,selected_);
                    InvalidateRect(hwnd_,nullptr,FALSE);
                }
            }return 0;
        case WM_LBUTTONDOWN:click(GET_X_LPARAM(l),GET_Y_LPARAM(l),false);return 0;
        case WM_RBUTTONDOWN:click(GET_X_LPARAM(l),GET_Y_LPARAM(l),true);return 0;
        case WM_LBUTTONUP:if(drag_>=0)ReleaseCapture();drag_=-1;return 0;
        case WM_CAPTURECHANGED:drag_=-1;return 0;
        case WM_TIMER:
            if(w==refresh&&busy_){meters_=uiMeters_.latest();InvalidateRect(hwnd_,nullptr,FALSE);}
            if(w==rackTimer&&rack_)rack_->tick();
            return 0;
        case finished:{
            std::unique_ptr<Notice> a(reinterpret_cast<Notice*>(l));
            if(worker_.joinable())worker_.join();
            busy_=false;meters_=uiMeters_.latest();
            if(!a->error.empty())status_=a->error;
            else if(a->mode==static_cast<int>(exportId))status_=a->plugins?L"Exported 32-bit float stereo WAV through "+std::to_wstring(a->plugins)+L" plug-in(s).":L"Exported 32-bit float stereo WAV.";
            else if(a->mode==static_cast<int>(auditionId)){
                playback_=std::move(a->playback);
                const bool ok=!playback_.empty()&&PlaySoundA(playback_.data(),nullptr,SND_MEMORY|SND_ASYNC|SND_NODEFAULT)!=FALSE;
                status_=ok?(a->plugins?L"Auditioning up to 40 seconds through "+std::to_wstring(a->plugins)+L" plug-in(s). Esc stops.":L"Auditioning up to 40 seconds. Esc stops."):L"Windows could not start audition playback.";
            }else status_=L"Analysis finished. Meters show the last analyzed block.";
            InvalidateRect(hwnd_,nullptr,FALSE);return 0;
        }
        case WM_CLOSE:
            cancel_.store(true);stopSound();
            if(worker_.joinable())worker_.join();
            {MSG pending;while(PeekMessageW(&pending,hwnd_,finished,finished,PM_REMOVE))
                delete reinterpret_cast<Notice*>(pending.lParam);}
            DestroyWindow(hwnd_);return 0;
        case WM_DESTROY:KillTimer(hwnd_,refresh);KillTimer(hwnd_,rackTimer);rack_.reset();chain_.clear();PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(hwnd_,m,w,l);
    }
};
}
int WINAPI wWinMain(HINSTANCE h,HINSTANCE,LPWSTR,int) {
    // The plug-in scanner starts this program as its crash-safe helper.
    if(int probeExit=0;hem::rack::runProbeFromCommandLine(probeExit))return probeExit;
    const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    ULONG_PTR token{};Gdiplus::GdiplusStartupInput input;
    if(Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)return 1;
    wchar_t me[32768]{};
    const auto len=GetModuleFileNameW(nullptr,me,static_cast<DWORD>(std::size(me)));
    int result=1;
    if(len>0&&len<std::size(me)){
        Window app(std::filesystem::path(me).parent_path()/L"assets");
        if(app.open(h)){MSG m{};int state;
            while((state=GetMessageW(&m,nullptr,0,0))>0){TranslateMessage(&m);DispatchMessageW(&m);}
            result=state<0?1:static_cast<int>(m.wParam);
        }
    }
    Gdiplus::GdiplusShutdown(token);
    if(SUCCEEDED(co))CoUninitialize();
    return result;
}
#endif
