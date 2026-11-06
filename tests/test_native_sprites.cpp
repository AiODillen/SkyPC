#include "native_sprites.hpp"
#include "ntr/sprite_layer.hpp"
#include <cstdlib>
#include <iostream>
#include <map>
#define CHECK(x) do { if(!(x)){std::cerr<<__LINE__<<": " #x "\n";std::exit(1);} }while(0)
using namespace eos::sprites;
static Fragment fragment(int x,int y,bool last=true) {
    Fragment f;f.source=0x02010000;f.wan={0,0,uint16_t(512),uint16_t(256|(last?0x800:0)),0x3000};
    f.parameters={uint16_t(x),uint16_t(y),0,100,2,1,0,0};f.tile=7;f.tile_observed=true;
    CHECK(assemble(f));f.emitted=f.verified=f.completed=true;f.order=1;return f;
}
int main() {
    auto f=fragment(400,60);CHECK(f.x==400 && f.y==60 && (f.attributes[1]&511)==400);
    CHECK((f.attributes[2]&1023)==7 && (f.attributes[2]>>12)==6);
    auto left=fragment(-350,-20);CHECK(left.x==-350 && left.y==-20 && (left.attributes[1]&511)==162);
    left.adjusted=true;left.adjustment={0xffff,0xffff,0xffff,0x400,0x1000,0x800};CHECK(assemble(left));
    CHECK((left.attributes[0]&0xc00)==0x400 && (left.attributes[1]&0x1000) && (left.attributes[2]&0x800));
    left.wan[1]=0xff00;left.parameters[3]=0;CHECK(assemble(left) && left.depth==0);
    left.wan[1]=0x7f00;left.parameters[3]=319;CHECK(assemble(left) && left.depth==319);
    Journal j;std::array<uint8_t,124> animation{};
    const auto id=j.begin(0x02001000,animation,f.source);auto* g=j.group(id);
    auto first=fragment(100,60,false),second=fragment(116,60);second.source=first.source+10;
    g->fragments={first,second};j.end(id);CHECK(g->complete);
    j.object(1,0,Reference{id,0,first.attributes},first.attributes);
    j.object(1,1,Reference{id,1,second.attributes},second.attributes);
    j.grouping(1);j.grouped(1,1,0,second.attributes);j.grouped(1,0,1,first.attributes);
    j.commit(1,0,{second.attributes,first.attributes});std::array<Attributes,256> hardware{};
    hardware[0]=second.attributes;hardware[1]=first.attributes;CHECK(j.owned(hardware).size()==2);
    hardware[1][2]^=1;CHECK(j.owned(hardware).empty());hardware[1]=first.attributes;
    j.commit(1,0,{second.attributes,{}});CHECK(j.owned(hardware).empty());
    j.grouping(1);j.grouped(1,0,0,first.attributes);j.grouped(1,0,1,first.attributes);
    j.commit(1,0,{first.attributes,first.attributes});hardware[0]=hardware[1]=first.attributes;CHECK(j.owned(hardware).empty());
    g->fragments[1].emitted=false;j.end(id);CHECK(!g->complete);
    j.reset();CHECK(j.owned(hardware).empty() && j.groups().empty());
    // Tile addresses, non-zero palette banks, index-zero transparency and one/two-dimensional mapping.
    std::map<uint32_t,uint8_t> ram;
    auto read=[&](uint32_t p,uint8_t* dst,size_t n){for(size_t i=0;i<n;++i)dst[i]=ram[p+uint32_t(i)];return true;};
    Attributes a{0,0,0x2001};ram[0x06400020]=0x01;ram[0x05000242]=0x1f;
    std::vector<uint8_t> rgba;std::string why;
    CHECK(pixels(read,16,0,a,8,8,rgba,why));CHECK(rgba.size()==256 && (rgba[0]>>2)==62 && rgba[3]==255 && rgba[7]==0);
    const auto ordinary=rgba;
    CHECK(pixels(read,16,0,Attributes{0x500,0x3000,0x2001},8,8,rgba,why) && rgba==ordinary); // affine/semitransparent: compositor owns transforms/blend
    ram[0x06400420]=0x01;CHECK(pixels(read,0,0,a,8,16,rgba,why));CHECK(rgba[(8*8)*4+3]==255);
    // Extended OBJ slot 3, index 1; absent or truncated committed palettes must retain the original.
    std::vector<uint8_t> extended(16*512);extended[3*512+2]=0x1f;
    CHECK(pixels(read,0x80000010,0,Attributes{0x2000,0,0x3001},8,8,rgba,why,&extended));
    CHECK((rgba[0]>>2)==62 && rgba[3]==255 && rgba[7]==0);
    CHECK(!pixels(read,0x80000010,0,Attributes{0x2000,0,0x3001},8,8,rgba,why));
    extended.resize(512);
    CHECK(!pixels(read,0x80000010,0,Attributes{0x2000,0,0x3001},8,8,rgba,why,&extended));
    CHECK(!pixels(read,16,0,Attributes{0x800,0,0},8,8,rgba,why));
    CHECK(!pixels(read,16,0,Attributes{0x1000,0,0},8,8,rgba,why));
    CHECK(!pixels(read,16,0,a,65,8,rgba,why));
    CHECK(!pixels(read,16|(3<<20),1,Attributes{0,0,1023},64,64,rgba,why));
    // Own a selected WAN byte-assembly including zero runs and reused image references.
    const auto put32=[&](uint32_t p,uint32_t v){for(unsigned i=0;i<4;++i)ram[p+i]=uint8_t(v>>(i*8));};
    Group wan;wan.selected_complete=true;wan.wan_type=1;wan.image_count=1;
    const auto control32=[&](unsigned off,uint32_t v){for(unsigned i=0;i<4;++i)wan.animation[off+i]=uint8_t(v>>(i*8));};
    control32(0x58,0x02001200);control32(0x5c,0x02001000);
    wan.image_header=0x02001500;put32(wan.image_header,0x02001200);put32(wan.image_header+4,0x02001000);ram[wan.image_header+14]=1;
    put32(0x02001000,0x02001100);ram[0x02001006]=16;ram[0x0200100a]=0xff;
    put32(0x02001200,0x02001300);put32(0x02001300,0x02001400);put32(0x02001304,32);put32(0x02001310,32);
    for(unsigned i=0;i<32;++i)ram[0x02001400+i]=0x21;
    std::array<uint8_t,512> pal{};
    for(unsigned i=0;i<16;++i){ram[0x02001100+i*4]=uint8_t(i*17);pal[(32+i)*2]=uint8_t((i*17)>>3);}
    auto wf=fragment(10,20,false);wf.tile=0;wf.parameters[2]=0;wf.parameters[5]=0;wf.wan[4]=0;wf.attributes={0,0,0x2000};
    auto wf2=wf;wf2.source+=10;wf2.wan[0]=0xffff;wf2.wan[3]|=0x800;wf2.tile=1;wf2.attributes[2]|=1;wf2.order=2;
    wan.fragments={wf,wf2};CHECK(capture_wan(wan,read,1024));CHECK(wan.wan_images.size()==2 && wan.wan_images[0].size()==64);
    CHECK(wan_pixels(wan,0,16,pal,8,8,rgba,why));CHECK(rgba[3]==255 && rgba[0]<rgba[4]);
    CHECK(wan_pixels(wan,1,16,pal,8,8,rgba,why));CHECK(rgba[3]==0);
    pal[66]^=1;CHECK(!wan_pixels(wan,0,16,pal,8,8,rgba,why));pal[66]^=1;
    CHECK(!wan_pixels(wan,0,0,pal,8,8,rgba,why));
    // Dungeon interleave: WAN row 1 selects indices 17/18 within committed extended slot 2.
    extended.assign(16*512,0);extended[2*512+17*2]=0x1f;extended[2*512+18*2+1]=0x7c;
    auto eight=wan;eight.fragments[0].attributes[0]|=0x2000;eight.fragments[0].wan[4]=0x1000;
    CHECK(wan_pixels(eight,0,0x80000010,pal,8,8,rgba,why,&extended));
    CHECK((rgba[0]>>2)==62 && rgba[3]==255 && (rgba[6]>>2)==62 && rgba[7]==255);
    CHECK(!wan_pixels(eight,0,0x80000010,pal,8,8,rgba,why));
    // Zero nibble stays transparent even when the palette row is nonzero.
    eight.wan_images[0][0]=0x20;
    CHECK(wan_pixels(eight,0,0x80000010,pal,8,8,rgba,why,&extended) && rgba[3]==0 && rgba[7]==255);
    auto invalid=wan;invalid.fragments[0].wan[0]=1;CHECK(!capture_wan(invalid,read,1024));
    invalid=wan;invalid.fragments[0].wan[0]=0xffff;CHECK(!capture_wan(invalid,read,1024));
    put32(0x02001304,131076);CHECK(!capture_wan(wan,read,1024));put32(0x02001304,32);
    CHECK(!capture_wan(wan,read,128));
    // Culled fragments survive the same verified hardware batch without an OAM slot.
    Journal independent;const auto gid=independent.begin(0x02001000,animation,wf.source);
    auto* selected=independent.group(gid);selected->info=1;wf.attributes={0,0,0x2000};wf2.emitted=wf2.verified=false;wf2.result=-2;
    selected->fragments={wf,wf2};independent.end(gid);CHECK(selected->selected_complete && !selected->complete);
    independent.object(1,0,Reference{gid,0,wf.attributes},wf.attributes,200,1);independent.grouping(1);independent.grouped(1,0,0,wf.attributes);
    std::vector<Attributes> batch(128,Attributes{0x200,0,0});batch[0]=wf.attributes;independent.commit(1,0,batch);
    hardware={};std::copy(batch.begin(),batch.end(),hardware.begin());CHECK(independent.selected(0,hardware).size()==1);
    CHECK(independent.ordered(0,hardware).size()==1 && independent.ordered(0,hardware)[0].depth==200);
    independent.collect();CHECK(independent.group(gid));hardware[1][2]=1;CHECK(independent.selected(0,hardware).empty());
    ntr::SpriteLayerRequest q;q.texture=1;q.serial=123;q.engine=0;q.sprites.resize(2);
    ntr::SpriteLayerReplacement r{2,123,0,{{0,-400,0},{1,500,40}},{},{}};CHECK(ntr::valid_replacement(q,r));
    r.serial=122;CHECK(!ntr::valid_replacement(q,r));r.serial=123;r.positions[1].index=0;CHECK(!ntr::valid_replacement(q,r));
    r.positions[1].index=2;CHECK(!ntr::valid_replacement(q,r));
    r={0,123,0,{},{0},[](){}};CHECK(ntr::valid_replacement(q,r));r.suppress={0,0};CHECK(!ntr::valid_replacement(q,r));
    std::cout<<"native sprite groups, coordinates, commits, palettes and source validation PASS\n";
}
