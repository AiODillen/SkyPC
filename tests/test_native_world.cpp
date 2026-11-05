#include "world_fixture.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
int main() {
    ntr::BgLayerRequest request;
    request.source.texture=10; request.source.serial=7; request.source.engine=1;
    request.source.layer=3; request.source.width=512; request.source.height=256;
    ntr::BgLayerReplacement replacement{20,7,1,3,512,256};
    CHECK(ntr::valid_replacement(request,replacement));
    replacement.serial=6; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.serial=7; replacement.engine=0; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.engine=1; replacement.layer=2; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.layer=3; replacement.width=256; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.width=512; replacement.texture=10; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.texture=0; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.texture=20; replacement.encoding=static_cast<ntr::BgLayerEncoding>(99);
    CHECK(!ntr::valid_replacement(request,replacement));
    // Unwrapped (a picture wider than the hardware map): any width up to 4096, text-mode sources only, same height.
    replacement.encoding=ntr::BgLayerEncoding::SixBitRgbAlpha; replacement.unwrapped=true; replacement.width=704; replacement.origin_x=-120;
    request.source.type=-1; CHECK(!ntr::valid_replacement(request,replacement));
    request.source.type=0; CHECK(ntr::valid_replacement(request,replacement));
    request.source.type=2; CHECK(!ntr::valid_replacement(request,replacement));
    request.source.type=0; replacement.width=5000; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.width=704; replacement.height=512; CHECK(!ntr::valid_replacement(request,replacement));
    replacement.height=256; replacement.unwrapped=false; CHECK(!ntr::valid_replacement(request,replacement));
    WorldFixture f;
    eos::world::Model m;
    f.entry(32,2,0x5C03); // second screen block, tile 3, both flips, bank 5
    f.vram[0x4000+3*64+5*8+2]=7;
    f.colour(7,0x801F);
    const auto a=f.capture(m);
    CHECK(a && a->map[2*64+32]==0x5C03);
    const auto red=eos::world::pixel(*a,32*8+5,2*8+2);
    CHECK(red[0]==251 && red[1]==4 && red[2]==0 && red[3]==255); // six-bit pre-compositor colour
    CHECK(eos::world::pixel(*a,-7,-9)==eos::world::pixel(*a,505,247));
    const auto b=f.capture(m,1,2);
    CHECK(b->tiles_generation==1 && b->map_generation==1 && b->palette_generation==1);
    f.colour(7,0x3E0);
    const auto c=f.capture(m,1,3);
    CHECK(c->palette_generation==2 && c->tiles_generation==1 && c->map_generation==1);
    CHECK(eos::world::pixel(*a,261,18)==red); // old snapshot still owns its palette
    f.vram[0x4000+3*64+5*8+2]=0;
    const auto d=f.capture(m,1,4);
    CHECK(d->tiles_generation==2 && eos::world::pixel(*d,261,18)[3]==0);
    f.entry(32,2,4);
    const auto e=f.capture(m,1,5);
    CHECK(e->map_generation==2);
    f.scroll(24,48);
    const auto scrolled=f.capture(m,1,6);
    CHECK(scrolled->map_generation==2 && scrolled->tiles_generation==2 && scrolled->palette_generation==2);
    const auto epoch=f.capture(m,2,7);
    CHECK(epoch->map_generation==1 && epoch->tiles_generation==1 && epoch->palette_generation==1);

    f.view.dispcnt=1u<<30; f.view.palette_offset=49; f.entry(32,2,0x5C03); f.vram[0x4000+3*64+42]=7;
    f.ext[3*4096+5*256+7]=0x7C00;
    const auto ext=f.capture(m,2,8); CHECK(ext && eos::world::pixel(*ext,261,18)[2]==251);
    f.view.dispcnt=0; f.view.palette_offset=0; f.view.type=0; f.view.bgcnt=0x4000;
    f.vram[0x4000+3*32+21]=0x97; f.colour(5*16+7,0x1F);
    const auto four=f.capture(m,3,9); CHECK(four && eos::world::pixel(*four,261,18)[0]==251);

    f.view.scroll[6]++; CHECK(!f.capture(m)); // scanline scroll must not silently approximate
    f.scroll(0,0); f.view.scroll[0]=0x7FFFFFFF; CHECK(!f.capture(m));
    f.scroll(0,0); f.view.stable=false; CHECK(!f.capture(m));
    f.view.stable=true; f.view.type=2; CHECK(!f.capture(m));
    f.view.type=0; f.view.segments=2; CHECK(!f.capture(m));
    f.view.segments=1; f.view.bgcnt|=0x40; CHECK(!f.capture(m));
    f.view.bgcnt&=~0x40; f.view.palette_offset=17; CHECK(!f.capture(m));
    f.view.palette_offset=0;
    CHECK(!m.capture([](uint32_t,uint8_t*,size_t){return false;},[](uint32_t){return uint16_t(0);},f.view,4,10));
    f.view.tile_base=0x7F000; CHECK(f.capture(m)); // reads wrap inside the BG address space
    WorldFixture large;
    large.view.height=512; large.view.bgcnt=0xC080;
    large.entry(32,32,0x6C09);
    auto four_blocks=large.capture(m,20);
    CHECK(four_blocks && four_blocks->map[32*64+32]==0x6C09);
    large.view.width=256; large.view.bgcnt=0x8080; large.entry(0,32,0x7C08);
    auto vertical=large.capture(m,21);
    CHECK(vertical && vertical->map[32*32]==0x7C08);
    std::puts("PASS: text BG formats, flips/banks, block layout, colour/alpha, scroll, generations and fallback");
}
