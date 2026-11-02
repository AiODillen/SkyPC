#pragma once
#include "native_world_model.hpp"
#include <cstring>

struct WorldFixture {
    std::vector<uint8_t> vram = std::vector<uint8_t>(0x80000);
    std::array<uint8_t,512> palette{};
    std::array<uint16_t,16384> ext{};
    ntr::BgLayerView view;
    WorldFixture() {
        view.enabled=view.complete=view.stable=true; view.rows=192; view.segments=1;
        view.engine=0; view.layer=3; view.width=512; view.height=256; view.type=1;
        view.tile_base=0x4000; view.map_base=0; view.bgcnt=0x4080;
        scroll(-7,-9);
        for(unsigned i=0;i<256;++i) colour(i,uint16_t((i&31)|((i*3&31)<<5)|((i*7&31)<<10)|((i&1)<<15)));
        for(unsigned i=0;i<ext.size();++i) ext[i]=uint16_t(i*17);
        for(int t=0;t<1024;++t) for(int p=0;p<64;++p) vram[0x4000+t*64+p]=uint8_t(t+p);
        for(int y=0;y<32;++y) for(int x=0;x<64;++x) entry(x,y,uint16_t(((y*64+x)&1023)|((x%4)<<10)|((y%16)<<12)));
    }
    void scroll(int x,int y) { for(int i=0;i<192;++i) { view.scroll[2*i]=x; view.scroll[2*i+1]=y+i; } }
    void colour(unsigned i,uint16_t c) { palette[2*i]=uint8_t(c); palette[2*i+1]=uint8_t(c>>8); }
    void entry(int x,int y,uint16_t e) {
        const int p=((y/32)*(view.width/256)+x/32)*2048+((y%32)*32+x%32)*2;
        vram[p]=uint8_t(e); vram[p+1]=uint8_t(e>>8);
    }
    bool read(uint32_t address,uint8_t* out,size_t n) const {
        if(address>=0x06000000 && uint64_t(address-0x06000000)+n<=vram.size()) { std::memcpy(out,vram.data()+address-0x06000000,n); return true; }
        if(address>=0x05000000 && uint64_t(address-0x05000000)+n<=palette.size()) { std::memcpy(out,palette.data()+address-0x05000000,n); return true; }
        return false;
    }
    std::shared_ptr<const eos::world::Snapshot> capture(eos::world::Model& m,uint64_t epoch=1,uint64_t frame=1) {
        return m.capture([&](uint32_t a,uint8_t* p,size_t n){return read(a,p,n);},[&](uint32_t p){return ext[p/2];},view,epoch,frame);
    }
};
