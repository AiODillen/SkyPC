#include "native_ui_text.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if(!(x)) {std::cerr<<__LINE__<<": "<<#x<<'\n';std::abort();} } while(0)
using namespace eos::native_ui;
int main() {
    std::vector<uint8_t> ram(0x400000);
    auto put=[&](uint32_t a,uint32_t v,int n=4){for(int i=0;i<n;++i)ram.at(a-0x02000000+i)=uint8_t(v>>(8*i));};
    Read read=[&](uint32_t a,uint8_t* p,size_t n){if(n>ram.size()||a<0x02000000||a>0x02400000-n)return false;
        std::copy_n(ram.data()+a-0x02000000,n,p);return true;};
    constexpr uint32_t state=0x020B0620,table=0x022A8394,base=0x02100000,count=0x02110000;
    put(state,1,1);put(table,base);put(table+4,base);put(table+8,count);put(table+12,count);
    put(count,2);put(table+16,11);put(table+20,8);
    auto record=[&](uint32_t p,int code,int width){put(p,code,2);put(p+2,width,1);put(p+3,2,1);
        for(int y=0;y<12;++y)put(p+4+2*y,1u<<(y%12),2);};
    record(base,65,6);record(base+28,233,8);record(0x0209B080,63,5);record(0x0209B09C,0x82BD,9);
    GlyphAtlas atlas;auto a=atlas.lookup(read,65);CHECK(a && a->advance()==6 && a->height==11 && a->shadow);
    auto coverage=a->coverage();CHECK(coverage[0]==255 && !coverage[1] && coverage[10*12+10]==255 && !coverage[11*12+11]);
    CHECK(atlas.lookup(read,65)==a);CHECK(atlas.lookup(read,233)->code()==233);
    CHECK(atlas.lookup(read,0x1234)->code()==63);CHECK(atlas.lookup(read,0x82BD)->advance()==9);
    CHECK(atlas.lookup(read,0xF820)==a);CHECK(!atlas.lookup(read,0xF81F));CHECK(!atlas.lookup(read,0xF900));
    put(state+4,1);auto small=atlas.lookup(read,65);CHECK(small && small!=a && small->height==8);
    put(state+4,2);CHECK(!atlas.lookup(read,65));put(state+4,0);
    put(base+4,3,2);auto modified=atlas.lookup(read,65);CHECK(modified && modified!=a && a->coverage()==coverage);
    put(base+2,255,1);CHECK(!atlas.lookup(read,65));put(base+2,6,1);
    put(count,0xFFFFFFFF);CHECK(!atlas.lookup(read,65));put(count,2);
    put(table,0x023FFFF0);CHECK(!atlas.lookup(read,65));put(table,base);
    Read fail=[&](uint32_t p,uint8_t* b,size_t n){return p==base ? false : read(p,b,n);};CHECK(!atlas.lookup(fail,65));
    atlas.reset();CHECK(a->coverage()==coverage && atlas.lookup(read,65)!=a);
    CHECK(!atlas.lookup(read,0x10000));
    // Indexed palette bitmap directory: width, height, signed data offset. Zero bytes are actual writes.
    constexpr uint32_t bitmap=0x02120000;put(state+8,bitmap);
    put(bitmap,3,1);put(bitmap+1,2,1);put(bitmap+2,8,2);
    put(bitmap+4,2,1);put(bitmap+5,2,1);put(bitmap+6,14,2);
    for(int k=0;k<10;++k)put(bitmap+8+k,k,1);
    IconAtlas icons;auto icon=icons.lookup(read,0);CHECK(icon && icon->width==3 && icon->height==2);
    CHECK(icon->pixels==std::vector<uint8_t>({0,1,2,3,4,5}));CHECK(icons.lookup(read,0)==icon);
    CHECK(icons.lookup(read,1)->pixels==std::vector<uint8_t>({6,7,8,9}));CHECK(!icons.lookup(read,2));
    put(bitmap+8,22,1);auto changed_icon=icons.lookup(read,0);CHECK(changed_icon!=icon && icon->pixels[0]==0);
    put(bitmap+6,0xFFFF,2);CHECK(!icons.lookup(read,1));put(bitmap+6,14,2);
    put(bitmap,65,1);CHECK(!icons.lookup(read,0));put(bitmap,3,1);
    put(state+8,0x023FFFFC);CHECK(!icons.lookup(read,0));put(state+8,bitmap);
    icons.reset();CHECK(icon->pixels[0]==0 && icons.lookup(read,0)!=changed_icon);
    uint8_t colour=0;int calls=0;
    Read argument=[&](uint32_t a,uint8_t* p,size_t n){++calls;CHECK(n==4);p[0]=a==0x027E2004 ? 25 : 23;return true;};
    CHECK(stack_colour(argument,0x027E2004,colour) && colour==25);
    CHECK(stack_colour(argument,0x023FFF00,colour) && colour==23);
    const int before=calls;
    for(auto invalid : {0x027DFFFCu,0x027E4000u,0x023FFFFEu,0xFFFFFFFFu,0x06000000u})CHECK(!stack_colour(argument,invalid,colour));
    CHECK(calls==before);CHECK(!stack_colour([](uint32_t,uint8_t*,size_t){return false;},0x027E2004,colour));
    std::cout<<"ROM-loaded glyph metrics, bits, accents, modes, fallback, cache copies and bounds passed\n";
}
