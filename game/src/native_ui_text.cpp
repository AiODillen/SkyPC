#include "native_ui_text.hpp"
#include <algorithm>

namespace eos::native_ui {
bool stack_colour(const Read& read,uint32_t stack,uint8_t& colour) {
    if((stack&3) || !((stack>=0x02000000 && stack<=0x023FFFFC) || (stack>=0x027E0000 && stack<=0x027E3FFC)))return false;
    uint8_t bytes[4]{};if(!read(stack,bytes,4))return false;colour=bytes[0];return true;
}
namespace {
struct Memory {
    const Read& read;bool ok=true;
    uint32_t get(uint32_t a,size_t n=4) {
        uint8_t b[4]{};
        if (n>4 || a<0x02000000 || a>0x02400000-n || !read(a,b,n)) {ok=false;return 0;}
        uint32_t v=0;for(size_t i=0;i<n;++i)v|=uint32_t(b[i])<<(8*i);return v;
    }
};
}
std::array<uint8_t,144> GlyphAsset::coverage() const {
    std::array<uint8_t,144> out{};
    for(int y=0;y<height && y<12;++y) {
        const uint16_t row=uint16_t(record[4+2*y] | record[5+2*y]<<8);
        for(int x=0;x<12;++x) out[y*12+x]=(row&(1u<<x)) ? 255 : 0;
    }
    return out;
}
std::shared_ptr<const GlyphAsset> GlyphAtlas::lookup(const Read& read,uint32_t requested) {
    Memory m{read};
    constexpr uint32_t state=0x020B0620, tables=0x022A8394;
    const uint32_t mode=m.get(state+4), shadow=m.get(state,1);
    if (!m.ok || mode>1 || requested>65535) return {};
    const uint32_t height=m.get(tables+16+mode*4), base=m.get(tables+mode*4);
    const uint32_t count_ptr=m.get(tables+8+mode*4), count=m.get(count_ptr);
    if (!m.ok || !count || count>65536 || base<0x02000000 || base>0x02400000-count*28) return {};
    uint32_t ptr=0;
    if (requested==0x82BD) ptr=0x0209B09C;
    else if (requested>=0xF800 && requested<0xFFFF) {
        // This indexing path is deliberately separate from the dictionary lookup in EU sub_02025C7C.
        if ((requested&255)<32) return {};
        const uint32_t index=((requested>>8)-0xF8)*224+(requested&255)-32;
        if (index>=count) return {};
        ptr=base+index*28;
    } else {
        uint32_t lo=0,hi=count;
        while(lo<hi) {const uint32_t mid=lo+(hi-lo)/2;if(m.get(base+mid*28,2)<requested)lo=mid+1;else hi=mid;}
        ptr=lo<count && m.get(base+lo*28,2)==requested ? base+lo*28 : 0x0209B080;
    }
    if (!m.ok || height<1 || height>12 || ptr<0x02000000 || ptr>0x02400000-28) return {};
    std::array<uint8_t,31> key{};
    if (!read(ptr,key.data(),28) || key[2]>12) return {};
    key[28]=uint8_t(mode);key[29]=uint8_t(height);key[30]=shadow && (key[3]&2);
    if (auto it=assets_.find(key);it!=assets_.end()) return it->second;
    if (assets_.size()>=4096) return {}; // Malformed/changing guest fonts cannot create an unbounded cache.
    auto asset=std::make_shared<GlyphAsset>();
    std::copy_n(key.begin(),28,asset->record.begin());asset->mode=key[28];asset->height=key[29];asset->shadow=key[30];
    assets_[key]=asset;return asset;
}
std::shared_ptr<const IconAsset> IconAtlas::lookup(const Read& read,uint32_t index) {
    Memory m{read};
    const uint32_t base=m.get(0x020B0620+8);
    if(!m.ok || base<0x02000000 || base>0x02400000-4)return {};
    // The first record's signed offset bounds the four-byte directory in the loaded mark/staff font.
    const uint32_t first=m.get(base+2,2);
    if(!m.ok || first<4 || first>=0x8000 || first%4 || index>=first/4)return {};
    const uint32_t entry=base+index*4;
    const uint32_t width=m.get(entry,1),height=m.get(entry+1,1),offset=m.get(entry+2,2);
    if(!m.ok || !width || width>64 || !height || height>64 || offset<first || offset>=0x8000
        || base>0x02400000-offset || base+offset>0x02400000-width*height)return {};
    std::vector<uint8_t> key(2+width*height);key[0]=uint8_t(width);key[1]=uint8_t(height);
    if(!read(base+offset,key.data()+2,width*height))return {};
    if(auto it=assets_.find(key);it!=assets_.end())return it->second;
    if(assets_.size()>=512)return {};
    auto asset=std::make_shared<IconAsset>();asset->width=key[0];asset->height=key[1];
    asset->pixels.assign(key.begin()+2,key.end());assets_[key]=asset;return asset;
}
}
