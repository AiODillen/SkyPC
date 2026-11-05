#include "native_world_scene.hpp"
#include "cfie_game.hpp"
#include <vector>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
extern "C" int ffcc_ground_layers[2];
int main() {
    // Synthetic RAM and register file; no ROM or runtime execution. All resolver branches are pure reads.
    std::vector<uint8_t> bytes(0x400000);
    std::vector<uint8_t*> pages(1<<20,nullptr);
    for(unsigned i=0;i<1024;++i) pages[0x2000+i]=bytes.data()+i*4096;
    NtrCpu c{}; c.read_pages=pages.data(); c.write_pages=pages.data(); c.cycles=123;
    const uint32_t d=0x02040000,g=d+0x40C4,tile=0x02001000,entity=0x02002000,info=0x02003000;
    ntr_wr32(&c,d+0xD2E4+4*(2*56+3),tile);
    ntr_wr32(&c,0x0235433C,tile); // the out-of-bounds default is a pointer, not the struct itself
    const auto resolve=[&](bool bazaar=false){return eos::world::floor_entry_address(&c,d,3,2,bazaar);};
    ntr_wr16(&c,tile+4,17);
    CHECK(resolve()==g+0xC1E4+18*17);
    CHECK(eos::world::floor_entry_address(&c,d,-1,99,false)==resolve());
    for(unsigned terrain:{0x1000u,0x2000u,0x3000u}) {ntr_wr16(&c,tile,terrain); CHECK(resolve()==g+0xE032);}
    ntr_wr16(&c,tile,0x20); CHECK(resolve()==g+0xE020);
    ntr_wr16(&c,tile,0); ntr_wr16(&c,tile+2,4); CHECK(resolve()==g+0xE044);
    ntr_wr8(&c,d+0x1A245,1); CHECK(resolve()==g+0xC1E4+18*17);
    ntr_wr8(&c,d+0x1A245,0); ntr_wr16(&c,tile+2,0);
    ntr_wr32(&c,tile+0x10,entity); ntr_wr32(&c,entity,2); ntr_wr32(&c,entity+0xB4,info); ntr_wr8(&c,info,6);
    CHECK(resolve()==g+0xC1E4+18*17); // unrevealed trap
    ntr_wr8(&c,entity+0x20,1); CHECK(resolve()==g+0xDE04+18*6);
    ntr_wr8(&c,entity+0x20,0); ntr_wr8(&c,d+0x1A244,1); CHECK(resolve()==g+0xDE04+18*6);
    ntr_wr32(&c,entity,5); ntr_wr16(&c,g+0x14,43); CHECK(resolve()==g+0xDE04+18*43);
    ntr_wr32(&c,tile+0x10,0); ntr_wr16(&c,tile,0x200);
    CHECK(resolve()==g+0xDE04+18*43); CHECK(resolve(true)==g+0xC1E4+18*17);
    ntr_wr32(&c,tile+0x10,0xFFFFFFFF); CHECK(resolve()==0);
    CHECK(c.cycles==123);
    ntr_wr32(&c,tile+0x10,0); ntr_wr16(&c,tile,0); ntr_wr16(&c,tile+4,0);
    for(int i=0;i<56*32;++i) ntr_wr32(&c,d+0xD2E4+4*i,tile);
    for(int i=0;i<9;++i) ntr_wr16(&c,g+0xC1E4+2*i,100+i);
    eos::world::scene_enable(true);
    eos::world::floor_begin(&c,d,false);
    eos::world::Snapshot s;
    s.source.engine=0; s.source.layer=3; s.source.width=512; s.source.height=256;
    s.map.resize(64*32);
    for(int y=0;y<24;++y) for(int x=0;x<33;++x) s.map[y*64+x]=100+(y%3)*3+x%3;
    const auto committed=s;
    eos::world::SceneContext ctx{true,false,d,0,0,0,0};
    std::string reason;
    CHECK(eos::world::scene_project(ctx,s,reason));
    CHECK(s.map[0]==100 && s.map[31*64+63]!=0); // independent descriptors fill beyond committed viewport
    s=committed; s.map[2]++; CHECK(!eos::world::scene_project(ctx,s,reason));
    s=committed; ctx.floor_identity=1; CHECK(!eos::world::scene_project(ctx,s,reason));
    ctx.floor_identity=0;
    eos::world::floor_verify(3,2,0); CHECK(!eos::world::scene_project(ctx,s,reason));
    eos::world::floor_begin(&c,d,false); CHECK(eos::world::scene_project(ctx,s,reason));
    s=committed; s.source.layer=2;
    eos::world::grid_begin(&c,d); CHECK(!eos::world::scene_project(ctx,s,reason)); // unevaluated visibility is never exposed
    for(int y=0;y<8;++y) for(int x=0;x<11;++x) eos::world::grid_observe(&c,x,y,g+0xC1E4);
    CHECK(eos::world::scene_project(ctx,s,reason));
    eos::world::scene_reset(); CHECK(!eos::world::scene_project(ctx,s,reason));
    CHECK(c.cycles==123);
    // A separate ground engine/layer, loaded chunks and an asymmetric mirrored left edge.
    const uint32_t mr=0x02010000,screens=0x02020000,chunk_map=0x02030000,tiles=0x02034000,shadow=0x02038000;
    ntr_wr32(&c,0x023257FC,screens); ntr_wr32(&c,screens+0x18,shadow); ntr_wr32(&c,screens+0xC,0x0400101C);
    ntr_wr32(&c,mr+8,16); ntr_wr32(&c,mr+12,16); ntr_wr32(&c,mr+0x24,chunk_map);
    ntr_wr32(&c,mr+0x1C,tiles); ntr_wr32(&c,mr+0x2C,shadow); ntr_wr32(&c,mr+0x44,uint32_t(-1));
    for(int i=0;i<9;++i) ntr_wr16(&c,tiles+2*i,200+i);
    ffcc_ground_layers[1]=1<<3;
    eos::world::ground_capture(&c,mr,1,false);
    s={}; s.source.engine=1; s.source.layer=3; s.source.width=512; s.source.height=256; s.scroll_x=16;
    s.map.resize(64*32);
    for(int y=0;y<24;++y) for(int x=2;x<36;++x) {
        const auto entry=200+(y%3)*3+(x<5 ? 2-(x-2)%3 : (x-2)%3);
        s.map[y*64+x]=entry ^ (x<5 ? 0x400 : 0);
    }
    const auto ground_committed=s;
    ctx={false,true,0,0,0,0,0};
    CHECK(eos::world::scene_project(ctx,s,reason)); CHECK(s.map[2]==(202^0x400));
    ffcc_ground_layers[1]=0; CHECK(!eos::world::scene_project(ctx,s,reason)); // picture/excluded layer
    ffcc_ground_layers[1]=1<<3; s=ground_committed; s.source.engine=0;
    CHECK(!eos::world::scene_project(ctx,s,reason)); // engine identity must not alias
    s=ground_committed; ctx.extra=96; CHECK(!eos::world::scene_project(ctx,s,reason)); // unknown source coverage
    // Past the map's edges with repeat_edges: a repeating wall block, or the outer band alternately mirrored.
    bool m=false;
    CHECK(cfie::edge_column(-1,16,2,1,m)==1 && !m && cfie::edge_column(-2,16,2,1,m)==0 && cfie::edge_column(-3,16,2,1,m)==1);
    CHECK(cfie::edge_column(16,16,2,1,m)==15 && cfie::edge_column(17,16,2,1,m)==15 && !m && cfie::edge_column(5,16,0,0,m)==5);
    CHECK(cfie::edge_column(-1,16,0,0,m)==0 && m && cfie::edge_column(-4,16,0,0,m)==3 && m);
    CHECK(cfie::edge_column(-5,16,0,0,m)==3 && !m && cfie::edge_column(-8,16,0,0,m)==0 && !m && cfie::edge_column(-9,16,0,0,m)==0 && m);
    CHECK(cfie::edge_column(16,16,0,0,m)==15 && m && cfie::edge_column(20,16,0,0,m)==12 && !m);
    // A ground layer wider than the tilemap: one unwrapped strip, the uniform map's edge repeated (period 1, no flips).
    int periods[2]={-1,-1}; eos::world::edge_periods(&c,mr,1,periods); CHECK(periods[0]==1 && periods[1]==1);
    eos::world::ground_capture(&c,mr,1,false,true);
    s=ground_committed;
    for(int y=0;y<24;++y) for(int x=-10;x<=46;++x) s.map[y*64+((x%64)+64)%64]=uint16_t(200+(y%3)*3+((x-2)%3+3)%3);
    ctx.extra=200; ctx.ring_extra=96;
    const auto wide_committed=s;
    CHECK(eos::world::scene_project(ctx,s,reason)); CHECK(s.unwrapped && s.map_cols==82 && s.origin_x==-23*8);
    CHECK(s.map[0]==202 && s.map[81]==200+((58-2)%3) && s.map[3*82+5]==200+3*0+((-18-2)%3+3)%3);
    s=wide_committed; s.map[2]^=1; CHECK(!eos::world::scene_project(ctx,s,reason)); // still checked within the tilemap's reach
    CHECK(c.cycles==123);
    std::puts("PASS: passive floor selection, bounds, visibility, hallucination, traps, stairs/bazaar and invalid pointers");
}
