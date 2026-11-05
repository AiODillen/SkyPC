#include "native_world_scene.hpp"
#include "cfie_game.hpp"
#include "ntr/runtime.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

extern "C" int ffcc_ground_layers[2];

namespace eos::world {
namespace {
bool enabled = false;
struct Floor {
    uint32_t dungeon = 0;
    uint16_t identity = 0;
    bool valid = false;
    std::array<uint32_t, 56*32> addresses{};
    std::array<uint16_t, 56*32*9> entries{};
    uint32_t outside_address = 0;
    std::array<uint16_t, 9> outside{};
} floor;
struct Grid {
    uint32_t dungeon=0;
    uint16_t identity=0;
    bool hidden=false;
    std::array<uint16_t,9> blank{};
    std::array<bool,120*64> known{};
    std::array<uint16_t,120*64*9> entries{};
} grid;
struct Ground {
    bool valid = false, wrap = false, repeat = false;  // repeat: past the left/right edge the outer wall (cfie::edge_column), else mirrored
    int periods[2] = {0, 0};
    uint32_t owner = 0;
    int width = 0, height = 0, col = 0, row = 0;
    std::vector<uint16_t> entries;
};
// Per engine/layer the latest few captures, newest first: the tilemap the hardware shows may be a draw behind or ahead of the
// newest (the camera crossing a chunk), and the projection takes the one that matches the commit.
constexpr int kGroundHistory=3;
std::array<Ground,kGroundHistory> ground[2][4];
int div8(int x) { return x>=0 ? x/8 : -((-x+7)/8); }
int div3(int x) { return x >= 0 ? x/3 : -((-x+2)/3); }
int mod(int x,int n) { return (x%n+n)%n; }
bool ram(uint32_t p, size_t n=1) { return p>=0x02000000 && uint64_t(p)+n<=0x02400000; }
// Passive selection from map/render facts. No guest helper, PRNG, visibility update or clock writes.
uint32_t resolve(NtrCpu* c,uint32_t d,int x,int y,bool bazaar) {
    const auto g=d+0x40C4;
    const auto tile=ntr_rd32(c,x<0 || x>=56 || y<0 || y>=32 ? 0x0235433C : d+0xD2E4+4*(y*56+x));
    if (!ram(tile,20)) return 0;
    const auto terrain=ntr_rd16(c,tile), visibility=ntr_rd16(c,tile+2);
    if (terrain&0x3000) return g+0xE032;
    if (terrain&0x20) return g+0xE020;
    const auto normal=g+0xC1E4+18*ntr_rd16(c,tile+4);
    if (ntr_rd8(c,d+0x1A245)) return normal;
    if (visibility&4) return g+0xE044;
    const auto entity=ntr_rd32(c,tile+0x10);
    if (entity) {
        if (!ram(entity,0xB8)) return 0;
        if (ntr_rd8(c,entity+0x20) || ntr_rd8(c,d+0x1A244)) {
            const auto type=ntr_rd32(c,entity);
            if (type==2) {
                const auto info=ntr_rd32(c,entity+0xB4);
                if (!ram(info)) return 0;
                return g+0xDE04+18*ntr_rd8(c,info);
            }
            if (type==5) return g+0xDE04+18*int16_t(ntr_rd16(c,g+0x14));
        }
        return normal;
    }
    // r1 in the game's final test is the visibility result after the entity visibility branch.
    if (!bazaar && (terrain&0x200)) return g+0xDE04+18*int16_t(ntr_rd16(c,g+0x14));
    return normal;
}
// Tilemap cell (x, y) of a ground layer's window (draw_map_window: chunk g.col + i at tile column 2 + 3i, rows from chunk g.row),
// x unwrapped: also left of column 2 or right of 61, where the hardware tilemap ends but the map goes on. Past the map's left/right
// edge the map's outer wall repeats, or the map is mirrored (or wraps); above/below it there is nothing the original would show (false).
bool ground_entry(const Ground& g,int x,int y,uint16_t& out) {
    int mx=g.col+div3(x-2),my=g.row+y/3;
    bool flip=false;
    if(g.wrap) { mx=mod(mx,g.width); my=mod(my,g.height); }
    else if(g.repeat) {
        mx=cfie::edge_column(mx,g.width,g.periods[0],g.periods[1],flip);
        if(my<0 || my>=g.height) return false;
    } else {
        if(mx<0) {mx=-mx-1;flip=true;}
        if(mx>=g.width) {mx=2*g.width-1-mx;flip=!flip;}
        mx=std::clamp(mx,0,g.width-1);
        if(my<0 || my>=g.height) return false; // original's exceptional edge data: force fallback if sampled
    }
    const int tx=mod(x-2,3);
    out=g.entries[(my*g.width+mx)*9+(y%3)*3+(flip?2-tx:tx)];
    if(flip) out^=0x400;
    return true;
}
// One ground capture against the commit: every cell the compositor samples (as far as the 64-column tilemap reaches) must be the
// window's; wider than that, one unwrapped strip, source cell sx (tilemap column, unwrapped) from the window's chunks as
// draw_map_window would place them. Changes s only when it matches.
bool project_ground(const SceneContext& ctx,const Ground& g,Snapshot& s) {
    const int cols=64,rows=32;
    const int extra=ctx.ring_extra>0 ? std::min(ctx.extra,ctx.ring_extra) : ctx.extra;
    const int wide_first=div8(s.scroll_x-extra),wide_last=div8(s.scroll_x+255+extra);
    const int first=div8(s.scroll_x-ctx.extra),last=div8(s.scroll_x+255+ctx.extra);
    const bool unwrapped=ctx.extra>extra;
    const int width=unwrapped ? (last-first+2)&~1 : cols;  // (even: rows of 16-bit cells stay 4-byte aligned for the upload)
    std::vector<uint16_t> out(size_t(width)*rows);
    if(!unwrapped)  // (full window, also the rows/columns off the screen: the map stays viewport independent)
        for(int y=0;y<27;++y) for(int x=2;x<62;++x) ground_entry(g,x,y,out[size_t(y)*cols+x]);
    for(int y=div8(s.scroll_y);y<=div8(s.scroll_y+191);++y) for(int x=unwrapped ? first : wide_first;x<=(unwrapped ? last : wide_last);++x) {
        const int r=mod(y,rows),c=mod(x,cols);
        const int sx=unwrapped ? x : c;  // (the narrow map: the tilemap column the compositor wraps to)
        uint16_t e=0;
        if(r>=27 || (!unwrapped && (sx<2 || sx>=62)) || !ground_entry(g,sx,r,e)) return false;
        if(x>=wide_first && x<=wide_last && e!=s.map[size_t(r)*cols+c]) return false;
        out[size_t(r)*width+(unwrapped ? x-first : c)]=e;
    }
    static const bool edge_trace=std::getenv("EOS_EDGE_TRACE")!=nullptr;  // (testing: the map's left edge as drawn, cf. Presenter::set_map_edges)
    if(edge_trace && s.source.layer==3) std::fprintf(stderr,"edge native e%d left=%d\n",s.source.engine,(2-3*g.col)*8-s.scroll_x);
    s.map=std::move(out);
    if(unwrapped) { s.unwrapped=true; s.map_cols=width; s.origin_x=first*8; }
    return true;
}
bool read9(NtrCpu* c,uint32_t p,uint16_t* out) {
    if (!ram(p,18)) return false;
    for (int i=0;i<9;++i) out[i]=ntr_rd16(c,p+2*i);
    return true;
}
}
uint32_t floor_entry_address(NtrCpu* c,uint32_t d,int x,int y,bool bazaar) { return resolve(c,d,x,y,bazaar); }
void scene_reset() { floor={}; grid={}; for(auto& engine:ground) for(auto& h:engine) h={}; }
void scene_enable(bool on) { if (enabled!=on) { scene_reset(); enabled=on; } }
void floor_begin(NtrCpu* c,uint32_t d,bool bazaar) {
    if (!enabled) return;
    floor.valid=false; floor.dungeon=d;
    if (!ram(d,0x1A246)) return;
    floor.identity=ntr_rd16(c,d+0x748);
    floor.outside_address=resolve(c,d,-1,-1,bazaar);
    if (!read9(c,floor.outside_address,floor.outside.data())) return;
    for (int y=0;y<32;++y) for(int x=0;x<56;++x) {
        const int i=y*56+x;
        floor.addresses[i]=resolve(c,d,x,y,bazaar);
        if (!read9(c,floor.addresses[i],floor.entries.data()+i*9)) return;
    }
    floor.valid=true;
}
void floor_verify(int x,int y,uint32_t src) {
    if (!enabled || !floor.valid) return;
    const auto expected=x<0 || x>=56 || y<0 || y>=32 ? floor.outside_address : floor.addresses[y*56+x];
    if (expected!=src) {
        std::fprintf(stderr,"world resolver MISMATCH %d,%d native=%08x guest=%08x\n",x,y,expected,src);
        floor.valid=false;
    }
}
void grid_begin(NtrCpu* c,uint32_t d,bool hidden) {
    if (!enabled) return;
    grid={}; grid.dungeon=d; grid.identity=ntr_rd16(c,d+0x748); grid.hidden=hidden;
    read9(c,d+0x1212C,grid.blank.data());
}
void grid_observe(NtrCpu* c,int x,int y,uint32_t set) {
    if (!enabled || x < -32 || x>=88 || y < -16 || y>=48) return;
    const int i=(y+16)*120+x+32;
    grid.known[i]=read9(c,set,grid.entries.data()+i*9);
}
// A ground map's edge periods for cfie::edge_column: per side the smallest block of 1 to kEdgeBand chunk columns whose repeat matches
// the map itself (all layers' tiles) on all but at most one row in eight, else 0 (no repeat: the banded mirror).
void edge_periods(NtrCpu* c,uint32_t mr,int layers,int out[2]) {
    out[0]=out[1]=0;
    const int width=int32_t(ntr_rd32(c,mr+8)), height=int32_t(ntr_rd32(c,mr+12));
    if(width<=0 || width>64 || height<=0 || height>64) return;
    const auto same=[&](int a,int b,int y) {
        for(int l=0;l<layers;++l) {
            const auto map=ntr_rd32(c,mr+0x24+4*l), tiles=ntr_rd32(c,mr+0x1C+4*l);
            const auto ia=ntr_rd16(c,map+2*(y*64+a)), ib=ntr_rd16(c,map+2*(y*64+b));
            if(ia!=ib) for(int t=0;t<9;++t) if(ntr_rd16(c,tiles+18*ia+2*t)!=ntr_rd16(c,tiles+18*ib+2*t)) return false;
        }
        return true;
    };
    for(int side=0;side<2;++side) for(int p=1;p<=cfie::kEdgeBand && 2*p<=width;++p) {
        int miss=0;  // (rows where the block differs from the next one inward)
        for(int y=0;y<height;++y) for(int k=0;k<p;++k) {
            const int a=side ? width-1-k : k,b=side ? a-p : a+p;
            if(!same(a,b,y)) { ++miss; break; }
        }
        if(miss*8<=height) { out[side]=p; break; }
    }
}
void ground_capture(NtrCpu* c,uint32_t mr,int layers,bool wrap,bool repeat) {
    if (!enabled) return;
    // Persistent bg_screen identities, not scroll equality. Picture strips/mode zero are excluded.
    const auto screens=ntr_rd32(c,0x023257FC);
    if (!ram(screens,4*0x1C)) return;
    const int width=ntr_rd32(c,mr+8), height=ntr_rd32(c,mr+12);
    int periods[2]={0,0};
    if(repeat && !wrap) edge_periods(c,mr,layers,periods);
    for(int l=0;l<layers;++l) for(int slot=0;slot<4;++slot) {
        const auto state=screens+slot*0x1C;
        if (ntr_rd32(c,state+0x18)!=ntr_rd32(c,mr+0x2C+4*l)) continue;
        const auto reg=ntr_rd32(c,state+0xC);
        const int engine=(reg>>12)&1, layer=int(reg-(0x04000010+engine*0x1000))/4;
        if (layer<0 || layer>3 || (reg&3)) continue;
        auto& h=ground[engine][layer];
        Ground g;
        const auto store=[&]{
            // (the same window drawn again: replace; a new one: shift the older ones down)
            if (!g.valid || !h[0].valid || h[0].col!=g.col || h[0].row!=g.row || h[0].owner!=g.owner || h[0].repeat!=g.repeat || h[0].entries!=g.entries)
                std::move_backward(h.begin(),h.end()-1,h.end());
            if (!g.valid) for(auto& o:h) o={};
            h[0]=std::move(g);
        };
        if (!(ffcc_ground_layers[engine] & (1<<layer)) || width<=0 || width>64 || height<=0 || height>64) { store(); continue; }
        const auto map=ntr_rd32(c,mr+0x24+4*l), tiles=ntr_rd32(c,mr+0x1C+4*l);
        if (!ram(map,128*height)) { store(); continue; }
        g.width=width; g.height=height; g.owner=mr; g.wrap=wrap;
        g.repeat=!wrap && repeat;
        if(g.repeat) { g.periods[0]=periods[0]; g.periods[1]=periods[1]; }
        g.col=int32_t(ntr_rd32(c,mr+0x44)); g.row=int32_t(ntr_rd32(c,mr+0x48));
        g.entries.resize(size_t(width*height*9)); g.valid=true;
        for(int y=0;y<height && g.valid;++y) for(int x=0;x<width;++x) {
            const auto p=tiles+18*ntr_rd16(c,map+2*(y*64+x));
            if (!read9(c,p,g.entries.data()+(y*width+x)*9)) { g.valid=false; break; }
        }
        store();
    }
}
bool scene_project(ntr::Runtime& rt,Snapshot& s,std::string& why) {
    SceneContext ctx;
    ctx.dungeon=rt.overlay_loaded(29); ctx.ground=rt.overlay_loaded(11); ctx.extra=rt.video().wide_extra;
    ctx.ring_extra=std::min(ctx.extra,ctx.dungeon ? cfie::kMaxDungeonExtra : cfie::kMaxWideExtra);
    if(ctx.dungeon) {
        ctx.dungeon_address=rt.peek32(0x02354138);
        if(!ram(ctx.dungeon_address,0x1A246)) { why="invalid dungeon allocation"; return false; }
        ctx.floor_identity=rt.peek16(ctx.dungeon_address+0x748);
        ctx.camera_x=int16_t(rt.peek16(ctx.dungeon_address+0x1A224));
        ctx.camera_y=int16_t(rt.peek16(ctx.dungeon_address+0x1A226));
    }
    return scene_project(ctx,s,why);
}
bool scene_project(const SceneContext& ctx,Snapshot& s,std::string& why) {
    const auto reject=[&](const char* text){why=text;return false;};
    const auto& v=s.source;
    if (v.engine<0 || v.engine>1 || v.layer<0 || v.layer>3) return reject("invalid engine/layer identity");
    const int cols=v.width/8, rows=v.height/8;
    if (cols!=64 || rows!=32) return reject("source dimensions outside floor/chunk contract");
    const bool dungeon=ctx.dungeon;
    std::vector<uint16_t> expected(s.map.size());
    std::vector<bool> covered(expected.size(),dungeon);
    if (dungeon) {
        const uint32_t d=ctx.dungeon_address;
        const bool is_grid=v.layer==2;
        if(v.engine || (v.layer!=3 && !is_grid)) return reject("unowned dungeon layer");
        if (is_grid ? (!grid.dungeon || d!=grid.dungeon || ctx.floor_identity!=grid.identity) :
            (!floor.valid || d!=floor.dungeon || ctx.floor_identity!=floor.identity))
            return reject("no current authoritative floor/grid");
        const int cx=ctx.camera_x, cy=ctx.camera_y;
        const int x0=(cx>>3)-16,y0=(cy>>3)-4;
        for(int y=y0;y<y0+rows;++y) for(int x=x0;x<x0+cols;++x) {
            const int mx=div3(x),my=div3(y),tx=x-mx*3,ty=y-my*3;
            const auto* entries=mx<0 || mx>=56 || my<0 || my>=32 ? floor.outside.data() : floor.entries.data()+(my*56+mx)*9;
            const int dst=mod(y,rows)*cols+mod(x,cols);
            if(is_grid) {
                if(grid.hidden) entries=grid.blank.data();
                else {
                    const int i=(my+16)*120+mx+32;
                    covered[dst]=mx>=-32 && mx<88 && my>=-16 && my<48 && grid.known[i];
                    entries=covered[dst] ? grid.entries.data()+i*9 : grid.blank.data();
                }
            }
            expected[dst]=entries[ty*3+tx];
        }
    } else {
        if (!ctx.ground) return reject("not a loaded ground scene");
        if (!(ffcc_ground_layers[v.engine] & (1<<v.layer))) return reject("ground picture/excluded layer");
        const auto& h=ground[v.engine][v.layer];
        if (!h[0].valid) return reject("no loaded chunk descriptors");
        for(const auto& g:h) if(g.valid && project_ground(ctx,g,s)) { why.clear(); return true; }
        return reject("descriptor/commit mismatch");
    }
    // All pixels consumed by the existing compositor, including wide margins, must match this commit (as far as the hardware map
    // reaches: past it nothing was committed).
    const int extra=ctx.ring_extra>0 ? std::min(ctx.extra,ctx.ring_extra) : ctx.extra;
    const int wide_first=div8(s.scroll_x-extra),wide_last=div8(s.scroll_x+255+extra);
    if(dungeon && ctx.extra>extra) {
        // Wider than the ring buffer: one unwrapped strip from the picture's left edge to its right, source cell sx showing world
        // column w0 + (sx - s0) (s0: the screen's left cell, w0: its world column in the ring's window). Rows stay the ring's.
        // Within the ring's reach the cells are the game's committed ones (what the original shows, also while a descriptor is
        // stale: falling back would leave the sides blank); past it, the descriptors.
        const bool is_grid=v.layer==2;
        const int x0=(ctx.camera_x>>3)-16,y0=(ctx.camera_y>>3)-4;
        const int s0=div8(s.scroll_x),w0=x0+mod(s0-x0,cols);
        const int first=div8(s.scroll_x-ctx.extra),last=div8(s.scroll_x+255+ctx.extra);
        const int width=(last-first+2)&~1;  // (even: rows of 16-bit cells stay 4-byte aligned for the upload)
        std::vector<uint16_t> wide(size_t(width)*rows);
        for(int r=0;r<rows;++r) {
            const int y=y0+mod(r-y0,rows),my=div3(y),ty=y-my*3;
            for(int j=0;j<width;++j) {
                const int x=w0+(first+j-s0),mx=div3(x),tx=x-mx*3;
                const auto* entries=mx<0 || mx>=56 || my<0 || my>=32 ? floor.outside.data() : floor.entries.data()+(my*56+mx)*9;
                if(is_grid) {
                    const int i=(my+16)*120+mx+32;
                    // (cells the game never evaluated, e.g. past the drawn columns, show no grid rather than a guess)
                    entries=!grid.hidden && mx>=-32 && mx<88 && my>=-16 && my<48 && grid.known[i] ? grid.entries.data()+i*9 : grid.blank.data();
                }
                const int sx=first+j;
                wide[size_t(r)*width+j]=sx>=wide_first && sx<=wide_last ? s.map[size_t(r)*cols+mod(sx,cols)] : entries[ty*3+tx];
            }
        }
        s.map=std::move(wide); s.unwrapped=true; s.map_cols=width; s.origin_x=first*8;
        why.clear(); return true;
    }
    for(int y=div8(s.scroll_y); y<=div8(s.scroll_y+191); ++y) for(int x=wide_first; x<=wide_last; ++x) {
        const int sx=mod(x,cols),sy=mod(y,rows);
        if(!covered[sy*cols+sx] || expected[sy*cols+sx]!=s.map[sy*cols+sx]) return reject("descriptor/commit mismatch");
    }
    s.map=std::move(expected);
    why.clear(); return true;
}
}
