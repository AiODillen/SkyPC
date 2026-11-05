#include "native_sprites.hpp"
#include <algorithm>
#include <map>

namespace eos::sprites {
namespace {
bool ram(uint32_t p,size_t n){return p>=0x02000000 && uint64_t(p)+n<=0x02400000;}
bool data(const Read& read,uint32_t p,uint8_t* out,size_t n){return ram(p,n) && read(p,out,n);}
bool word(const Read& read,uint32_t p,uint32_t& out) {
    uint8_t b[4];if(!data(read,p,b,4))return false;out=uint32_t(b[0])|uint32_t(b[1])<<8|uint32_t(b[2])<<16|uint32_t(b[3])<<24;return true;
}
uint32_t value(const std::array<uint8_t,124>& a,unsigned off){return uint32_t(a[off])|uint32_t(a[off+1])<<8|uint32_t(a[off+2])<<16|uint32_t(a[off+3])<<24;}
bool assembly(const Read& read,uint32_t p,std::vector<uint8_t>& out,size_t budget) {
    out.clear();budget=std::min(budget,size_t(131072));
    if(p%4)return false;
    for(unsigned i=0;i<1024;++i) {
        uint32_t src=0,count=0;
        if(!word(read,p+i*12,src) || !word(read,p+i*12+4,count))return false;
        if(!count)return true;
        if(count%4 || count>budget-out.size())return false;
        const auto old=out.size();out.resize(old+count,0);
        if(src && (src%4 || !data(read,src,out.data()+old,count)))return false;
    }
    return false;
}
}
bool capture_wan(Group& g,const Read& read,size_t budget) {
    g.wan_images.clear();g.wan_base_tiles.clear();g.wan_palette.clear();g.owned_bytes=0;
    const auto fail=[&](const char* reason){g.wan_images.clear();g.wan_base_tiles.clear();g.wan_palette.clear();g.owned_bytes=0;g.wan_reason=reason;return false;};
    if(g.wan_type>2)return fail("non-2D WAN");
    if(!g.selected_complete || !g.image_count || g.image_count>4096 || budget<1024)return fail("unobserved WAN image bounds");
    budget=std::min(budget,size_t(512*1024));
    const auto table=value(g.animation,0x58),pal=value(g.animation,0x5c);
    uint32_t selected_table=0,selected_palette=0;uint8_t image[16];
    if(!data(read,g.image_header,image,16) || !word(read,g.image_header,selected_table) || !word(read,g.image_header+4,selected_palette) ||
       selected_table!=table || selected_palette!=pal || (image[14]|unsigned(image[15])<<8)!=g.image_count)return fail("WAN header/control identity changed");
    uint8_t pi[16];if(!data(read,pal,pi,16))return fail("WAN palette header");
    g.palette_custom=pi[10];
    const unsigned mode=pi[4]|unsigned(pi[5])<<8,count=pi[6]|unsigned(pi[7])<<8;
    if(mode || !count || count>256 || count%16)return fail("WAN palette mode/bounds");
    uint32_t palette=uint32_t(pi[0])|uint32_t(pi[1])<<8|uint32_t(pi[2])<<16|uint32_t(pi[3])<<24;
    g.wan_palette.resize(count*4);
    if(!data(read,palette,g.wan_palette.data(),g.wan_palette.size()))return fail("WAN palette bytes");
    g.owned_bytes=g.wan_palette.size();
    std::map<unsigned,std::vector<uint8_t>> decoded;int selected=-1;uint16_t base=0;
    for(const auto& f:g.fragments) {
        const int index=int16_t(f.wan[0]);if(index>=0){selected=index;base=f.tile;}
        if(selected<0 || selected>=g.image_count)return fail("WAN assembly index");
        if(!decoded.count(selected)) {
            uint32_t p=0;if(!word(read,table+unsigned(selected)*4,p))return fail("WAN assembly table");
            std::vector<uint8_t> bytes;
            if(!assembly(read,p,bytes,budget-g.owned_bytes) || bytes.empty())return fail("WAN byte assembly bounds");
            g.owned_bytes+=bytes.size();decoded[selected]=std::move(bytes);
        }
        // Own one image per fragment. Budget includes copies used by repeated image references.
        const auto& bytes=decoded[selected];
        if(bytes.size()>budget-g.owned_bytes)return fail("WAN group memory bound");
        g.wan_images.push_back(bytes);g.wan_base_tiles.push_back(base);g.owned_bytes+=bytes.size();
    }
    g.wan_reason.clear();return true;
}
bool wan_pixels(const Group& g,unsigned fi,uint32_t dc,const std::array<uint8_t,512>& palette,int width,int height,std::vector<uint8_t>& rgba,std::string& why,
                const std::vector<uint8_t>* ext) {
    const auto fail=[&](const char* reason){why=reason;rgba.clear();return false;};
    if(fi>=g.fragments.size() || fi>=g.wan_images.size() || fi>=g.wan_base_tiles.size() || width<8 || width>64 || height<8 || height>64 || width%8 || height%8)return fail("WAN fragment bounds");
    const auto& f=g.fragments[fi];const auto& a=f.attributes;const auto& image=g.wan_images[fi];
    if(((a[0]>>8)&3)==2)return fail("WAN disabled OBJ");
    if(!(dc&16) || (a[0]&0x1000) || ((a[0]>>10)&3)>=2 || (a[0]>>14)==3)return fail("WAN format needs original source");
    // 8bpp (dungeon monsters): the index is the colour in the 256-colour OBJ palette, or with extended palettes (DISPCNT bit 31) in
    // extended palette `bank`; the committed colours are used as they are. 4bpp: the bank's colours must be the WAN's own.
    const bool eight=a[0]&0x2000,extended=eight && (dc&0x80000000);
    if(extended && (!ext || ext->size()!=16*256*2))return fail("WAN extended OBJ palette unavailable");
    // Palette modifications/tints not proven against owned ROM colours keep the original group.
    const unsigned bank=eight?0:a[2]>>12,source_bank=f.wan[4]>>12;
    if(!eight && (source_bank*64+64>g.wan_palette.size() || (f.parameters[5]&255)))return fail("WAN palette selection");
    for(unsigned i=1;i<16 && !eight;++i) {
        const auto* p=&g.wan_palette[source_bank*64+i*4];
        const uint16_t expected=(p[0]>>3)|uint16_t(p[1]>>3)<<5|uint16_t(p[2]>>3)<<10;
        const uint16_t actual=palette[(bank*16+i)*2]|uint16_t(palette[(bank*16+i)*2+1])<<8;
        if((actual&0x7fff)!=expected)return fail("WAN palette pending/modified");
    }
    const unsigned unit=1u<<(5+((dc>>20)&3));
    // (8bpp OBJs are uploaded from 4bpp WAN data: VRAM holds twice the bytes, so the WAN offset is half the VRAM one)
    const unsigned offset=((unsigned(f.tile)-g.wan_base_tiles[fi])&1023)*unit/(eight?2:1);
    rgba.resize(width*height*4);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const unsigned p=offset+(y/8)*(width/8)*32+(x/8)*32+(y%8)*4+(x%8)/2;
        if(p>=image.size())return fail("WAN fragment assembly coverage");
        const unsigned nibble=(image[p]>>((x&1)*4))&15;
        // (8bpp: the WAN fragment's palette row selects the 16 colours within the 256: row * 16 + nibble, 0 transparent)
        const unsigned index=eight && nibble ? source_bank*16+nibble : nibble;
        const unsigned pi=bank*16+index;
        const uint16_t c=extended ? (*ext)[((a[2]>>12)*256+index)*2]|uint16_t((*ext)[((a[2]>>12)*256+index)*2+1])<<8 : palette[pi*2]|uint16_t(palette[pi*2+1])<<8;
        const unsigned rgb[3]={(c&31)*2u,((c>>5)&31)*2u+(c>>15),((c>>10)&31)*2u};
        auto* dst=&rgba[(y*width+x)*4];for(unsigned k=0;k<3;++k)dst[k]=uint8_t((rgb[k]*255+31)/63);dst[3]=index?255:0;
    }
    why.clear();return true;
}
}
