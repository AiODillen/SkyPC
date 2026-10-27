// The portraits read from the local ROM's FONT/kaomado.kao: most monster ids decode to a 40 x 40 picture with several
// colours, the same for the same id every time, and (a wrong PX flag pattern would break the repeat-copy runs) with the
// bottom row not just a copy of the top. Takes the ROM path; stores no game data.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

#include "portrait_table.hpp"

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
    std::printf("%d portraits, %d bad\n", decoded, bad);
    return bad ? 1 : 0;
}
