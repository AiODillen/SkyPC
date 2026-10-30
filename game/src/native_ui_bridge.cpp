#include "native_ui_bridge.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"
#include <cstdio>
#include <cstdlib>
namespace eos::native_ui {
namespace {
Model model;GlyphAtlas atlas;bool enabled=false;
struct Trace {
    FILE* file=nullptr;
    std::array<Key,20> keys{};
    std::array<size_t,20> counts{};
    std::array<bool,20> unsupported{},from_clear{};
    Trace(){if(const char* p=std::getenv("EOS_UI_GLYPH_TRACE")) {file=std::fopen(p,"w");if(!file)std::perror("EOS_UI_GLYPH_TRACE");}}
    ~Trace(){if(file)std::fclose(file);}
};
Trace& trace(){static Trace t;return t;}
Read reader(NtrCpu* c) { return [c](uint32_t a,uint8_t* p,size_t n){
    if(n>0x400000 || a<0x02000000 || a>0x02400000-n)return false;
    for(size_t i=0;i<n;++i)p[i]=ntr_rd8(c,a+uint32_t(i));
    return true;
};}
bool header(NtrCpu* c,int slot,uint32_t& contents,uint32_t& update) {
    if(slot<0 || slot>=20)return false;
    const uint32_t w=window_list+slot*window_stride;
    const auto valid=ntr_rd8(c,w+0xB6);
    contents=ntr_rd32(c,w+12);update=ntr_rd32(c,w);
    return valid && valid<=3 && contents>=0x02000000 && contents<0x02400000;
}
}
void lifecycle_new(NtrCpu* c) {
    // NewWindow uses the first free slot. Conservatively revoke even if an allocation later fails.
    for (int i = 0; i < 20; ++i) if (!ntr_rd8(c,window_list+i*window_stride+0xB6)) { model.invalidate(i); return; }
    model.invalidate_all();
}
void lifecycle_slot(int slot) { model.invalidate(slot); }
void lifecycle_reset() { model.reset();atlas.reset();enabled=false; }
void glyph_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    const int slot=int32_t(entry[0]);uint32_t ptr,fn;
    if(!header(c,slot,ptr,fn))return;
    GlyphAtom atom;atom.requested_code=entry[3];atom.x=int32_t(entry[1]);atom.y=int32_t(entry[2]);atom.advance=int32_t(c->r[0]);
    auto read=reader(c);uint8_t colour[4]{};
    if(read(entry[13],colour,4)) {atom.colour=colour[0];atom.asset=atlas.lookup(read,entry[3]);}
    if(atom.asset && atom.advance!=atom.asset->advance())atom.asset.reset();
    model.record_glyph(slot,ptr,fn,std::move(atom));
}
void clear_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    uint32_t ptr,fn;const int slot=int32_t(entry[0]);
    if(header(c,slot,ptr,fn))model.clear_text(slot,ptr,fn);
}
void window_created(NtrCpu* c,const uint32_t*) {
    if(!enabled && !trace().file)return;
    uint32_t ptr,fn;const int slot=int32_t(c->r[0]);
    // NewWindow zeroes its allocated tile buffer before returning the actual ID.
    if(header(c,slot,ptr,fn))model.clear_text(slot,ptr,fn);
}
std::shared_ptr<const Snapshot> capture(ntr::Runtime& rt, uint64_t frame) {
    enabled=true;
    uint64_t overlays = 0;
    for (int i = 0; i < 36; ++i) if (rt.overlay_loaded(i)) overlays |= uint64_t(1)<<i;
    model.scene(overlays);
    auto snapshot=model.capture([&](uint32_t a, uint8_t* dst, size_t n) {
        if (n > 0x400000 || a < 0x02000000 || a > 0x02400000-n) return false;
        for (size_t i = 0; i < n; ++i) dst[i] = rt.peek8(a+uint32_t(i));
        return true;
    },frame);
    auto& t=trace();
    std::array<bool,20> live{};
    if(t.file) for(const auto& w:snapshot->windows) {
        const auto i=w.key.slot;
        live[i]=true;
        if(t.keys[i]==w.key && t.counts[i]==w.text.glyphs.size() && t.unsupported[i]==w.text.unsupported && t.from_clear[i]==w.text.from_clear)continue;
        t.keys[i]=w.key;t.counts[i]=w.text.glyphs.size();t.unsupported[i]=w.text.unsupported;t.from_clear[i]=w.text.from_clear;
        std::fprintf(t.file,"P %llu %u %llu %d %d %zu reveal=%d screen=%u\n",(unsigned long long)frame,i,
            (unsigned long long)w.key.generation,w.text.from_clear,w.text.unsupported,w.text.glyphs.size(),w.reveal_offset,w.key.screen);
        for(const auto& g:w.text.glyphs) {
            std::fprintf(t.file,"G %llu %u %d %d %x %u %d %u %u %d ",(unsigned long long)frame,i,g.x,g.y,
                g.requested_code,g.colour,g.advance,g.asset->mode,g.asset->height,g.asset->shadow);
            for(auto b:g.asset->record)std::fprintf(t.file,"%02x",b);
            std::fputc('\n',t.file);
        }
    }
    if(t.file) for(size_t i=0;i<20;++i) if(!live[i] && t.keys[i].session) {
        std::fprintf(t.file,"D %llu %zu\n",(unsigned long long)frame,i);t.keys[i]={};t.counts[i]=0;
    }
    return snapshot;
}
}
