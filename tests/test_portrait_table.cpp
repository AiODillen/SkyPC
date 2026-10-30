// The portraits read from the local ROM's FONT/kaomado.kao: most monster ids decode to a 40 x 40 picture with several
// colours, the same for the same id every time, and (a wrong PX flag pattern would break the repeat-copy runs) with the
// bottom row not just a copy of the top. Takes the ROM path; stores no game data.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

#include "portrait_table.hpp"
#include "level_table.hpp"

namespace {
bool audit_ram(eos::PortraitTable& table, const char* path) {
    std::ifstream file(path,std::ios::binary);
    std::vector<uint8_t> ram((std::istreambuf_iterator<char>(file)),{});
    if (ram.size()!=0x400000) return false;
    auto word=[&](size_t p) { return uint32_t(ram.at(p)) | uint32_t(ram.at(p+1))<<8
        | uint32_t(ram.at(p+2))<<16 | uint32_t(ram.at(p+3))<<24; };
    int compared=0;
    for (int slot=0;slot<20;++slot) {
        const size_t w=0x2A921C+slot*0xE0;
        if (!ram[w+0xB6] || word(w)!=0x0202FA00) continue;
        const uint32_t ptr=word(w+12);
        if (ptr<0x02000000 || ptr>0x02400000-0x380) return false;
        const size_t p=ptr-0x02000000;
        if (word(p+4)!=3 || ram[p+0x29]) continue;
        const uint32_t params=word(p+8);
        const auto key=table.resolve(params&65535,(params>>16)&255,ram[p+0x14],ram[p+0x17]);
        const auto* pixels=key ? table.rgba(*key) : nullptr;
        if (!key || !pixels || key->hardware_flip!=bool(ram[p+0x16])
            || key->asset_flip!=(bool(ram[p+0x14]) && bool(ram[p+0x15]))) return false;
        // UpdatePortraitBox holds the actual loaded palette + AT4PX blob at +0x30, not the buffered request at +0x18.
        const uint8_t* pal=ram.data()+p+0x30;
        const auto tiles=eos::at4px_decompress(pal+48,ram.size()-p-0x30-48);
        if (tiles.size()!=800) return false;
        for (int y=0;y<40;++y) for (int x=0;x<40;++x) {
            const int sx=key->hardware_flip ? 39-x : x;
            const int tile=(y/8)*5+sx/8;
            const int packed=tiles[tile*32+(y%8)*4+(sx%8)/2];
            const int colour=(sx&1) ? packed>>4 : packed&15;
            for (int c=0;c<3;++c) if ((*pixels)[(y*40+x)*4+c]!=pal[colour*3+c]) return false;
        }
        ++compared;
        std::printf("%s slot %d request %u/%u -> asset %d/%d ROM-flip=%d mirror=%d: guest pixels match\n",
            path,slot,params&65535,(params>>16)&255,key->species,key->expression,key->asset_flip,key->hardware_flip);
    }
    return compared>0;
}
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_portrait_table <rom>\n");
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    eos::PortraitTable t;
    if (!t.load(rom)) {
        std::fprintf(stderr, "cannot load FONT/kaomado.kao from %s\n", argv[1]);
        return 1;
    }
    int decoded = 0, bad = 0;
    for (int species = 1; species <= 1154; species++) {
        const std::vector<uint8_t>* p = t.rgba(species);
        if (!p) continue;
        decoded++;
        const int n = eos::kPortraitSize;
        std::set<uint32_t> colours;
        for (size_t k = 0; k < p->size(); k += 4) colours.insert(uint32_t((*p)[k]) << 16 | (*p)[k + 1] << 8 | (*p)[k + 2]);
        if (colours.size() < 4 || p->size() != size_t(n) * n * 4) {
            if (bad++ < 5) std::fprintf(stderr, "species %d: %zu colours\n", species, colours.size());
        }
    }
    if (decoded < 500) {
        std::fprintf(stderr, "only %d portraits decoded\n", decoded);
        bad++;
    }
    int variants = 0, mirrors = 0, asset_flips = 0;
    std::set<eos::PortraitKey> checked;
    for (int species=1; species<=1154; ++species) for (int emotion=0; emotion<20; ++emotion) {
        for (bool flip : {false,true}) {
            const auto key=t.resolve(species,emotion,flip,false);
            if (!key || !checked.insert(*key).second) continue;
            const auto* pixels=t.rgba(*key);
            if (!pixels) { std::fprintf(stderr,"invalid resolved portrait %d/%d/%d\n",species,emotion,flip); ++bad; continue; }
            ++variants;
            asset_flips += key->asset_flip;
            if (key->hardware_flip) {
                ++mirrors;
                auto unflipped=*key;unflipped.hardware_flip=false;
                const auto* normal=t.rgba(unflipped);
                if (!normal) { ++bad; continue; }
                for (int y=0;y<40;++y) for (int x=0;x<40;++x) for (int c=0;c<4;++c)
                    if ((*pixels)[(y*40+x)*4+c] != (*normal)[(y*40+39-x)*4+c]) ++bad;
            }
        }
    }
    // Optional contact sheet stays outside the repo: species 1 and 25, 20 expressions, requested flip off/on.
    if (argc > 2) {
        std::ofstream image(argv[2],std::ios::binary);image << "P6\n800 160\n255\n";
        for (int y=0;y<160;++y) for (int x=0;x<800;++x) {
            const int species=y<80 ? 1 : 25;
            const auto key=t.resolve(species,x/40,(y%80)>=40,false);
            const auto* pixels=key ? t.rgba(*key) : nullptr;
            const char missing[3]={32,32,32};
            image.write(pixels ? reinterpret_cast<const char*>(pixels->data()+((y%40)*40+x%40)*4) : missing,3);
        }
        if (!image) ++bad;
    }
    std::printf("%d resolved variants (%d mirrored, %d ROM flipped), ",variants,mirrors,asset_flips);
    for (int i=3;i<argc;++i) if (!audit_ram(t,argv[i])) {
        std::fprintf(stderr,"portrait guest-buffer audit failed: %s\n",argv[i]); ++bad;
    }
    std::printf("%d portraits, %d bad\n", decoded, bad);
    return bad ? 1 : 0;
}
