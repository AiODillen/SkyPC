// The level-up experience tables read from the local ROM's BALANCE/m_level.bin: every species decodes to 100 entries
// that start at 0 and strictly rise (the PKDPX decoder's flag patterns are worked out from the game's own output, so
// a wrong pattern shows up as a broken table). Takes the ROM path; stores no game data.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

#include "level_table.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_level_table <rom>\n");
        return 2;
    }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    eos::LevelTable t;
    if (!t.load(rom)) {
        std::fprintf(stderr, "cannot load BALANCE/m_level.bin from %s\n", argv[1]);
        return 1;
    }
    int failures = 0, tables = 0;
    for (int species = 1; species <= 600; species++) {
        if (t.total_exp(species, 1) < 0) continue;  // no table for this id
        tables++;
        bool ok = t.total_exp(species, 1) == 0;
        for (int level = 2; level <= 100 && ok; level++) ok = t.total_exp(species, level) > t.total_exp(species, level - 1);
        if (!ok) {
            std::fprintf(stderr, "species %d: table is not 0 and strictly rising\n", species);
            failures++;
        }
    }
    if (tables < 500) {
        std::fprintf(stderr, "only %d species tables decoded\n", tables);
        failures++;
    }
    std::printf("%d species tables, %d bad\n", tables, failures);
    return failures ? 1 : 0;
}
