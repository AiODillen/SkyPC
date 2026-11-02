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
    CHECK(assemble(f));f.emitted=f.verified=true;return f;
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
    CHECK(!pixels(read,0x80000010,0,Attributes{0x2000,0,0},8,8,rgba,why));
    CHECK(!pixels(read,16,0,Attributes{0x800,0,0},8,8,rgba,why));
    CHECK(!pixels(read,16,0,Attributes{0x1000,0,0},8,8,rgba,why));
    CHECK(!pixels(read,16,0,a,65,8,rgba,why));
    CHECK(!pixels(read,16|(3<<20),1,Attributes{0,0,1023},64,64,rgba,why));
    ntr::SpriteLayerRequest q;q.texture=1;q.serial=123;q.engine=0;q.sprites.resize(2);
    ntr::SpriteLayerReplacement r{2,123,0,{{0,-400,0},{1,500,40}}};CHECK(ntr::valid_replacement(q,r));
    r.serial=122;CHECK(!ntr::valid_replacement(q,r));r.serial=123;r.positions[1].index=0;CHECK(!ntr::valid_replacement(q,r));
    r.positions[1].index=2;CHECK(!ntr::valid_replacement(q,r));
    std::cout<<"native sprite groups, coordinates, commits, palettes and source validation PASS\n";
}
