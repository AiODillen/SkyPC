#include "native_ui_bridge.hpp"
#include "ntr/runtime.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace eos::native_ui {
namespace {
constexpr uint32_t queue=0x022A881C,contexts=0x022A845C,gpu_global=0x020B0540;
constexpr uint32_t cursor_kind=1,switch_kind=2,animation_kind=3,wan_kind=4;
DrawTracker tracker;DrawScopes scopes;OamTracker oam_tracker;ntr::Runtime* capture_runtime=nullptr;bool active=false;uint64_t frame_number=0;
struct Trace {
    FILE* file=nullptr;
    Trace(){if(const char* p=std::getenv("EOS_UI_DRAW_TRACE")){file=std::fopen(p,"w");if(!file)std::perror("EOS_UI_DRAW_TRACE");}}
    ~Trace(){if(file)std::fclose(file);}
};
Trace& trace(){static Trace t;return t;}
bool observing(){return active || trace().file;}
bool bytes(NtrCpu* c,uint32_t a,uint8_t* p,size_t n) {
    if(n>8192 || !((a>=0x02000000 && a<=0x02400000-n) || (a>=0x027E0000 && a<=0x027E4000-n)))return false;
    for(size_t i=0;i<n;++i)p[i]=ntr_rd8(c,a+uint32_t(i));
    return true;
}
std::optional<Key> live(NtrCpu* c,const std::optional<Key>& owner) {
    if(!owner)return {};
    const auto key=current_key(c,owner->slot);return key==owner ? key : std::nullopt;
}
uint32_t animation(const Key& k){return k.screen==0 ? 0x022AB5C0 : 0x022AB63C;}
struct GpuInfo {uint32_t count=0,max=0,base=0;bool valid=false;};
GpuInfo gpu(NtrCpu* c) {
    GpuInfo g;g.count=ntr_rd16(c,gpu_global);g.max=ntr_rd16(c,gpu_global+2);g.base=ntr_rd32(c,gpu_global+0x40);
    g.valid=g.max>0 && g.max<=128 && g.count<=g.max && g.base>=0x02000000 && g.base<=0x02400000-g.max*52;return g;
}
void hex(FILE* f,const uint8_t* p,size_t n){for(size_t i=0;i<n;++i)std::fprintf(f,"%02x",p[i]);}
}
void draw_reset(){tracker.reset();scopes.reset();oam_tracker.reset();capture_runtime=nullptr;active=false;}
void draw_capture_begin(ntr::Runtime& rt,uint64_t frame){active=true;frame_number=frame;capture_runtime=&rt;}
void draw_capture_window(Window& w) {
    w.draw=tracker.evidence(w.key);
    if(capture_runtime)for(const auto& p:oam_tracker.evidence(w.key)) {
        OamAttributes actual{};
        for(unsigned i=0;i<6;++i)actual[i]=capture_runtime->peek8(0x07000000+p.index*8+i);
        if(actual==p.attributes)w.draw.hardware_oam.push_back(p);
        else w.draw.unsupported=true;
    }
    auto* f=trace().file;if(!f)return;
    const auto& d=w.draw;
    std::fprintf(f,"W %llu %u %u %llu %llu %llu %zu %u %u %u %u %u %d %zu\n",(unsigned long long)frame_number,w.key.slot,w.key.screen,
        (unsigned long long)w.key.session,(unsigned long long)w.key.scene,(unsigned long long)w.key.generation,
        d.passes.size(),d.cursor_calls,d.cursor_displays,d.cursor_queued,d.cursor_rendered,d.cursor_oam,d.unsupported,d.hardware_oam.size());
    for(const auto& p:d.passes){std::fprintf(f,"R %llu %u %u %u %llu ",(unsigned long long)frame_number,w.key.slot,p.pair,p.part,(unsigned long long)p.build);
        hex(f,p.descriptor.data(),p.descriptor.size());std::fputc('\n',f);}
    for(const auto& p:d.hardware_oam){std::fprintf(f,"O %llu %u %u %u ",(unsigned long long)frame_number,w.key.slot,p.index/128,p.index%128);hex(f,p.attributes.data(),6);std::fputc('\n',f);}
    if(d.cursor_calls){std::fprintf(f,"S %llu %u ",(unsigned long long)frame_number,w.key.slot);hex(f,d.cursor.data(),d.cursor.size());std::fputc('\n',f);}
    for(const auto& t:d.cursor_textures){std::fprintf(f,"T %llu %u ",(unsigned long long)frame_number,w.key.slot);hex(f,t.data(),t.size());std::fputc('\n',f);}
}
void draw_capture_end(){tracker.end_frame();capture_runtime=nullptr;}
void draw_queue_begin(NtrCpu* c){if(observing() && c->r[0])tracker.begin_build();}
void draw_queue_reset(NtrCpu*){if(observing())tracker.begin_build();}
void draw_pair_copied(NtrCpu* c) {
    if(!observing())return;
    const uint32_t address=c->r[6],count=c->r[1];
    if(address<window_list || address>=window_list+20*window_stride || (address-window_list)%window_stride || !count || count>20)return;
    const auto key=current_key(c,int((address-window_list)/window_stride));if(!key || key->screen!=0)return;
    std::array<uint8_t,128> source{},copied{};
    if(bytes(c,address+0x34,source.data(),128) && bytes(c,queue+(count-1)*128,copied.data(),128) && source==copied)
        tracker.bind(count-1,*key,copied);
}
void draw_submit(NtrCpu* c) {
    if(!observing() || (c->r[14]!=0x02029154 && c->r[14]!=0x0202915C))return;
    const uint32_t p=c->r[0];if(p<queue || p>=queue+20*128 || (p-queue)%64)return;
    const auto index=(p-queue)/128,part=((p-queue)%128)/64;
    const auto owner=live(c,tracker.pair_owner(index));std::array<uint8_t,64> data{};
    if(owner && bytes(c,p,data.data(),64))tracker.submit(index,part,*owner,data);
}
// `instead` hooks: skip the original's backdrop/border pass and cursor for windows the port draws itself.
bool suppress_draw_pass(NtrCpu* c) {
    if(c->r[14]!=0x02029154 && c->r[14]!=0x0202915C)return false;
    const uint32_t p=c->r[0];if(p<queue || p>=queue+20*128 || (p-queue)%64)return false;
    const auto owner=tracker.pair_owner((p-queue)/128);
    return owner && live(c,owner) && claimed_window(c,owner->slot);
}
bool suppress_cursor(NtrCpu* c) {
    const uint32_t p=c->r[0];
    if(p<contexts+4 || p>=contexts+20*48+4 || (p-contexts-4)%48)return false;
    const int index=int((p-contexts-4)/48);
    // (the context's screen, +0x2A, is its window's: screen-1 talk boxes have their key-wait arrow there)
    return ntr_rd8(c,p-4) && ntr_rd8(c,p+0x26)==ntr_rd8(c,window_list+index*window_stride+8) && claimed_window(c,index);
}
void draw_cursor_begin(NtrCpu* c) {
    if(!observing())return;
    const uint32_t p=c->r[0];std::optional<Key> key;
    if(p>=contexts+4 && p<contexts+20*48+4 && (p-contexts-4)%48==0) {
        const auto index=(p-contexts-4)/48;key=current_key(c,int(index));
        if(!ntr_rd8(c,p-4) || !key || ntr_rd8(c,p+0x26)!=key->screen)key.reset();
    }
    scopes.push(ntr::execution_context(c),{cursor_kind,p,key});
}
void draw_cursor_end(NtrCpu* c,const uint32_t* entry) {
    if(!observing())return;
    const auto id=ntr::execution_context(c);const auto scope=scopes.top(id,cursor_kind);
    if(scope && scope->source==entry[0]) {
        const auto owner=live(c,scope->owner);std::array<uint8_t,40> data{};
        if(owner && bytes(c,entry[0],data.data(),40))tracker.cursor(*owner,data);
    }
    scopes.pop(id,cursor_kind,entry[0]);
}
void draw_switch_begin(NtrCpu* c) {
    if(!observing())return;
    const auto id=ntr::execution_context(c);const auto parent=scopes.top(id,cursor_kind);
    std::optional<Key> key;
    if(parent && c->r[14]>=0x02029E00 && c->r[14]<0x0202A1B8) {
        key=live(c,parent->owner);if(key && animation(*key)!=c->r[0])key.reset();
    }
    scopes.push(id,{switch_kind,c->r[0],key});
}
void draw_switch_end(NtrCpu* c,const uint32_t* entry){if(observing())scopes.pop(ntr::execution_context(c),switch_kind,entry[0]);}
void draw_animation_begin(NtrCpu* c) {
    if(!observing())return;
    const auto id=ntr::execution_context(c);const auto parent=scopes.top(id,switch_kind);
    std::optional<Key> key;
    if(parent && c->r[14]==0x0201D004 && parent->source==c->r[0])key=live(c,parent->owner);
    scopes.push(id,{animation_kind,c->r[0],key});if(key)tracker.display(*key);
}
void draw_animation_end(NtrCpu* c,const uint32_t* entry){if(observing())scopes.pop(ntr::execution_context(c),animation_kind,entry[0]);}
void draw_gpu_allocate(NtrCpu* c) {if(observing()){const auto g=gpu(c);if(g.valid && g.count<g.max)tracker.clear_gpu(g.count);}}
void draw_texture_copied(NtrCpu* c) {
    if(!observing())return;
    const auto scope=scopes.top(ntr::execution_context(c),animation_kind);
    if(!scope || scope->source!=c->r[8])return;
    uint8_t caller[4]{};if(!bytes(c,c->r[13]+12,caller,4))return;
    const uint32_t lr=uint32_t(caller[0])|uint32_t(caller[1])<<8|uint32_t(caller[2])<<16|uint32_t(caller[3])<<24;
    if(lr!=0x0201C9AC)return;
    const auto owner=live(c,scope->owner);const auto g=gpu(c);const uint32_t p=c->r[4];
    if(!owner || !g.valid || p<g.base || p>=g.base+g.count*52 || (p-g.base)%52)return;
    std::array<uint8_t,40> data{};if(bytes(c,p,data.data(),40))tracker.queued((p-g.base)/52,p,*owner,data);
}
void draw_texture_rendered(NtrCpu* c) {
    if(!observing())return;
    const auto g=gpu(c);const uint32_t p=c->r[0];
    if(!g.valid || p<g.base || p>=g.base+g.count*52 || (p-g.base)%52)return;
    const auto index=(p-g.base)/52;const auto owner=live(c,tracker.gpu_owner(index));std::array<uint8_t,40> data{};
    if(owner && bytes(c,p,data.data(),40))tracker.rendered(index,p,*owner,data);
}
namespace {
struct OamInfo {uint32_t max=0,count=0,logical=0,grouped=0,hardware=0;};
std::optional<OamInfo> oam_info(NtrCpu* c,uint32_t p) {
    std::array<uint8_t,32> data{};if(!bytes(c,p,data.data(),data.size()))return {};
    auto word=[&](unsigned off){return uint32_t(data[off])|uint32_t(data[off+1])<<8|uint32_t(data[off+2])<<16|uint32_t(data[off+3])<<24;};
    OamInfo o{word(0),word(8),word(16),word(28),word(24)};
    if(!o.max || o.max>128 || o.count>o.max || o.logical<0x02000000 || o.logical>0x02400000-o.max*8 ||
       o.grouped<0x02000000 || o.grouped>0x02400000-o.max*8 || o.hardware<0x07000000 ||
       o.hardware>0x07000800-o.max*8 || o.hardware%8)return {};
    return o;
}
}
void draw_oam_begin(NtrCpu* c) {
    if(!observing())return;
    const auto id=ntr::execution_context(c);const auto parent=scopes.top(id,animation_kind);std::optional<Key> key;
    if(parent && c->r[14]==0x0201CE60 && parent->source==c->r[8])key=live(c,parent->owner);
    scopes.push(id,{wan_kind,c->r[0],key});
}
void draw_oam_completed(NtrCpu* c,const uint32_t* entry) {
    if(!observing())return;
    const auto id=ntr::execution_context(c);const auto scope=scopes.top(id,wan_kind);
    if(scope && scope->source==entry[0] && int32_t(c->r[0])==0)
        if(const auto owner=live(c,scope->owner))tracker.oam(*owner);
    scopes.pop(id,wan_kind,entry[0]);
}
void draw_oam_object(NtrCpu* c) {
    if(!observing())return;
    const auto info=oam_info(c,c->r[0]);const auto index=c->r[4];
    if(!info || index>=info->max || info->count!=index+1 || c->r[14]!=info->logical+index*8)return;
    OamAttributes attrs{};if(!bytes(c,c->r[14],attrs.data(),6))return;
    const auto scope=scopes.top(ntr::execution_context(c),wan_kind);std::optional<Key> owner;
    uint8_t lr[4]{};
    if(scope && scope->source+0x20==c->r[0] && bytes(c,c->r[13]+4,lr,4) &&
       (uint32_t(lr[0])|uint32_t(lr[1])<<8|uint32_t(lr[2])<<16|uint32_t(lr[3])<<24)==0x0201BA30)
        owner=live(c,scope->owner);
    oam_tracker.object(c->r[0],index,owner,attrs);
}
void draw_oam_group_begin(NtrCpu* c) {
    if(observing())if(const auto info=oam_info(c,c->r[0]);info && info->count)oam_tracker.begin_group(c->r[0]);
}
void draw_oam_grouped(NtrCpu* c) {
    if(!observing())return;
    const auto info=oam_info(c,c->r[0]);if(!info)return;
    const uint32_t src=c->r[2],dst=c->r[14];
    if(src<info->logical || src>=info->logical+info->max*8 || (src-info->logical)%8 ||
       dst<info->grouped || dst>=info->grouped+info->max*8 || (dst-info->grouped)%8)return;
    OamAttributes attrs{},copy{};
    if(bytes(c,src,attrs.data(),6) && bytes(c,dst,copy.data(),6) && attrs==copy)
        oam_tracker.group(c->r[0],(src-info->logical)/8,(dst-info->grouped)/8,attrs);
}
void draw_oam_transfer(NtrCpu* c,const uint32_t* entry) {
    if(!observing() || entry[14]!=0x0200B670)return;
    const auto info=oam_info(c,entry[6]);
    if(!info || entry[0]!=info->hardware || entry[1]!=info->grouped || entry[2]!=info->max*8)return;
    std::vector<OamAttributes> actual(info->max);
    for(unsigned i=0;i<info->max;++i)for(unsigned j=0;j<6;++j)actual[i][j]=ntr_rd8(c,info->hardware+i*8+j);
    oam_tracker.commit(entry[6],(info->hardware-0x07000000)/8,actual);
}
}
