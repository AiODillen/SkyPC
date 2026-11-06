#include "native_sprites_bridge.hpp"
#include "native_sprites.hpp"
#include "native_sprites_renderer.hpp"
#include "native_sprites_pass.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>

namespace eos::sprites {
namespace {
Journal journal;
bool observing=false,visible=false;
ntr::Runtime* runtime=nullptr;
struct Scope {uint32_t source=0;uint64_t group=0;int fragment=-1;};
struct Simple {uint64_t context=0;int x=0,y=0;bool parked=false,pending=false;};
Simple simple;
std::map<uint64_t,std::vector<Scope>> scopes;
uint64_t captures=0,mismatches=0,submission_order=0;
Atlas atlas;Pass pass;
std::array<bool,2> shadow_reported{};
std::array<Camera,2> cameras{};
struct PaletteState {uint32_t buffer=0,raw=0,rgba=0,refresh=0,vram=0;uint16_t fade=0;uint8_t controller_flags=0;uint64_t min_palette_version=UINT64_MAX;std::array<uint8_t,512> colours{};};
std::map<uint32_t,PaletteState> palette_states;
bool bytes(NtrCpu* c,uint32_t p,uint8_t* out,size_t n) {
    if(n>131072 || !((p>=0x02000000 && p<=0x02400000-n) || (p>=0x027e0000 && p<=0x027e4000-n)))return false;
    for(size_t i=0;i<n;++i)out[i]=ntr_rd8(c,p+uint32_t(i));
    return true;
}
bool unique_palette_writer(const Read& read,uint32_t root,uint32_t buffer) {
    std::vector<uint32_t> pending={root};std::set<uint32_t> visited;
    while(!pending.empty()) {
        const auto p=pending.back();pending.pop_back();if(!p || visited.count(p))continue;
        if(visited.size()>=64)return false;
        visited.insert(p);
        std::array<uint8_t,40> b{};if(!read(p,b.data(),b.size()))return false;
        const auto word=[&](unsigned n){return uint32_t(b[n])|uint32_t(b[n+1])<<8|uint32_t(b[n+2])<<16|uint32_t(b[n+3])<<24;};
        if(p!=root && word(0)==buffer && word(4)>0)return false;
        pending.push_back(word(0x20));pending.push_back(word(0x24));
    }
    return true;
}
template<size_t N> bool words(NtrCpu* c,uint32_t p,std::array<uint16_t,N>& out) {
    std::array<uint8_t,N*2> b{};if(!bytes(c,p,b.data(),b.size()))return false;
    for(size_t i=0;i<N;++i)out[i]=b[i*2]|uint16_t(b[i*2+1])<<8;
    return true;
}
Scope* top(NtrCpu* c) {auto i=scopes.find(ntr::execution_context(c));return i==scopes.end() || i->second.empty()?nullptr:&i->second.back();}
struct Info {uint32_t max=0,count=0,logical=0,grouped=0,hardware=0;};
std::optional<Info> info(NtrCpu* c,uint32_t p) {
    std::array<uint8_t,32> b{};if(!bytes(c,p,b.data(),b.size()))return {};
    const auto word=[&](int off){return uint32_t(b[off])|uint32_t(b[off+1])<<8|uint32_t(b[off+2])<<16|uint32_t(b[off+3])<<24;};
    Info i{word(0),word(8),word(16),word(28),word(24)};
    if(!i.max || i.max>128 || i.count>i.max || i.logical<0x02000000 || i.logical>0x02400000-i.max*8 ||
       i.grouped<0x02000000 || i.grouped>0x02400000-i.max*8 || i.hardware<0x07000000 || i.hardware>0x07000800-i.max*8 || i.hardware%8)return {};
    return i;
}
struct Image {const ntr::SpriteInstance* instance=nullptr;const Fragment* fragment=nullptr;std::vector<uint8_t> pixels;uint64_t group=0;};
void png(const std::string& file,const std::vector<uint8_t>& rgba,int w,int h) {
    auto* s=SDL_CreateSurfaceFrom(w,h,SDL_PIXELFORMAT_RGBA32,const_cast<uint8_t*>(rgba.data()),w*4);
    if(s){if(!SDL_SavePNG(s,file.c_str()))std::fprintf(stderr,"sprites PNG: %s\n",SDL_GetError());SDL_DestroySurface(s);}
}
// Counts compositor requests (including split-frame segments) separately for each engine.
struct Use {unsigned requests=0, independent=0, atlas=0;size_t fragments=0;uint64_t last_report=0;};
std::array<Use,2> use{};
ntr::SpriteLayerReplacement provide_request(const ntr::SpriteLayerRequest& q);
ntr::SpriteLayerReplacement provide(const ntr::SpriteLayerRequest& q) {
    auto result=provide_request(q);
    if(std::getenv("EOS_SPRITE_TRACE") && q.engine>=0 && q.engine<=1) {
        auto& u=use[q.engine];
        u.independent+=bool(result.draw);u.atlas+=bool(result.texture);
        if(q.serial/600>u.last_report) {
            std::fprintf(stderr,"sprites USE serial=%llu engine=%d requests=%u independent=%u atlas=%u fragments=%zu\n",
                (unsigned long long)q.serial,q.engine,u.requests,u.independent,u.atlas,u.fragments);
            u={0,0,0,0,q.serial/600};
        }
    }
    return result;
}
ntr::SpriteLayerReplacement provide_request(const ntr::SpriteLayerRequest& q) {
    if(std::getenv("EOS_SPRITE_TRACE") && q.serial%240==0)std::fprintf(stderr,"sprites REQUEST serial=%llu engine=%d rows=%d..%d sprites=%zu observed=%d\n",(unsigned long long)q.serial,q.engine,q.y0,q.y1,q.sprites.size(),observing);
    // (a compositor segment, when another register changed mid-frame, e.g. every dungeon frame: the same OAM and assets, drawn under
    // the segment's scissor)
    if(!observing || !runtime || q.engine<0 || q.engine>1 || q.y0<0 || q.y1>192 || q.y0>=q.y1 || !q.assets || !q.assets->generation ||
       (!runtime->overlay_loaded(29) && !runtime->overlay_loaded(11)))return {};
    if(std::getenv("EOS_SPRITE_TRACE"))++use[q.engine].requests;
    std::array<Attributes,256> actual{};
    for(unsigned i=0;i<256;++i)for(unsigned j=0;j<3;++j)actual[i][j]=runtime->peek16(0x07000000+i*8+j*2);
    std::set<uint32_t> neutral;
    for(const auto& [p,state]:palette_states) {
        if(state.vram!=0x05000200+uint32_t(q.engine)*0x400 || q.assets->palette_generation<state.min_palette_version)continue;
        if(runtime->peek32(p+4)!=256 || runtime->peek32(state.buffer)!=0 || runtime->peek32(state.buffer+4)!=256 ||
           runtime->peek32(state.buffer+12)!=state.vram || runtime->peek32(state.buffer+16)!=state.raw || runtime->peek32(p)!=state.buffer || runtime->peek32(p+0x18)!=state.rgba || runtime->peek32(p+0x1c)!=state.raw ||
           runtime->peek32(p+0x14)!=state.refresh || runtime->peek16(p+0xa)!=state.fade || runtime->peek8(p+0x64)!=state.controller_flags)continue;
        const auto read=[&](uint32_t a,uint8_t* out,size_t n){
            if(n>4096 || !((a>=0x02000000 && a<=0x02400000-n) || (a>=0x027e0000 && a<=0x027e4000-n)))return false;
            for(size_t i=0;i<n;++i)out[i]=runtime->peek8(a+uint32_t(i));
            return true;
        };
        if(!unique_palette_writer(read,p,state.buffer))continue;
        neutral.insert(p);
    }
    if(!neutral.empty() && std::getenv("EOS_SPRITE_TRACE") && q.serial%120==0)std::fprintf(stderr,"sprites PALETTE serial=%llu engine=%d neutral=%zu\n",(unsigned long long)q.serial,q.engine,neutral.size());
    auto native=std::make_shared<NativeScene>(build_scene(journal,q,actual,neutral));
    const bool independent=visible && pass.prepare(*native);
    std::set<uint64_t> native_groups;
    if(independent)for(const auto& s:native->sprites)native_groups.insert(s.group);
    if(std::getenv("EOS_SPRITE_TRACE") && q.serial%120==0 && !native->sprites.empty())std::fprintf(stderr,"sprites INDEPENDENT serial=%llu engine=%d fragments=%zu suppress=%zu palettes=%zu visible=%d\n",(unsigned long long)q.serial,q.engine,native->sprites.size(),native->suppress.size(),size_t(std::count_if(native->sprites.begin(),native->sprites.end(),[](const NativeSprite& s){return s.owned_palette;})),independent);
    const auto owned=journal.owned(actual);
    std::map<unsigned,Reference> refs;for(const auto& [slot,r]:owned)refs[slot]=r;
    std::set<uint64_t> rejected;
    std::vector<Image> images;
    const auto read=[&](uint32_t p,uint8_t* dst,size_t n){
        const uint32_t tilebase=q.engine?0x06600000:0x06400000,palbase=0x05000200+q.engine*0x400;
        if(p>=tilebase && uint64_t(p-tilebase)+n<=q.assets->tiles.size()) {std::copy_n(q.assets->tiles.data()+p-tilebase,n,dst);return true;}
        if(p>=palbase && uint64_t(p-palbase)+n<=q.assets->palette.size()) {std::copy_n(q.assets->palette.data()+p-palbase,n,dst);return true;}
        return false;
    };
    std::map<uint64_t,unsigned> found;
    for(const auto& s:q.sprites) {
        const auto r=refs.find(q.engine*128+s.slot);if(r==refs.end())continue;
        const auto* g=journal.group(r->second.group);if(!g || r->second.fragment>=g->fragments.size())continue;
        const auto& f=g->fragments[r->second.fragment];
        if(f.attributes!=s.attributes || (f.x&511)!=(s.attributes[1]&511) || (f.y&255)!=(s.attributes[0]&255)) {rejected.insert(g->id);continue;}
        // This pilot owns a whole visible group. A culled/missing fragment rejects all its siblings.
        Image image{&s,&f,{},g->id};std::string why;
        if(!pixels(read,q.dispcnt,q.engine,s.attributes,s.width,s.height,image.pixels,why)) {rejected.insert(g->id);continue;}
        if(std::getenv("EOS_SPRITE_WAN_TRACE")) {
            std::vector<uint8_t> direct;std::string reason;
            if(wan_pixels(*g,r->second.fragment,q.dispcnt,q.assets->palette,s.width,s.height,direct,reason)) {
                if(direct!=image.pixels)std::fprintf(stderr,"sprites WAN PENDING group=%llu fragment=%u\n",(unsigned long long)g->id,r->second.fragment);
                else if(q.serial%120==0)std::fprintf(stderr,"sprites WAN MATCH group=%llu fragment=%u bytes=%zu\n",(unsigned long long)g->id,r->second.fragment,direct.size());
            } else if(q.serial%120==0)std::fprintf(stderr,"sprites WAN FALLBACK group=%llu type=%u actor=%08x: %s (capture=%s)\n",(unsigned long long)g->id,g->wan_type,g->actor,reason.c_str(),g->wan_reason.c_str());
        }
        ++found[g->id];images.push_back(std::move(image));
    }
    for(const auto& [id,n]:found)if(n!=journal.group(id)->fragments.size())rejected.insert(id);
    images.erase(std::remove_if(images.begin(),images.end(),[&](const Image& i){return rejected.count(i.group);}),images.end());
    if(std::getenv("EOS_SPRITE_TRACE") && q.serial%120==0)std::fprintf(stderr,"sprites CAPTURE serial=%llu engine=%d groups=%zu owned=%zu selected=%zu fragments=%llu mismatches=%llu\n",(unsigned long long)q.serial,q.engine,journal.groups().size(),owned.size(),images.size(),(unsigned long long)captures,(unsigned long long)mismatches);
    if(images.empty() && !independent)return {};
    const char* directory=std::getenv("EOS_SPRITE_SHADOW_DIR");
    const bool audit=directory && (!shadow_reported[q.engine] || (q.serial/2)%60==0);
    bool exact=true;
    if(audit) {
        const auto original=atlas.read(q.texture,1024,512);
        if(original.empty())return {};
        unsigned different=0,raw_different=0,pixel_count=0;
        for(const auto& image:images) {
            const auto& s=*image.instance;std::vector<uint8_t> cropped(s.width*s.height*4),diff(cropped.size());
            for(int y=0;y<s.height;++y)for(int x=0;x<s.width;++x){
                const unsigned src=(((s.index>>4)*64+y)*1024+(s.index&15)*64+x)*4,dst=(y*s.width+x)*4;
                bool bad=false,raw_bad=false;for(int c=0;c<4;++c){cropped[dst+c]=original[src+c];const int shift=c<3?2:0;
                    raw_bad|=cropped[dst+c]!=image.pixels[dst+c];bad|=(cropped[dst+c]>>shift)!=(image.pixels[dst+c]>>shift);diff[dst+c]=uint8_t(std::abs(int(cropped[dst+c])-int(image.pixels[dst+c])));}
                diff[dst+3]=255;
                ++pixel_count;different+=bad;raw_different+=raw_bad;
            }
            if(!shadow_reported[q.engine] || different) {
                std::filesystem::create_directories(directory);const std::string base=std::string(directory)+"/e"+std::to_string(q.engine)+"-s"+std::to_string(s.slot);
                png(base+"-native.png",image.pixels,s.width,s.height);png(base+"-original.png",cropped,s.width,s.height);png(base+"-diff.png",diff,s.width,s.height);
            }
        }
        exact=different==0;shadow_reported[q.engine]=true;
        std::fprintf(stderr,"sprites AUDIT serial=%llu engine=%d groups=%zu fragments=%zu pixels=%u different=%u raw=%u\n",(unsigned long long)q.serial,q.engine,found.size(),images.size(),pixel_count,different,raw_different);
    }
    if(std::getenv("EOS_SPRITE_TRACE")) {
        static bool edges[2][2]{};
        for(const auto& i:images)for(int side=0;side<2;++side)if(!edges[q.engine][side] && (side?i.fragment->x>=256:i.fragment->x < -64)) {
            edges[q.engine][side]=true;
            std::fprintf(stderr,"sprites EDGE engine=%d side=%s x=%d packed=%u group=%llu\n",q.engine,side?"right":"left",i.fragment->x,i.fragment->attributes[1]&511,(unsigned long long)i.group);
        }
    }
    if(!visible || !exact)return {};
    images.erase(std::remove_if(images.begin(),images.end(),[&](const Image& i){return native_groups.count(i.group);}),images.end());
    std::vector<AtlasImage> patches;
    ntr::SpriteLayerReplacement result;result.serial=q.serial;result.engine=q.engine;
    for(auto& image:images) {
        const auto& s=*image.instance;
        patches.push_back({s.index,s.width,s.height,std::move(image.pixels)});
        result.positions.push_back({s.index,image.fragment->x,image.fragment->y});
    }
    if(!patches.empty())result.texture=atlas.draw(q.texture,patches);
    if(independent){result.suppress=native->suppress;result.draw=[native](){pass.draw(*native);};if(std::getenv("EOS_SPRITE_TRACE"))use[q.engine].fragments+=native->sprites.size();}
    if(!result.texture && !result.draw)return {};
    if(std::getenv("EOS_SPRITE_TRACE") && q.serial%120==0)std::fprintf(stderr,"sprites SUBSTITUTE serial=%llu engine=%d atlas=%zu independent=%zu\n",(unsigned long long)q.serial,q.engine,images.size(),independent?native->sprites.size():size_t(0));
    return result;
}
}
void reset(){journal.reset();scopes.clear();simple={};captures=mismatches=submission_order=0;shadow_reported={};use={};cameras={};palette_states.clear();observing=visible=false;runtime=nullptr;}
void configure(ntr::Runtime& rt,bool shadow,bool supported,bool draw) {
    const bool on=(shadow || supported || std::getenv("EOS_SPRITE_SHADOW_DIR")) && rt.video().renderer==ntr::Renderer::OpenGL;
    if(runtime!=&rt || observing!=on){reset();runtime=&rt;observing=on;}
    visible=on && supported && draw;
    rt.set_sprite_layer_provider(on?ntr::SpriteLayerProvider(provide):ntr::SpriteLayerProvider{});
    if(on)journal.collect();
    static uint64_t ticks=0;
    if(on && ++ticks%240==0 && std::getenv("EOS_SPRITE_TRACE")) {unsigned complete=0;for(const auto& [_,g]:journal.groups())complete+=g.complete;std::fprintf(stderr,"sprites JOURNAL groups=%zu complete=%u fragments=%llu mismatches=%llu\n",journal.groups().size(),complete,(unsigned long long)captures,(unsigned long long)mismatches);}
}
void shutdown(){pass.shutdown();atlas.shutdown();observing=visible=false;runtime=nullptr;reset();}
void ground_camera(NtrCpu* c,uint32_t mr,int x,int y) {
    if(!observing || ntr_rd16(c,mr)!=1)return;
    const auto screens=ntr_rd32(c,0x023257fc);
    if(screens<0x02000000 || screens>0x02400000-4*0x1c)return;
    const int layers=std::clamp(int(int16_t(ntr_rd16(c,mr+4))),0,2);
    for(int slot=0;slot<4;++slot) {
        const auto state=screens+slot*0x1c,reg=ntr_rd32(c,state+0xc);
        const unsigned engine=(reg>>12)&1;
        if(reg<0x04000010+engine*0x1000 || reg>0x0400001c+engine*0x1000 || reg%4)continue;
        for(int l=0;l<layers;++l)if(ntr_rd32(c,state+0x18)==ntr_rd32(c,mr+0x2c+l*4))cameras[engine]={mr,x,y,true};
    }
}
void animation_begin(NtrCpu* c) {
    if(!observing)return;
    const auto context=ntr::execution_context(c);
    if(!context || (!scopes.count(context) && scopes.size()>=128)){reset();return;}
    auto& stack=scopes[context];if(stack.size()>=16){reset();return;}
    std::array<uint8_t,124> control{};uint64_t id=0;
    if(bytes(c,c->r[0],control.data(),control.size())) {
        const uint16_t frame=control[0x3a]|uint16_t(control[0x3b])<<8;
        const uint32_t table=uint32_t(control[0x54])|uint32_t(control[0x55])<<8|uint32_t(control[0x56])<<16|uint32_t(control[0x57])<<24;
        if(frame<4096 && table>=0x02000000 && table<=0x02400000-4u*(frame+1))id=journal.begin(c->r[0],control,ntr_rd32(c,table+frame*4));
    }
    stack.push_back({c->r[0],id,-1});
}
void animation_end(NtrCpu* c,const uint32_t* e) {
    if(!observing)return;
    if(auto* s=top(c);s && s->source==e[0] && s->fragment<0){journal.end(s->group);
        if(auto* g=journal.group(s->group);g && g->selected_complete) {
            size_t used=0;for(const auto& [_,other]:journal.groups())used+=other.owned_bytes;
            if(used<16*1024*1024)capture_wan(*g,[&](uint32_t p,uint8_t* dst,size_t n){return bytes(c,p,dst,n);},16*1024*1024-used);
        }
        if(const auto* g=journal.group(s->group);g && !g->fragments.empty() && std::getenv("EOS_SPRITE_DESCRIPTOR_TRACE")) {
            std::fprintf(stderr,"sprites GROUP id=%llu actor=%08x frame=%u animation=%u direction=%u fragments=%zu complete=%d anchor=%d,%d camera=%08x:%d,%d valid=%d\n",
                (unsigned long long)g->id,g->actor,unsigned(g->animation[0x3a]|g->animation[0x3b]<<8),unsigned(g->animation[0x76]|g->animation[0x77]<<8),unsigned(g->animation[0x78]|g->animation[0x79]<<8),g->fragments.size(),g->complete,
                g->anchor_x,g->anchor_y,g->camera.owner,g->camera.x,g->camera.y,g->camera.valid);
        }
        scopes[ntr::execution_context(c)].pop_back();}
}
void fragment_begin(NtrCpu* c) {
    if(!observing)return;
    auto* parent=top(c);uint64_t id=parent && parent->fragment<0?parent->group:0;int index=-1;
    if(auto* g=journal.group(id);g && g->fragments.size()<128) {
        Fragment f;f.source=c->r[1];f.control=c->r[0];f.adjusted=c->r[3]!=0;
        if(words(c,f.source,f.wan) && words(c,c->r[2],f.parameters) && (!f.adjusted || words(c,c->r[3],f.adjustment))) {
            index=int(g->fragments.size());
            f.order=++submission_order;
            if(index==0) {
                if(const auto oi=info(c,f.control+0x20))g->info=f.control+0x20;
                const uint32_t pc=ntr_rd32(c,f.control+8);
                if(pc>=0x02000000 && pc<=0x02400000-0x3c)g->palette_data=pc+0x14;
                // The display callback may have selected its first frame inside its body.
                std::array<uint8_t,124> selected{};
                if(bytes(c,g->actor,selected.data(),selected.size()))g->animation=selected;
                const uint16_t frame=g->animation[0x3a]|uint16_t(g->animation[0x3b])<<8;
                const uint32_t table=uint32_t(g->animation[0x54])|uint32_t(g->animation[0x55])<<8|uint32_t(g->animation[0x56])<<16|uint32_t(g->animation[0x57])<<24;
                if(frame<4096 && table>=0x02000000 && table<=0x02400000-4u*(frame+1))g->first_fragment=ntr_rd32(c,table+frame*4);
                g->anchor_x=int16_t(f.parameters[0]);g->anchor_y=int16_t(f.parameters[1]);
                if(runtime && runtime->overlay_loaded(29)) {
                    const auto d=ntr_rd32(c,0x02354138);
                    if(d>=0x02000000 && d<=0x02400000-0x1a228)g->camera={d,int16_t(ntr_rd16(c,d+0x1a224)),int16_t(ntr_rd16(c,d+0x1a226)),true};
                } else if(const auto oi=info(c,f.control+0x20))g->camera=cameras[(oi->hardware-0x07000000)/0x400];
            }
            g->fragments.push_back(f);
        }
    }
    auto& stack=scopes[ntr::execution_context(c)];if(stack.size()<16)stack.push_back({c->r[0],id,index});else reset();
}
void palette_published(NtrCpu* c,const uint32_t* entry) {
    if(!observing || !runtime)return;
    const uint32_t p=entry[0]+0x14;const auto i=palette_states.find(p);if(i==palette_states.end())return;
    auto& s=i->second;
    if(s.min_palette_version!=UINT64_MAX)return;
    if(ntr_rd32(c,p)!=s.buffer || ntr_rd32(c,p+0x14)!=s.refresh || ntr_rd16(c,p+0xa)!=s.fade)return;
    // A later GL palette commit must follow the game's completed upload. Physical bank reuse by another
    // actor does not change this logical controller's effect policy or its independently owned colours.
    s.min_palette_version=runtime->sprite_palette_version(s.vram==0x05000200?0:1)+1;
}
void palette_completed(NtrCpu* c,const uint32_t* entry) {
    if(!observing)return;
    const auto p=entry[0];std::array<uint8_t,40> data{};
    if(!bytes(c,p,data.data(),data.size()) || ntr_rd32(c,p+4)!=256)return;
    PaletteState s;s.buffer=ntr_rd32(c,p);s.raw=ntr_rd32(c,p+0x1c);s.rgba=ntr_rd32(c,p+0x18);s.refresh=ntr_rd32(c,p+0x14);s.fade=ntr_rd16(c,p+0xa);
    uint8_t flags=0;if(!bytes(c,p+0x64,&flags,1))return;
    s.controller_flags=flags;
    if(s.refresh!=0x0200a73c && !(s.refresh==0x0200a78c && s.fade>=256)){palette_states.erase(p);return;}
    std::array<uint8_t,20> buffer{};
    if(!bytes(c,s.buffer,buffer.data(),buffer.size()) || ntr_rd32(c,s.buffer)!=0 || ntr_rd32(c,s.buffer+4)!=256 || ntr_rd32(c,s.buffer+16)!=s.raw)return;
    s.vram=ntr_rd32(c,s.buffer+12);if(s.vram!=0x05000200 && s.vram!=0x05000600)return;
    if(!bytes(c,s.raw,s.colours.data(),s.colours.size()))return;
    if(!unique_palette_writer([&](uint32_t a,uint8_t* out,size_t n){return bytes(c,a,out,n);},p,s.buffer))return;
    if(const auto old=palette_states.find(p);old!=palette_states.end()) {
        const auto& previous=old->second;
        if(previous.buffer==s.buffer && previous.raw==s.raw && previous.rgba==s.rgba && previous.refresh==s.refresh && previous.fade==s.fade && previous.controller_flags==s.controller_flags)
            s.min_palette_version=previous.min_palette_version;
    }
    if(palette_states.size()<8 || palette_states.count(p))palette_states[p]=s;
}
void wan_resolved(NtrCpu* c,const uint32_t* entry) {
    if(!observing)return;
    const auto* s=top(c);if(!s || s->fragment>=0 || s->source!=entry[0])return;
    auto* g=journal.group(s->group);if(!g)return;
    std::array<uint8_t,10> header{};std::array<uint8_t,16> image{};
    if(!bytes(c,c->r[0],header.data(),header.size()))return;
    const uint32_t p=uint32_t(header[4])|uint32_t(header[5])<<8|uint32_t(header[6])<<16|uint32_t(header[7])<<24;
    if(!bytes(c,p,image.data(),image.size()))return;
    g->wan_type=header[8]|uint16_t(header[9])<<8;g->image_header=p;g->image_count=image[14]|uint16_t(image[15])<<8;
}
void tile_resolved(NtrCpu* c,const uint32_t*) {
    if(!observing)return;
    if(auto* s=top(c);s && s->fragment>=0)if(auto* g=journal.group(s->group)) {
        auto& f=g->fragments[s->fragment];f.tile=uint16_t(c->r[0]);f.tile_observed=true;assemble(f);
    }
}
void fragment_end(NtrCpu* c,const uint32_t* e) {
    if(!observing)return;
    if(auto* s=top(c);s && s->source==e[0]){
        if(s->fragment>=0)if(auto* g=journal.group(s->group)) {auto& f=g->fragments[s->fragment];f.completed=true;f.result=int32_t(c->r[0]);}
        ++captures;scopes[ntr::execution_context(c)].pop_back();
    }
}
void object(NtrCpu* c) {
    if(!observing)return;
    const auto i=info(c,c->r[0]);const unsigned index=c->r[4];
    if(!i || index>=i->max || i->count!=index+1 || c->r[14]!=i->logical+index*8)return;
    Attributes attrs{};if(!words(c,c->r[14],attrs))return;
    std::optional<Reference> ref;uint64_t order=++submission_order;
    if(auto* s=top(c);s && s->fragment>=0 && s->source+0x20==c->r[0])if(auto* g=journal.group(s->group)) {
        auto& f=g->fragments[s->fragment];order=f.order;f.emitted=true;f.verified=f.tile_observed && f.attributes==attrs;
        if(f.verified)ref=Reference{g->id,unsigned(s->fragment),attrs};
        else if(mismatches++<8)std::fprintf(stderr,"sprites descriptor MISMATCH actor=%08x fragment=%08x native=%04x,%04x,%04x guest=%04x,%04x,%04x\n",g->actor,f.source,f.attributes[0],f.attributes[1],f.attributes[2],attrs[0],attrs[1],attrs[2]);
    }
    if(simple.pending && simple.context==ntr::execution_context(c) && !ref) {
        simple.pending=false;
        // (the packed copy must be the true position's: else this is not the object the hook announced)
        if((simple.x&511)==(attrs[1]&511) && ((simple.parked ? 192 : simple.y)&255)==(attrs[0]&255) && simple.y>=-64 && simple.y<192)
            if(const auto id=journal.begin(0,{},0))if(auto* g=journal.group(id)) {
                Fragment f;f.wan[3]=0x800;f.tile_observed=f.emitted=f.verified=f.completed=true;f.order=order;
                f.x=simple.x;f.y=simple.y;f.depth=int(c->r[3]/2);f.attributes=attrs;
                g->simple=true;g->info=c->r[0];g->fragments.push_back(f);
                journal.end(id);g->selected_complete=true;  // (no WAN frame table: end() cannot tell it complete)
                ref=Reference{id,0,attrs};
            }
    }
    journal.object(c->r[0],index,ref,attrs,int(c->r[3]/2),order);
}
void simple_object(NtrCpu* c,int x,int y,bool parked){if(observing)simple={ntr::execution_context(c),x,y,parked,true};}
void grouping(NtrCpu* c){if(observing)journal.grouping(c->r[0]);}
void grouped(NtrCpu* c) {
    if(!observing)return;
    const auto i=info(c,c->r[0]);if(!i)return;
    const uint32_t src=c->r[2],dst=c->r[14];
    if(src<i->logical || src>=i->logical+i->max*8 || (src-i->logical)%8 || dst<i->grouped || dst>=i->grouped+i->max*8 || (dst-i->grouped)%8)return;
    Attributes a{},b{};if(words(c,src,a) && words(c,dst,b) && a==b)journal.grouped(c->r[0],(src-i->logical)/8,(dst-i->grouped)/8,a);
}
void transfer(NtrCpu* c,const uint32_t* e) {
    if(!observing || e[14]!=0x0200b670)return;
    const auto i=info(c,e[6]);if(!i || e[0]!=i->hardware || e[1]!=i->grouped || e[2]!=i->max*8)return;
    std::vector<Attributes> attrs(i->max);
    for(unsigned j=0;j<i->max;++j)for(unsigned k=0;k<3;++k)attrs[j][k]=ntr_rd16(c,i->hardware+j*8+k*2);
    journal.commit(e[6],(i->hardware-0x07000000)/8,attrs);
}
}
