// Passive EU scene inventory. All guest access is through Runtime::peek*; output is host-only.
#include "screen_survey.hpp"
#include "native_ui_model.hpp"
#include "video.hpp"
#include <SDL3/SDL.h>
#include "OpenGLSupport.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace eos::screen_survey {
namespace {
constexpr int W=256, H=192;
bool ram(uint32_t p, uint32_t n) { return p>=0x02000000 && uint64_t(p)+n<=0x02400000; }
std::string hex(uint64_t n) { std::ostringstream s; s<<std::hex<<n; return s.str(); }
std::string short_name(ntr::Runtime& rt,uint32_t p) {
    std::string s;
    for(int i=0;i<8;++i) { const auto c=rt.peek8(p+i); if(!c)break; s+=c>=32&&c<127?char(c):'?'; }
    return s.empty()?"-":s;
}
// The accepted main script request survives waits and completion while actor scripts
// finish the scene. Unlike ssb_info (cleared when the main routine ends), this identifies
// the scene's script consistently. EU ov11_022F800C copies the request to +0xF4;
// types 1/2 dispatch the common coroutine ID at +0xF8 via GetCoroutineInfo.
std::string script_impl(ntr::Runtime& rt) {
    const auto routine=rt.peek32(0x02325834);
    if(!ram(routine,0x124))return "none";
    const auto type=rt.peek32(routine+0xF4);
    if(type==1||type==2)return "common/"+std::to_string(int16_t(rt.peek16(routine+0xF8)));
    const auto prefix="request/"+std::to_string(type)+"/";
    // Only include fields consumed by this request type: other bytes can retain a
    // filename/ID from an earlier scene and would make keys depend on play history.
    if(type==3||type==4)return prefix+std::to_string(int16_t(rt.peek16(routine+0xFA)));
    if(type==5||type==6||type==9)return prefix+std::to_string(int16_t(rt.peek16(routine+0xFA)))+"/"+short_name(rt,routine+0xFC);
    if(type==7)return prefix+short_name(rt,routine+0xFC)+"/"+std::to_string(int16_t(rt.peek16(routine+0x106)));
    if(type==8)return prefix+std::to_string(int16_t(rt.peek16(routine+0x106)))+"/"+
        std::to_string(int16_t(rt.peek16(routine+0x108)));
    return "none";
}
std::string scene(ntr::Runtime& rt) {
    uint64_t overlays=0;
    for(int i=0;i<36;++i)if(rt.overlay_loaded(i))overlays|=uint64_t(1)<<i;
    const auto quiz=rt.overlay_loaded(13)?rt.peek32(0x0238D9E0):0;
    const bool quiz_active=ram(quiz,0x24);
    std::ostringstream s;
    s<<"eu:mode="<<rt.peek8(0x020B088C)<<":ov="<<hex(overlays);
    s<<":main="<<(rt.overlay_loaded(29)?"dungeon":quiz_active?"questionnaire":
        rt.overlay_loaded(1)?"top-menu":rt.overlay_loaded(11)?"ground":"other");
    if(rt.overlay_loaded(29)) {
        const auto d=rt.peek32(0x02354138);
        if(ram(d,0x74A))s<<":dungeon="<<rt.peek8(d+0x748)<<":floor="<<rt.peek8(d+0x749);
    } else if(rt.overlay_loaded(11)) {
        s<<":level="<<int16_t(rt.peek16(0x02325ABA));
        const auto map=rt.peek32(0x02325804);
        s<<":map="<<(ram(map,2)?int16_t(rt.peek16(map)):-1)<<":script="<<script_impl(rt);
        // GROUND_STATE_MAP / WEATHER own ground_bg objects (+0x1BE = MAP_BG id).
        for(auto a:{0x02325800u,0x0232580Cu}) {
            const auto bg=rt.peek32(a);
            s<<":bg="<<(ram(bg,0x1C0)?int16_t(rt.peek16(bg+0x1BE)):-1);
        }
        if(quiz_active)s<<":quiz="<<rt.peek32(quiz+0x20);
    }
    return s.str();
}

using Pixels=std::array<std::vector<uint32_t>,2>;
// Read the completed DS images, not the application window (no UI, inset, blur or layout).
// Keep the centre 256 DS pixels at any render scale, and restore all GL state touched.
bool pixels(const ntr::Frame& f,Pixels& out) {
    for(auto& p:out)p.resize(W*H);
    if(f.top&&f.bottom) {
        for(int s=0;s<2;++s)for(int i=0;i<W*H;++i) {
            const auto c=(s?f.bottom:f.top)[i];
            out[s][i]=(c&0xFF00FF00)|((c>>16)&255)|((c&255)<<16);
        }
        return true;
    }
    if(!f.gl_texture)return false;
    GLint read=0,pack=0,align=0,row=0,skip_rows=0,skip_pixels=0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack);
    glGetIntegerv(GL_PACK_ALIGNMENT,&align);glGetIntegerv(GL_PACK_ROW_LENGTH,&row);
    glGetIntegerv(GL_PACK_SKIP_ROWS,&skip_rows);glGetIntegerv(GL_PACK_SKIP_PIXELS,&skip_pixels);
    GLuint fb=0;glGenFramebuffers(1,&fb);glBindFramebuffer(GL_READ_FRAMEBUFFER,fb);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glPixelStorei(GL_PACK_ALIGNMENT,4);glPixelStorei(GL_PACK_ROW_LENGTH,0);
    glPixelStorei(GL_PACK_SKIP_ROWS,0);glPixelStorei(GL_PACK_SKIP_PIXELS,0);
    const int scale=std::max(1,f.scale);
    std::vector<uint32_t> raw(size_t(W)*H*scale*scale);
    bool ok=true;
    for(int screen=0;screen<2;++screen) {
        glFramebufferTextureLayer(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,f.gl_texture,0,screen);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {ok=false;break;}
        glReadPixels(f.wide_extra*scale,0,W*scale,H*scale,GL_RGBA,GL_UNSIGNED_BYTE,raw.data());
        // melonDS's screen texture has DS row zero at GL row zero (the presenter flips its UV).
        for(int y=0;y<H;++y)for(int x=0;x<W;++x)out[screen][y*W+x]=raw[size_t(y*scale)*W*scale+x*scale];
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER,read);glDeleteFramebuffers(1,&fb);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,pack);glPixelStorei(GL_PACK_ALIGNMENT,align);glPixelStorei(GL_PACK_ROW_LENGTH,row);
    glPixelStorei(GL_PACK_SKIP_ROWS,skip_rows);glPixelStorei(GL_PACK_SKIP_PIXELS,skip_pixels);
    return ok;
}
bool uniform(const std::vector<uint32_t>& p,int margin) {
    const auto colour=p[margin*W+margin]&0xFFFFFF;
    for(int y=margin;y<H-margin;++y)for(int x=margin;x<W-margin;++x)
        if((p[y*W+x]&0xFFFFFF)!=colour)return false;
    return true;
}
struct Screen {
    unsigned bg=0; bool three=false, blank=false, backdrop=false;
    int objects=0; std::set<std::string> windows;
    bool content() const {return !blank&&!backdrop;}
};
Screen screen(ntr::Runtime& rt,const std::vector<uint32_t>& p,int engine,const native_ui::Snapshot* ui) {
    Screen s;
    const auto dc=rt.peek32(0x04000000+engine*0x1000);
    s.bg=(dc>>8)&15;s.three=engine==0&&(dc&8)&&(dc&0x100);
    if(dc&0x1000)for(unsigned i=0;i<128;++i) {
        const auto a=0x07000000+engine*0x400+i*8;
        const auto a0=rt.peek16(a),a1=rt.peek16(a+2);
        if(!(a0&0x100)&&(a0&0x200))continue;
        const int shape=a0>>14,size=a1>>14;
        constexpr int widths[3][4]={{8,16,32,64},{16,32,32,64},{8,8,16,32}};
        constexpr int heights[3][4]={{8,16,32,64},{8,8,16,32},{16,32,32,64}};
        if(shape>=3)continue;
        int x=a1&511,y=a0&255;if(x>=256)x-=512;if(y>=192)y-=256;
        const int mul=(a0&0x300)==0x300?2:1;
        if(x<W&&y<H&&x+widths[shape][size]*mul>0&&y+heights[shape][size]*mul>0)++s.objects;
    }
    if(ui)for(const auto& w:ui->windows)if(w.key.screen==engine&&w.width>0&&w.height>0) {
        std::ostringstream v;
        const char* kind=w.fn==0x02030204?"ControlsChart":native_ui::kind_name(w.kind);
        v<<"#"<<unsigned(w.key.slot)<<" "<<kind<<" fn="<<hex(w.fn)<<" rect="<<w.x<<","<<w.y<<","<<w.width<<","<<w.height
         <<" text="<<(!w.text.glyphs.empty()?"yes":"no");
        s.windows.insert(v.str());
    }
    // Uniform output wins even if invisible allocations/OAM/register enables remain during fades.
    s.blank=uniform(p,0);
    s.backdrop=!s.blank&&s.windows.empty()&&!s.objects&&uniform(p,16);
    return s;
}
struct Summary {
    unsigned bg=0; bool three=false;
    int min_obj=std::numeric_limits<int>::max(),max_obj=0;
    std::set<std::string> windows;
    void add(const Screen& s) {bg|=s.bg;three|=s.three;min_obj=std::min(min_obj,s.objects);max_obj=std::max(max_obj,s.objects);windows.insert(s.windows.begin(),s.windows.end());}
    std::string str() const {
        std::ostringstream s;s<<"content; 3D="<<(three?"yes":"no")<<"; BG=";
        bool first=true;for(int i=0;i<4;++i)if(bg&(1<<i)){if(!first)s<<"+";s<<i;first=false;}if(first)s<<"none";
        s<<"; OBJ="<<min_obj<<".."<<max_obj<<"; windows=";
        if(windows.empty())s<<"none";
        for(const auto& w:windows)s<<"["<<w<<"]";
        return s.str();
    }
};
void csv(FILE* f,const std::string& v) {std::fputc('"',f);for(char c:v){if(c=='"')std::fputc(c,f);std::fputc(c,f);}std::fputc('"',f);}
struct Survey {
    FILE* file=nullptr;std::filesystem::path shots;
    uint64_t first=0,last=0;std::string key,shot;
    std::array<Summary,2> summary;
    std::vector<std::pair<uint64_t,int>> shown;
    // Shadow Presenter::track even in --layout side: same six-frame sampling, 128x96
    // linear probe and three-sample debounce. Track counts calls from frame one.
    std::array<bool,2> blank{},pending{};std::array<int,2> count{};
    Survey() {
        file=std::fopen(std::getenv("EOS_SCREEN_SURVEY"),"w");
        if(!file){std::perror("EOS_SCREEN_SURVEY");return;}
        std::fprintf(file,"first_frame,last_frame,scene_key,top,bottom,single_screen,shot\n");
        if(const char* p=std::getenv("EOS_SCREEN_SURVEY_SHOTS")) {
            std::error_code ec;std::filesystem::create_directories(p,ec);
            if(ec)std::fprintf(stderr,"screen survey shots: %s\n",ec.message().c_str());else shots=p;
        }
    }
    ~Survey(){flush();if(file)std::fclose(file);}
    void flush() {
        if(!file||!first)return;
        std::fprintf(file,"%llu,%llu,",(unsigned long long)first,(unsigned long long)last);csv(file,key);
        for(const auto& s:summary){std::fputc(',',file);csv(file,s.str());}
        std::string screens;
        for(size_t i=0;i<shown.size();++i) {
            if(i)screens+=";";
            screens+=(shown[i].second?"bottom@":"top@")+std::to_string(shown[i].first)+".."+
                std::to_string(i+1<shown.size()?shown[i+1].first-1:last);
        }
        std::fputc(',',file);csv(file,screens);std::fputc(',',file);csv(file,shot);std::fputc('\n',file);std::fflush(file);
        first=0;summary={};shown.clear();shot.clear();
    }
    void track(const Pixels& p,uint64_t frame) {
        if(frame%6)return;
        for(int screen=0;screen<2;++screen) {
            int lit=0;
            for(int y=0;y<H;y+=2)for(int x=0;x<W;x+=2) {
                int col[3]={};
                for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx) {
                    const auto c=p[screen][(y+dy)*W+x+dx];
                    for(int k=0;k<3;++k)col[k]+=(c>>(8*k))&255;
                }
                if(*std::max_element(col,col+3)>16*4)++lit;
            }
            const bool b=lit<8;
            if(b==blank[screen])count[screen]=0;
            else if(b==pending[screen]&&count[screen]>0) {if(++count[screen]>=3){blank[screen]=b;count[screen]=0;}}
            else {pending[screen]=b;count[screen]=1;}
        }
    }
    void picture(const Pixels& p,uint64_t frame) {
        if(shots.empty())return;
        char name[64];std::snprintf(name,sizeof name,"frame_%06llu.png",(unsigned long long)frame);
        const auto path=shots/name;
        std::vector<uint8_t> rgb(W*2*H*3);
        for(int y=0;y<H;++y)for(int s=0;s<2;++s)for(int x=0;x<W;++x) {
            const auto c=p[s][y*W+x];const size_t i=(y*W*2+s*W+x)*3;
            for(int k=0;k<3;++k)rgb[i+k]=uint8_t(c>>(8*k));
        }
        auto* surface=SDL_CreateSurfaceFrom(W*2,H,SDL_PIXELFORMAT_RGB24,rgb.data(),W*2*3);
        if(surface){if(SDL_SavePNG(surface,path.string().c_str()))shot=path.string();else std::fprintf(stderr,"screen survey PNG: %s\n",SDL_GetError());SDL_DestroySurface(surface);}
    }
};
Survey& survey(){static Survey s;return s;}
}
bool enabled(){static const bool on=[] {const char* p=std::getenv("EOS_SCREEN_SURVEY");return p&&*p;}();return on;}
void frame(ntr::Runtime& rt,const ntr::Frame& f,uint64_t number,const native_ui::Snapshot* ui,const video::LayoutSettings& layout) {
    auto& s=survey();if(!s.file)return;
    Pixels p;if(!pixels(f,p)){s.flush();return;}
    s.track(p,number);
    const int a_top=rt.engine_a_on_top()?0:1;
    const std::array<Screen,2> screens={screen(rt,p[0],a_top,ui),screen(rt,p[1],1-a_top,ui)};
    const auto key=scene(rt);
    if(key!=s.key||!screens[0].content()||!screens[1].content())s.flush();
    if(!screens[0].content()||!screens[1].content())return;
    if(!s.first){s.first=number;s.key=key;s.picture(p,number);}
    s.last=number;
    for(int i=0;i<2;++i)s.summary[i].add(screens[i]);
    int shown=layout.swap?1:0;
    if(layout.auto_main&&s.blank[shown]&&!s.blank[1-shown])shown=1-shown;
    if(s.shown.empty()||s.shown.back().second!=shown)s.shown.emplace_back(number,shown);
}
void finish(){if(enabled())survey().flush();}
std::string script(ntr::Runtime& rt) { return rt.overlay_loaded(11) ? script_impl(rt) : "none"; }
}
