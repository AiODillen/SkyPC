#include <cstring>
#include <atomic>
#include "native_ui_bridge.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
namespace eos::native_ui {
namespace {
std::atomic<uint32_t> held_list[20]; // advanced/team lists claimed in this window's life: kept through clears and ResumeAdvancedMenu (lifecycle_slot), reset by a new window
std::atomic<uint32_t> claimed_fn[20]; // function pointer of the window the last claim decision suppressed in this slot (0 = none); cleared with the slot, read by EOS_UI_VANISH_TRACE
std::atomic<bool> bad_glyph[20]; // an unmapped glyph was drawn in the slot (icons alone do not set this)
std::atomic<bool> bad_icon[20]; // an icon without a usable asset (unknown or clipped) was drawn in the slot: the window stays original
Model model;GlyphAtlas atlas;IconAtlas icons;bool enabled=false;
struct Trace {
    FILE* file=nullptr;
    std::array<Key,20> keys{};
    std::array<size_t,20> counts{};
    std::array<size_t,20> icon_counts{};
    std::array<uint64_t,20> commits{};
    std::array<bool,20> current{};
    uint64_t frame=0;
    unsigned fallbacks=0;
    std::array<bool,20> unsupported{},from_clear{};
    Trace(){if(const char* p=std::getenv("EOS_UI_GLYPH_TRACE")) {file=std::fopen(p,"w");if(!file)std::perror("EOS_UI_GLYPH_TRACE");else setvbuf(file,nullptr,_IOLBF,0);}}
    ~Trace(){if(file)std::fclose(file);}
};
Trace& trace(){static Trace t;return t;}
Read reader(NtrCpu* c) { return [c](uint32_t a,uint8_t* p,size_t n){
    if(n>0x400000 || a<0x02000000 || a>0x02400000-n)return false;
    for(size_t i=0;i<n;++i)p[i]=ntr_rd8(c,a+uint32_t(i));
    return true;
};}
bool video_range(uint32_t a,size_t n) {
    return n<=65536 && ((a>=0x06000000 && a<=0x06080000-n) || (a>=0x06200000 && a<=0x06220000-n));
}
Read video_reader(NtrCpu* c) {return [c](uint32_t a,uint8_t* p,size_t n){
    if(!video_range(a,n))return false;
    for(size_t i=0;i<n;++i)p[i]=ntr_rd8(c,a+uint32_t(i));
    return true;
};}
uint64_t pixel_hash(const std::vector<uint8_t>& bytes) {
    uint64_t h=14695981039346656037ull;
    for(auto b:bytes)h=(h^b)*1099511628211ull;
    return h;
}
void glyph_line(FILE* f,const char* kind,uint64_t frame,uint8_t slot,const GlyphAtom& g) {
    std::fprintf(f,"%s %llu %u %d %d %x %u %d %u %u %d ",kind,(unsigned long long)frame,slot,g.x,g.y,
        g.requested_code,g.colour,g.advance,g.asset->mode,g.asset->height,g.asset->shadow);
    for(auto b:g.asset->record)std::fprintf(f,"%02x",b);
    std::fprintf(f," order=%u\n",g.ordinal);
}
void icon_line(FILE* f,const char* kind,uint64_t frame,uint8_t slot,const IconAtom& g) {
    std::fprintf(f,"%s %llu %u %d %d %u %d %u %u ",kind,(unsigned long long)frame,slot,g.x,g.y,g.index,
        g.advance,g.asset->width,g.asset->height);
    for(auto b:g.asset->pixels)std::fprintf(f,"%02x",b);
    std::fprintf(f," order=%u\n",g.ordinal);
}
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
    for (int i = 0; i < 20; ++i) if (!ntr_rd8(c,window_list+i*window_stride+0xB6)) { claimed_fn[i]=0; bad_glyph[i]=false;bad_icon[i]=false; model.invalidate(i); return; }
    model.invalidate_all();
}
void lifecycle_slot(int slot) { if(slot>=0&&slot<20){claimed_fn[slot]=0;bad_glyph[slot]=false;bad_icon[slot]=false;} model.invalidate(slot); }
void lifecycle_clear(int slot) { if(slot>=0&&slot<20){claimed_fn[slot]=0;bad_glyph[slot]=false;bad_icon[slot]=false;} model.begin_clear(slot); }
void lifecycle_reset() { for(auto& h:held_list)h=0; model.reset();atlas.reset();icons.reset();enabled=false;draw_reset(); }
std::optional<Key> current_key(NtrCpu* c,int slot){return model.key_for(reader(c),slot);}
void glyph_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    const int slot=int32_t(entry[0]);uint32_t ptr,fn;
    if(!header(c,slot,ptr,fn))return;
    const auto mode=ntr_rd32(c,0x020B0624);
    if(mode==2 || mode==3)return; // The nested indexed-bitmap producer records the actual remapped asset.
    GlyphAtom atom;atom.requested_code=entry[3];atom.x=int32_t(entry[1]);atom.y=int32_t(entry[2]);atom.advance=int32_t(c->r[0]);
    auto read=reader(c);
    if(stack_colour([c](uint32_t a,uint8_t* p,size_t n){
        if(n!=4)return false;
        const auto value=ntr_rd32(c,a);for(size_t i=0;i<4;++i)p[i]=uint8_t(value>>(8*i));
        return true;
    },entry[13],atom.colour))atom.asset=atlas.lookup(read,entry[3]);
    if(atom.asset && atom.advance!=atom.asset->advance())atom.asset.reset();
    if(!atom.asset && slot>=0 && slot<20)bad_glyph[slot]=true;
    auto& t=trace();
    if(!atom.asset && t.file && t.fallbacks++<16)std::fprintf(t.file,"U %llu %d glyph=%x advance=%d stack=%08x mode=%u\n",
        (unsigned long long)(t.frame+1),slot,entry[3],atom.advance,entry[13],mode);
    static const bool all=std::getenv("EOS_UI_GLYPH_ALL")!=nullptr;
    if(all)std::fprintf(stderr,"GLYPH f=%llu slot=%d fn=%08x code=%x x=%d y=%d adv=%d col=%u asset=%d\n",(unsigned long long)(t.frame+1),slot,fn,
        entry[3],atom.x,atom.y,atom.advance,atom.colour,atom.asset?1:0);
    model.record_glyph(slot,ptr,fn,std::move(atom));
}
void icon_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    const int slot=int32_t(entry[0]);uint32_t ptr,fn;
    if(!header(c,slot,ptr,fn))return;
    IconAtom atom;atom.index=entry[3];atom.x=int32_t(entry[1]);atom.y=int32_t(entry[2]);atom.advance=int32_t(c->r[0]);
    atom.asset=icons.lookup(reader(c),entry[3]);
    const uint32_t w=window_list+slot*window_stride;
    // Clipped source semantics remain original. Except the battle log's (0x02030568) vertical overflow: a new line scrolls in from
    // below the box (y past its bottom, like its glyphs), so an icon in it (the coin of "picked up 20 [coin]") is clipped for a few
    // frames; marking it bad turned the whole log original with its already-blanked text: an empty vanilla box (dump 20261127-122731).
    const bool scrolls=ntr_rd32(c,w)==0x02030568;
    if(atom.asset && (atom.x<0 || int64_t(atom.x)+atom.asset->width>ntr_rd8(c,w+6)*8
        || (!scrolls && (atom.y<0 || int64_t(atom.y)+atom.asset->height>ntr_rd8(c,w+7)*8))))atom.asset.reset();
    if(std::getenv("EOS_UI_GLYPH_ALL"))std::fprintf(stderr,"ICON f=%llu slot=%d fn=%08x index=%x x=%d y=%d adv=%d asset=%d\n",
        (unsigned long long)(trace().frame+1),slot,fn,entry[3],atom.x,atom.y,atom.advance,atom.asset?1:0);
    if(!atom.asset || atom.advance!=atom.asset->width)bad_icon[slot]=true;
    model.record_icon(slot,ptr,fn,std::move(atom));
}
void rule_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    const int slot=int32_t(entry[0]);uint32_t ptr,fn;
    if(!header(c,slot,ptr,fn))return;
    RuleAtom r;r.x=int32_t(entry[1]);r.y=int32_t(entry[2]);r.width=int32_t(entry[3]);
    if(!stack_colour([c](uint32_t a,uint8_t* p,size_t n){
        if(n!=4)return false;
        const auto value=ntr_rd32(c,a);for(size_t i=0;i<4;++i)p[i]=uint8_t(value>>(8*i));
        return true;
    },entry[13],r.colour))bad_glyph[slot]=true;
    model.record_rule(slot,ptr,fn,r);
}
void bar_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    const uint32_t text=entry[0];
    if(text<0x02000000 || text>=0x02400000-0x114)return;  // (the game's text context: slot s8 +0, colour +0x110)
    const int slot=int8_t(ntr_rd8(c,text));uint32_t ptr,fn;
    if(!header(c,slot,ptr,fn))return;
    RuleAtom r;r.x=int32_t(entry[1]);r.y=int32_t(entry[2]);r.width=int32_t(entry[3]);r.colour=uint8_t(ntr_rd32(c,text+0x110));
    model.record_rule(slot,ptr,fn,r);
}
void scroll_completed(NtrCpu* c,const uint32_t* entry,int rows) {
    if(!enabled && !trace().file)return;
    const int slot=int32_t(entry[0]);uint32_t ptr,fn;
    if(header(c,slot,ptr,fn))model.scroll(slot,ptr,fn,rows);
}
void transfer_completed(NtrCpu* c,const uint32_t* entry) {
    // Match the copy inside EU sub_02028A64, before its header source/destination advances and pending length clears.
    if(entry[14]!=0x02028F8C || (!enabled && !trace().file))return;
    model.transfer(reader(c),video_reader(c),entry[1],entry[0],entry[2]);
}
void clear_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    uint32_t ptr,fn;const int slot=int32_t(entry[0]);
    if(header(c,slot,ptr,fn))model.clear_text(slot,ptr,fn);
}
std::atomic<bool> suppression{false};
std::atomic<uint64_t> loaded_overlays{0}; // last captured overlay mask: overlay window callbacks share addresses, so they count only while loaded
std::atomic<bool> sub_screen{true};
std::atomic<bool> advanced_menus{true}; // advanced menus (0x0202C058) claimed (off while replaying a bug dump recorded before them)
void set_suppression(bool on) { suppression.store(on,std::memory_order_relaxed); }
void set_sub_screen(bool on) { sub_screen.store(on,std::memory_order_relaxed); }
std::atomic<bool> more_menus{true}; // team selection menus, simple menus that stay open (partial_menu), a list being reprinted
void set_more_menus(bool on) { more_menus.store(on,std::memory_order_relaxed); }
std::atomic<bool> panel_menus{true}; // the options menus and Sky Jukebox windows
void set_panel_menus(bool on) { panel_menus.store(on,std::memory_order_relaxed); }
std::atomic<bool> ghost_fix{true};
void set_ghost_fix(bool on) { ghost_fix.store(on,std::memory_order_relaxed); }
void set_advanced_menus(bool on) { advanced_menus.store(on,std::memory_order_relaxed); }
std::atomic<uint32_t> parts{part::All};
void set_parts(uint32_t mask) { parts.store(mask,std::memory_order_relaxed); }
std::atomic<bool> redraw{false};
void set_redraw(bool on) { redraw.store(on,std::memory_order_relaxed); }
// `instead` hook of the EU text-map writer (02028758): for a window the port draws itself, the cells of its rectangle in the screen-0
// map buffer are zeroed (what a cleared window leaves) instead of being filled with the window's tile ids. Only plain two-row SimpleMenus
// on screen 0 are claimed; the guest's window/menu state, input and results are untouched.
// Screen-1 BG map objects (EU sub_0202843C): 0x022A8440 = the windows' text (engine B BG0), 0x022A8424 = their 9-slice frames (BG1,
// drawn once by EU 0x02027E7C when a window opens). +0 layout (0: 32x32), +1 dirty, +0x10 VRAM, +0x14 size, +0x18 RAM buffer.
// EU 0x0200B340 copies a dirty buffer to VRAM (waiting for the DMA). Claimed screen-1 windows are hidden by clearing their cells in
// VRAM after that copy, never in the game's buffers; a changed claim marks both dirty first, so the original comes back by itself.
constexpr uint32_t sub_text_obj=0x022A8440,sub_frame_obj=0x022A8424;
bool sub_map(NtrCpu* c) {
    for(const uint32_t obj:{sub_text_obj,sub_frame_obj}) {
        const uint32_t vram=ntr_rd32(c,obj+0x10);
        if(ntr_rd8(c,obj)!=0 || ntr_rd32(c,obj+0x14)!=0x800 || vram<0x06200000 || vram>0x06220000-0x800) return false;
    }
    return true;
}
struct SubRect {uint8_t x=0,y=0,w=0,h=0;bool operator==(const SubRect&) const=default;};
std::array<SubRect,20> sub_masked{},sub_now{};
// A rich menu (Snapshot::rich_menu) is drawn from its journal: one line per row, after an optional title line.
bool rich_menu_lines_ok(int slot,uint32_t count){const size_t n=model.text_lines(slot);return n==count || n==count+1;}
// The window's class must be on (set_parts) as well.
bool claimed_window_impl(NtrCpu* c,int slot) {
    if(!suppression.load(std::memory_order_relaxed) || slot<0 || slot>=20) return false;
    const uint32_t mask=parts.load(std::memory_order_relaxed);
    {const uint32_t fn=ntr_rd32(c,window_list+slot*window_stride);
     const uint32_t bit=fn==0x0202F77C ? part::Dialogue : fn==0x0202FA00 ? part::Portrait
        : (fn==0x0202FD50 || fn==0x02030080 || fn==0x022FF944 || fn==0x0202E9FC || fn==0x0233FB7C) ? part::TextBoxes : fn==0x02030568 ? part::Alert
        : (fn==0x0202C058 || fn==0x02031530) ? part::Advanced : journal_panel(fn,~uint64_t(0)) ? part::Moves : fn==0x0202CAFC ? part::Collection
        : fn==0x022BD7B4 ? part::Bag : part::Menus|part::RichMenus;  // (Simple/Parent menus: plain or rich, decided below)
     if(!(mask&bit)) return false;}
    const uint32_t w=window_list+slot*window_stride;
    // Screen 1 (engine B: the questionnaire's aura reading, its screen pair swapped) only for the talk box and its portrait, and only while
    // its BG map object is a plain 32-wide map (suppress_text_map clears its cells there). Other windows/screens stay original.
    const uint8_t screen=ntr_rd8(c,w+8);
    if(screen>1 || (screen==1 && !sub_screen.load(std::memory_order_relaxed))) return false;
    if(screen==1 && ((ntr_rd32(c,w)!=0x0202F77C && ntr_rd32(c,w)!=0x0202FA00) || !sub_map(c))) return false;
    // The port draws one talk box, the main screen's first (Snapshot::dialogue): beside a live one, the other screen's stays original.
    if(screen==1 && panel_menus.load(std::memory_order_relaxed))
        for(int i=0;i<20;++i){const uint32_t o=window_list+i*window_stride;
            if(i==slot || ntr_rd8(c,o+0xB6)!=2 || ntr_rd8(c,o+8)!=0 || ntr_rd32(c,o)!=0x0202F77C)continue;
            const uint32_t p=ntr_rd32(c,o+12);
            if(p>=0x02000000 && p<0x02400000-8 && ntr_rd32(c,p+4)!=0)return false;}
    // +0x11 set: a mirrored portrait (speaker on the right; its map cells carry the h-flip bit inside the same rectangle) or a vertical window.
    const bool mirrored=ntr_rd8(c,w+0x11)!=0;
    if(mirrored && ntr_rd32(c,w)!=0x0202FA00) return false;
    // Dialogue box (EU 0x0202F77C): text comes from the glyph journal; the portrait window beside it stays original.
    // Not while inactive (state 0, as Snapshot::dialogue); a bad glyph/icon makes the model's text unsupported: no native draw.
    if(ntr_rd32(c,w)==0x0202F77C){const uint32_t p=ntr_rd32(c,w+12);
        return p>=0x02000000 && p<0x02400000-8 && ntr_rd32(c,p+4)!=0 && !bad_glyph[slot] && !bad_icon[slot];}
    // Portrait window (0x0202FA00): drawn from the kaomado asset when the render parameters are stable (state 3, +0x29 clear), as in the model.
    // Also claimed in the one-frame loading (2, before 3; the window writes its map then too) and closing (4, +0x29 set) states: the port
    // keeps showing the previous portrait for that frame (Snapshot::portrait_changing), else the original and its frame flash for one frame.
    if(ntr_rd32(c,w)==0x0202FA00){const uint32_t p=ntr_rd32(c,w+12);
        if(p<0x02000000 || p>=0x02400000-0x200)return false;
        const uint32_t st=ntr_rd32(c,p+4);
        return (st==3 && ntr_rd8(c,p+0x29)==0) || st==2 || st==4;}
    // TextBox (0x0202FD50): description / area-name boxes. Claimed only if the model would draw it, so a box with icons stays original.
    // Also the name-entry keyboard and its entry field (their cursors, skipped by suppress_cursor, are drawn by the port from the input context).
    if(ntr_rd32(c,w)==0x0202FD50) return !bad_glyph[slot] && !bad_icon[slot]; // icons with an asset are drawn natively (the shop's bag-count box)
    // Passive boxes drawn as TextBoxes (Snapshot::textboxes): the ground menu's area name and the ov11 team info (only while overlay 11 is
    // loaded: the model's kind for 0x022FF944).
    if(ntr_rd32(c,w)==0x02030080) return !bad_glyph[slot] && !bad_icon[slot];
    // Scroll box (0x0202E9FC: the "Info" descriptions): drawn as a TextBox (title, rule, text, close icon) from its journal.
    if(ntr_rd32(c,w)==0x0202E9FC) return !bad_glyph[slot] && !bad_icon[slot];
    // ov9 Sky Jukebox "Locked" box: a passive text box (Snapshot::textboxes).
    if(ntr_rd32(c,w)==0x0233FB7C) return panel_menus.load(std::memory_order_relaxed) && ((loaded_overlays.load(std::memory_order_relaxed)>>9)&1) && !bad_glyph[slot] && !bad_icon[slot];
    if(ntr_rd32(c,w)==0x022FF944) return ((loaded_overlays.load(std::memory_order_relaxed)>>11)&1) && !bad_glyph[slot] && !bad_icon[slot];
    // Alert box / battle log (0x02030568): runs, icons and separators from the journal while shown (states 1-3, as Snapshot::alert()).
    if(ntr_rd32(c,w)==0x02030568){const uint32_t p=ntr_rd32(c,w+12);
        if(p<0x02000000 || p>=0x02400000-8)return false;
        const uint32_t st=ntr_rd32(c,p+4);
        return st>=1 && st<=3 && !bad_glyph[slot] && !bad_icon[slot];}
    // Advanced menu (0x0202C058: partner list, IQ skills): drawn from its journal as Snapshot::advanced(): live, a sane paged context,
    // journal lines = the page's rows (+ a title line if flagged), no glyph/icon the port cannot draw.
    // The team selection menu (0x02031530: Croagunk's View List, the Link Shop and others) has the same layout (flags +0xFC, state +0x19C).
    const bool more=more_menus.load(std::memory_order_relaxed);
    if(ntr_rd32(c,w)==0x0202C058 || (more && ntr_rd32(c,w)==0x02031530)){
        if(!advanced_menus.load(std::memory_order_relaxed) || ntr_rd8(c,w+0xB6)!=2 || bad_glyph[slot] || bad_icon[slot]) return false;
        const uint32_t p=ntr_rd32(c,w+12);
        if(p<0x02000000 || p>=0x02400000-0x200) return false;
        const uint32_t rows=advanced_rows_on_page(ntr_rd32(c,p+0xC4),ntr_rd32(c,p+0xCC),ntr_rd32(c,p+0xD0),ntr_rd32(c,p+0xD4));
        if(rows<1 || ntr_rd32(c,p+0xC0)>=rows) return false;
        // No text at all: the list is being printed again (a page or a reopened list: the Dojo mazes, the Destination list). The map
        // written now would show the game's text for as long as the window stays, so a slot that was ours stays ours.
        const size_t lines=model.text_lines(slot);
        if(!lines && more && held_list[slot]==ntr_rd32(c,w)) return true;
        if(lines!=rows+((ntr_rd32(c,p+0x14)&0x800)?1:0)) return false;
        held_list[slot]=ntr_rd32(c,w);
        return true;}
    // Moves list (0x02030DDC): coloured text panel from the journal; its icons (page arrows, buttons) are replaced by native ones.
    if(ntr_rd32(c,w)==0x02030DDC) return !bad_glyph[slot] && !bad_icon[slot];
    // The other journal panels (options menus, Sky Jukebox): the same, once they have printed something.
    if(journal_panel(ntr_rd32(c,w),loaded_overlays.load(std::memory_order_relaxed)))
        return panel_menus.load(std::memory_order_relaxed) && ntr_rd8(c,w+0xB6)==2 && model.text_lines(slot) && !bad_glyph[slot] && !bad_icon[slot];
    // Collection menu (0x0202CAFC: shop goods, storage lists): drawn in the game's layout from the journal in every state while live.
    if(ntr_rd32(c,w)==0x0202CAFC) return !bad_glyph[slot] && !bad_icon[slot];
    // ov10 inventory list (0x022BD7B4): title/rows from the glyph journal.
    if(ntr_rd32(c,w)==0x022BD7B4) return (loaded_overlays.load(std::memory_order_relaxed)>>10)&1;
    // Single-page Simple (0x0202B8BC) and Parent (0x0202AEF0, e.g. the title menu) menus share the input context layout; same flag gate as the model.
    const uint32_t fn=ntr_rd32(c,w);
    if(ntr_rd8(c,w+0xB6)!=2 || (fn!=0x0202B8BC && fn!=0x0202AEF0)) return false;
    const uint32_t ptr=ntr_rd32(c,w+12);
    if(ptr<0x02000000 || ptr>=0x02400000-0x200) return false;
    const uint32_t flags=ntr_rd32(c,ptr+0x14);
    const bool parent=fn==0x0202AEF0;
    // partial_menu (0x400000: stays open after a pick; Croagunk's Swap / Info / Exit, the Recycle Shop's item list).
    if(!(flags&1) || (flags&(0x1000000|0x8000000|0x10000000|(parent||more?0:0x400000)))) return false;
    const uint32_t count=ntr_rd32(c,ptr+0xD4);
    if(!(count>=1 && count<=kMaxRows && ntr_rd32(c,ptr+0xC4)==count && (parent || ntr_rd32(c,ptr+0xD0)==1))) return false;
    // Same row-safety rule as the model (drawable): plain printable labels only, so a menu the model cannot draw stays original.
    const uint32_t items=ntr_rd32(c,ptr+0x198);
    if(items<0x02000000 || items>0x02400000-(count+1)*260) return false;
    if(ntr_rd32(c,ptr+0x19C)>9 || ntr_rd32(c,ptr+0xC0)>=count) return false;
    // Colour codes ([CS:x], [CR]) and accented letters make it a rich menu (Window::rich): drawn from its glyph journal, so the
    // journal must hold no glyph/icon the port cannot draw (the model also wants one line per row, plus an optional title line).
    bool rich=false;
    for(uint32_t r=0;r<count;++r){bool ended=false;uint32_t n=0;
        for(uint32_t k=0;k<256;++k){const uint8_t ch=ntr_rd8(c,items+r*260+k);if(!ch){ended=true;break;}if(ch==0x81&&k+1<256){const uint8_t d=ntr_rd8(c,items+r*260+k+1);if(d<0xA8||d>0xAB)return false;++k;++n;continue;}
            if(ch=='['){std::string t;for(uint32_t j=0;j<16&&k+j<256;++j){const uint8_t d=ntr_rd8(c,items+r*260+k+j);if(!d)break;t+=char(d);}
                if(const size_t len=rich_label_code(t)){k+=uint32_t(len)-1;rich=true;continue;}
                return false;}
            if(ch>=0xA0){rich=true;++n;continue;}
            if(ch<32||ch>126)return false;++n;}
        if(!ended||!n)return false;}
    if(rich && (bad_glyph[slot] || bad_icon[slot] || !rich_menu_lines_ok(slot,count))) return false;
    return (mask&(rich ? part::RichMenus : part::Menus))!=0;
}
bool claimed_window(NtrCpu* c,int slot) {
    const bool r=claimed_window_impl(c,slot);
    claimed_fn[slot]=r ? ntr_rd32(c,window_list+slot*window_stride) : 0;
    // testing (N3 coverage survey): each change of a slot's (fn, screen, claimed) decision; "orig" = still drawn by the game.
    static const bool claim_trace=std::getenv("EOS_UI_CLAIM_TRACE")!=nullptr;
    if(claim_trace && slot>=0 && slot<20){static uint64_t last[20]{};const uint32_t w=window_list+slot*window_stride,fn=ntr_rd32(c,w);
        const uint64_t key=(uint64_t(fn)<<16)|(uint64_t(ntr_rd8(c,w+8))<<8)|(r?1:2);
        if(last[slot]!=key){last[slot]=key;const uint32_t p=ntr_rd32(c,w+12);const bool ok=p>=0x02000000&&p<0x02400000-0x200;
            std::fprintf(stderr,"CLAIM f=%llu slot=%d fn=%08x scr=%u rect=%u,%u %ux%u %s live=%u st=%u flags=%08x count=%u/%u/%u glyph=%d icon=%d mirror=%u\n",
            (unsigned long long)(trace().frame+1),slot,fn,ntr_rd8(c,w+8),ntr_rd8(c,w+4),ntr_rd8(c,w+5),ntr_rd8(c,w+6),ntr_rd8(c,w+7),r?"native":"orig",
            ntr_rd8(c,w+0xB6),ok?ntr_rd32(c,p+4):0,ok?ntr_rd32(c,p+0x14):0,ok?ntr_rd32(c,p+0xD4):0,ok?ntr_rd32(c,p+0xC4):0,ok?ntr_rd32(c,p+0xD0):0,
            int(bad_glyph[slot]),int(bad_icon[slot]),ntr_rd8(c,w+0x11));}}
    return r;
}
bool suppress_text_map(NtrCpu* c,int slot) {
    if(!claimed_window(c,slot)) return false;
    const uint32_t w=window_list+slot*window_stride;
    const uint32_t x=ntr_rd8(c,w+4),y=ntr_rd8(c,w+5),cw=ntr_rd8(c,w+6),ch=ntr_rd8(c,w+7);
    if(!cw || !ch || x+cw>32) return false;
    if(ntr_rd8(c,w+8)!=0) return false;  // (screen 1: the original writes its map; sub_map_copied hides it in VRAM)
    const uint32_t buffer=(ntr_rd16(c,0x020B06B8)^1)&1;
    const uint32_t map=0x022AA39C+buffer*0x904+0x100;
    for(uint32_t r=0;r<ch;++r) for(uint32_t col=0;col<cw;++col) ntr_wr16(c,map+((y+r)&31)*0x40+(x+col)*2,0);
    // Only the rectangles listed in the buffer (EU sub_02029000: count at +0x900, 16-byte x/y/w/h entries, at most 16) are copied
    // to the BG map object (EU sub_02029054). Normally a claimed window was never drawn there, so it is not listed; after a class
    // switch (set_redraw) its original cells are, and the zeroes must be copied over them.
    // Always listed (ghost_fix): a claimed window's old text can be on the displayed map from before (a window the game drew itself while
    // the claim said no, a team list under the summary pages; a bug dump's restored maps), and would show wherever the native panel is not.
    // The zeroes of its own rectangle copied over it each time are harmless. (Off for old dumps: this writes the guest's list.)
    const bool drawn_by_game=ghost_fix.load(std::memory_order_relaxed);
    if(redraw.load(std::memory_order_relaxed) || drawn_by_game){
        const uint32_t list=0x022AA39C+buffer*0x904,n=ntr_rd32(c,list+0x900);
        if(n<16){ntr_wr32(c,list+0x900,n+1);ntr_wr32(c,list+n*16,x);ntr_wr32(c,list+n*16+4,y);ntr_wr32(c,list+n*16+8,cw);ntr_wr32(c,list+n*16+12,ch);}
    }
    return true;
}
// On entry to the BG map copy pass (EU 0x0202917C, the three map objects): decide this frame's claimed screen-1 rectangles; where
// they changed, mark both objects dirty so the copies restore the original cells before the new ones are cleared.
void sub_map_copy_begin(NtrCpu* c) {
    sub_now={};
    for(int i=0;i<20;++i){const uint32_t w=window_list+i*window_stride;
        if(ntr_rd8(c,w+0xB6) && ntr_rd8(c,w+8)==1 && claimed_window(c,i))
            sub_now[i]={uint8_t(ntr_rd8(c,w+4)),uint8_t(ntr_rd8(c,w+5)),uint8_t(ntr_rd8(c,w+6)),uint8_t(ntr_rd8(c,w+7))};}
    if(sub_now!=sub_masked){ntr_wr8(c,sub_text_obj+1,1);ntr_wr8(c,sub_frame_obj+1,1);sub_masked=sub_now;}
}
void sub_map_copied(NtrCpu* c,const uint32_t* entry) {
    const uint32_t obj=entry[0];
    if(obj!=sub_text_obj && obj!=sub_frame_obj)return;
    const uint32_t vram=ntr_rd32(c,obj+0x10);const int m=obj==sub_frame_obj ? 1 : 0;  // (the frame lies one cell around the window)
    for(const auto& r:sub_masked) if(r.w && r.h)
        for(int y=int(r.y)-m;y<int(r.y)+r.h+m;++y) for(int x=int(r.x)-m;x<int(r.x)+r.w+m;++x)
            if(x>=0 && x<32 && y>=0 && y<32) ntr_wr16(c,vram+uint32_t(y*32+x)*2,0);
}
void text_map_completed(NtrCpu* c,const uint32_t* entry) {
    if(!enabled && !trace().file)return;
    uint32_t ptr,fn;const int slot=int32_t(entry[0]);
    if(!header(c,slot,ptr,fn))return;
    const uint32_t w=window_list+slot*window_stride;
    TextMap map;map.screen=ntr_rd8(c,w+8);map.x=ntr_rd8(c,w+4);map.y=ntr_rd8(c,w+5);map.w=ntr_rd8(c,w+6);map.h=ntr_rd8(c,w+7);
    map.base=ntr_rd16(c,w+0x30);map.vertical=ntr_rd8(c,w+0x11)!=0;map.visible_arg=entry[1]!=0;
    if(std::getenv("EOS_UI_MAP_TRACE"))std::fprintf(stderr,"MAP f=%llu slot=%d fn=%08x contents=%08x state=%u count=%u scr=%u rect=%u,%u %ux%u base=%x flag=%u lr=%08x\n",(unsigned long long)(trace().frame+1),slot,fn,ptr,ntr_rd32(c,ptr+0x19C),ntr_rd32(c,ptr+0xD4),map.screen,map.x,map.y,map.w,map.h,map.base,entry[1],c->r[14]);
    model.record_text_map(slot,ptr,fn,map);
}
void window_created(NtrCpu* c,const uint32_t*) {
    if(!enabled && !trace().file)return;
    uint32_t ptr,fn;const int slot=int32_t(c->r[0]);
    // NewWindow zeroes its allocated tile buffer before returning the actual ID.
    if(header(c,slot,ptr,fn))model.clear_text(slot,ptr,fn);
}
std::shared_ptr<const Snapshot> capture(ntr::Runtime& rt, uint64_t frame, const ntr::FramePresentation* rendered) {
    enabled=true;
    draw_capture_begin(rt,frame);
    uint64_t overlays = 0;
    for (int i = 0; i < 36; ++i) if (rt.overlay_loaded(i)) overlays |= uint64_t(1)<<i;
    model.scene(overlays);loaded_overlays.store(overlays,std::memory_order_relaxed);
    auto captured=model.capture([&](uint32_t a, uint8_t* dst, size_t n) {
        if (n > 0x400000 || a < 0x02000000 || a > 0x02400000-n) return false;
        for (size_t i = 0; i < n; ++i) dst[i] = rt.peek8(a+uint32_t(i));
        return true;
    },frame,[&](uint32_t a,uint8_t* dst,size_t n){
        if(!video_range(a,n))return false;
        for(size_t i=0;i<n;++i)dst[i]=rt.peek8(a+uint32_t(i));
        return true;
    },draw_capture_window);
    {   // Screen-0 windows are on engine A BG1, 8bpp: with extended BG palettes on (DISPCNT bit 30, the dungeon) they use ext slot 1
        // (slot 3 with BG1CNT bit 13), bank 0; otherwise the standard 256-colour BG palette.
        auto full=std::const_pointer_cast<Snapshot>(captured);
        const auto rd16=[&](uint32_t a){return uint16_t(rt.peek8(a)|rt.peek8(a+1)<<8);};
        const uint32_t dispcnt=rd16(0x04000000)|uint32_t(rd16(0x04000002))<<16;const uint16_t bg1cnt=rd16(0x0400000A);
        const bool ext=(dispcnt>>30)&1 && (bg1cnt>>7)&1;const uint32_t slot=(bg1cnt>>13)&1 ? 3 : 1;
        for(uint32_t i=0;i<256;++i)full->palette[i]=ext ? uint16_t(rt.peek_bg_ext_palette(slot*0x2000+2*i)) : rd16(0x05000000+2*i);
        // Screen-1 windows: text on engine B BG0 (map object 0x022A8440; ext slot 0, or 2 with BG0CNT bit 13; VRAM bank H).
        const uint32_t dispcnt_b=rd16(0x04001000)|uint32_t(rd16(0x04001002))<<16;const uint16_t bg0cnt_b=rd16(0x04001008);
        const bool ext_b=(dispcnt_b>>30)&1 && (bg0cnt_b>>7)&1;const uint32_t slot_b=(bg0cnt_b>>13)&1 ? 2 : 0;
        for(uint32_t i=0;i<256;++i)full->palette_sub[i]=ext_b ? uint16_t(rt.peek_sub_bg_ext_palette(slot_b*0x2000+2*i)) : rd16(0x05000400+2*i);
        // Engine A master brightness (DS 0x0400006C: factor 0-16, mode 1 = towards white, 2 = towards black): the screen fades of
        // scene changes and narration. The port's windows fade with it (the original windows are BG layers under the same fade).
        const uint16_t mb=rendered && rendered->valid ? rendered->brightness[0] : rd16(0x0400006C);const unsigned mode=mb>>14,factor=std::min(16u,unsigned(mb&31u));
        full->fade=mode==1||mode==2 ? factor/16.0f : 0.0f; full->fade_white=mode==1;
        const uint16_t mbb=rendered && rendered->valid ? rendered->brightness[1] : rd16(0x0400106C);const unsigned mode_b=mbb>>14,factor_b=std::min(16u,unsigned(mbb&31u));
        full->fade_sub=mode_b==1||mode_b==2 ? factor_b/16.0f : 0.0f; full->fade_sub_white=mode_b==1;
        full->fade_white_level=rendered && rendered->valid ? rendered->white_level : 1.0f;
        if(std::getenv("EOS_UI_SUB_TRACE"))std::fprintf(stderr,"SUB f=%llu dispcnt_b=%08x bgcnt_b=%04x,%04x,%04x,%04x mb=%04x/%04x\n",(unsigned long long)frame,
            rd16(0x04001000)|uint32_t(rd16(0x04001002))<<16,rd16(0x04001008),rd16(0x0400100A),rd16(0x0400100C),rd16(0x0400100E),mb,mbb); }
    std::shared_ptr<const Snapshot> snapshot=captured;
    static const bool vanish_trace=std::getenv("EOS_UI_VANISH_TRACE")!=nullptr,orig_trace=std::getenv("EOS_UI_ORIG_TRACE")!=nullptr;
    if(vanish_trace || orig_trace) {
        bool drawn[20]{};
        if(auto* w=snapshot->menu())drawn[w->key.slot]=true;
        if(auto* w=snapshot->list())drawn[w->key.slot]=true;
        if(auto* w=snapshot->dialogue())drawn[w->key.slot]=true;
        if(auto* w=snapshot->portrait())drawn[w->key.slot]=true;
        if(auto* w=snapshot->portrait_changing())drawn[w->key.slot]=true;
        if(auto* w=snapshot->moves())drawn[w->key.slot]=true;
        if(auto* w=snapshot->collection())drawn[w->key.slot]=true;
        if(auto* w=snapshot->rich_menu())drawn[w->key.slot]=true;
        if(auto* w=snapshot->advanced())drawn[w->key.slot]=true;
        if(auto* w=snapshot->alert())drawn[w->key.slot]=true;
        for(auto* w:snapshot->textboxes())drawn[w->key.slot]=true;
        bool empty[20]{};for(const auto& w:snapshot->windows)if((w.text.glyphs.empty()&&w.text.icons.empty())||(w.kind==Kind::Dialogue&&w.state==0))empty[w.key.slot]=true; // nothing to draw (or hidden by the game: inactive dialogue): not a loss
        // testing (N3 coverage survey): runs of a window with text that the port does not draw (the game's own window is shown).
        if(orig_trace){static uint32_t shown[20]{};static uint64_t since[20]{};
            for(int i=0;i<20;++i){uint32_t now=0;const char* kind="";unsigned state=0;
                for(const auto& w:snapshot->windows)if(w.key.slot==i&&!empty[i]&&!drawn[i]){now=w.fn;kind=kind_name(w.kind);state=w.state;}
                if(now!=shown[i]){if(shown[i])std::fprintf(stderr,"ORIG-END f=%llu slot=%d fn=%08x frames=%llu\n",(unsigned long long)frame,i,shown[i],(unsigned long long)(frame-since[i]));
                    if(now)std::fprintf(stderr,"ORIG f=%llu slot=%d fn=%08x kind=%s state=%u\n",(unsigned long long)frame,i,now,kind,state);
                    shown[i]=now;since[i]=frame;}}}
        if(!vanish_trace) goto vanish_done;
        {static uint32_t last[20]{};static int run[20]{};static const int vanish_min=std::getenv("EOS_UI_VANISH_MIN")?std::max(1,std::atoi(std::getenv("EOS_UI_VANISH_MIN"))):20;
        for(int i=0;i<20;++i){const uint32_t fn=claimed_fn[i];const uint32_t now=fn&&!drawn[i]&&!empty[i]?fn:0;
            run[i]=now&&now==last[i]?run[i]+1:(now?1:0);
            if(run[i]==vanish_min)std::fprintf(stderr,"VANISH f=%llu slot=%d fn=%08x (undrawn for %d captures)\n",(unsigned long long)(frame-vanish_min+1),i,now,vanish_min);
            last[i]=now;}}
        vanish_done:;
    }
    auto& t=trace();
    t.frame=frame;t.fallbacks=0;
    if(std::getenv("EOS_UI_PORTRAIT_TRACE")) for(const auto& w:snapshot->windows) if(w.kind==Kind::Portrait){
        uint32_t ptr=0;for(int i=0;i<4;++i)ptr|=uint32_t(rt.peek8(window_list+w.key.slot*window_stride+12+i))<<(8*i);
        std::fprintf(stderr,"PT f=%llu slot=%u state=%u cand=%d b29=%u b28=%u b2a=%u\n",(unsigned long long)frame,w.key.slot,w.state,w.portrait_asset_candidate,
            rt.peek8(ptr+0x29),rt.peek8(ptr+0x28),rt.peek8(ptr+0x2A));
    }
    std::array<bool,20> live{};
    if(t.file) for(const auto& w:snapshot->windows) {
        const auto i=w.key.slot;
        live[i]=true;
        if(t.keys[i]!=w.key || t.counts[i]!=w.text.glyphs.size() || t.icon_counts[i]!=w.text.icons.size()
            || t.unsupported[i]!=w.text.unsupported || t.from_clear[i]!=w.text.from_clear) {
            t.keys[i]=w.key;t.counts[i]=w.text.glyphs.size();t.icon_counts[i]=w.text.icons.size();
            t.unsupported[i]=w.text.unsupported;t.from_clear[i]=w.text.from_clear;
            std::fprintf(t.file,"P %llu %u %llu %d %d %zu reveal=%d screen=%u icons=%zu\n",(unsigned long long)frame,i,
                (unsigned long long)w.key.generation,w.text.from_clear,w.text.unsupported,w.text.glyphs.size(),w.reveal_offset,w.key.screen,w.text.icons.size());
            for(const auto& g:w.text.glyphs)glyph_line(t.file,"G",frame,i,g);
            for(const auto& g:w.text.icons)icon_line(t.file,"I",frame,i,g);
        }
        const auto serial=w.transferred ? w.transferred->serial : 0;
        if(t.commits[i]!=serial || t.current[i]!=w.raster_current) {
            t.commits[i]=serial;t.current[i]=w.raster_current;
            const auto& r=w.transferred;
            std::fprintf(t.file,"C %llu %u %llu %u %u %u %d %016llx %zu %zu clear=%d unsupported=%d\n",
                (unsigned long long)frame,i,(unsigned long long)serial,r ? r->width : 0,r ? r->height : 0,r ? r->screen : 0,
                w.raster_current,(unsigned long long)(r ? pixel_hash(r->tiles) : 0),r ? r->text.glyphs.size() : 0,
                r ? r->text.icons.size() : 0,r && r->text.from_clear,r && r->text.unsupported);
            if(r){for(const auto& g:r->text.glyphs)glyph_line(t.file,"J",frame,i,g);for(const auto& g:r->text.icons)icon_line(t.file,"B",frame,i,g);}
        }
    }
    if(t.file) for(size_t i=0;i<20;++i) if(!live[i] && t.keys[i].session) {
        std::fprintf(t.file,"D %llu %zu\n",(unsigned long long)frame,i);t.keys[i]={};t.counts[i]=0;t.icon_counts[i]=0;t.commits[i]=0;t.current[i]=false;
    }
    draw_capture_end();return snapshot;
}
}
