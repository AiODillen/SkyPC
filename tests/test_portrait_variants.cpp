// Invented KAO/PX bytes only: signed boundaries, interleaved expressions, lookup order and cache identity.
#include "portrait_table.hpp"
#include <array>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <set>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " << #x << '\n'; std::abort(); } } while (0)
namespace {
void put(std::vector<uint8_t>& b, size_t at, uint32_t n, int bytes=4) {
    for (int i=0; i<bytes; ++i) b.at(at+i)=uint8_t(n>>(8*i));
}
std::vector<uint8_t> asset(int colour) {
    std::vector<uint8_t> b(48+18);
    for (int i=0; i<16; ++i) { b[3*i]=uint8_t(i*colour); b[3*i+1]=uint8_t(i*3); b[3*i+2]=uint8_t(i*7); }
    const std::array<uint8_t,5> magic{'A','T','4','P','X'};
    std::copy(magic.begin(),magic.end(),b.begin()+48);
    // All literal commands; distinct horizontal nibbles and distinct tiles make mirroring observable.
    for (int k=0; k<800; k+=8) {
        b.push_back(255);
        for (int j=0; j<8; ++j) b.push_back(uint8_t(((k+j)%15+1)<<4 | (k+j)%15));
    }
    put(b,48+5,uint32_t(b.size()-48),2); put(b,48+16,800,2);
    return b;
}
std::vector<uint8_t> kao() {
    constexpr int entries=604*40;
    std::vector<uint8_t> b(entries*4);
    for (int i=40; i<entries; ++i) {
        const bool present=i==40 || i==42 || i==43 || i==48 || i==601*40;
        put(b,i*4,present ? uint32_t(b.size()) : 0u-uint32_t(b.size()));
        if (present) { const auto a=asset(i%9+1); b.insert(b.end(),a.begin(),a.end()); }
    }
    return b;
}
}
int main() {
    eos::PortraitTable t; auto bytes=kao(); CHECK(t.load_kao(bytes));
    const auto normal=t.resolve(1,0,false,false), mirrored=t.resolve(1,0,true,false);
    CHECK(normal && mirrored && !normal->asset_flip && !normal->hardware_flip);
    CHECK(!mirrored->asset_flip && mirrored->hardware_flip);
    const auto* a=t.rgba(*normal); const auto* b=t.rgba(*mirrored); CHECK(a && b && *a!=*b);
    for (int y=0;y<40;++y) for (int x=0;x<40;++x) for (int c=0;c<4;++c)
        CHECK((*a)[(y*40+x)*4+c]==(*b)[(y*40+39-x)*4+c]);
    auto flip=t.resolve(1,1,true,false);CHECK(flip && flip->asset_flip && !flip->hardware_flip);
    CHECK(t.rgba(*flip) && *t.rgba(*flip)!=*t.rgba(*t.resolve(1,1,false,false)));
    CHECK(t.rgba(*normal)==a && t.rgba(1)==a); // separate stable cached variants; legacy team cards
    CHECK(!t.resolve(1,2,false,false)); CHECK(t.resolve(1,2,false,true)==normal);
    // Species inheritance precedes default emotion; does not stop at 600 once more variants exist.
    auto inherited=t.resolve(1201,4,true,true); CHECK(inherited && inherited->species==1 && inherited->expression==4);
    auto defaulted=t.resolve(1201,2,false,true); CHECK(defaulted && defaulted->species==601 && defaulted->expression==0);
    for (int n : {INT_MIN,-1,0,32768,INT_MAX}) CHECK(!t.resolve(n,0,false,true) && !t.rgba(n));
    for (int n : {INT_MIN,-1,20,INT_MAX}) CHECK(!t.resolve(1,n,true,true));
    std::set<uint32_t> ids;
    for (int species : {1,601,32767}) for(int emotion=0;emotion<20;++emotion) for(int flags=0;flags<4;++flags) {
        const eos::PortraitKey key{species,emotion,bool(flags&1),bool(flags&2)};
        CHECK(ids.insert(key.texture_id()).second); CHECK(eos::PortraitKey::from_texture_id(key.texture_id())==key);
    }
    CHECK(!eos::PortraitKey::from_texture_id(0)); CHECK(!eos::PortraitKey::from_texture_id(0x80000001));
    CHECK(!eos::PortraitKey::from_texture_id(20u<<16|1));
    // Asset length comes from adjacent signed offsets, never the rest of the file.
    const size_t first=604*160;
    auto broken=bytes;put(broken,first+48+16,799,2);CHECK(t.load_kao(broken));CHECK(!t.rgba(1));
    broken=bytes;put(broken,first+48+5,65535,2);CHECK(t.load_kao(broken));CHECK(!t.rgba(1));
    broken=bytes;put(broken,41*4,0u-uint32_t(first+48+18));CHECK(t.load_kao(broken));CHECK(!t.rgba(1));
    broken=bytes;put(broken,42*4,0x7FFFFFFF);CHECK(t.load_kao(broken));
    auto malformed=t.resolve(1,1,false,true); CHECK(malformed && malformed->expression==1 && !t.rgba(*malformed));
    broken=bytes;put(broken,40*4,uint32_t(first+1));CHECK(!t.load_kao(broken));CHECK(!t.rgba(1));
    CHECK(t.load_kao(bytes));CHECK(t.rgba(1));CHECK(!t.load_kao({}));CHECK(!t.loaded() && !t.rgba(1));
    CHECK(t.load_kao(bytes)); CHECK(t.rgba(1)); // failure cache must not poison a replacement ROM
    std::cout << "portrait variants, signed bounds, fallback order, texture keys and reload passed\n";
}
