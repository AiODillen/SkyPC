#include <cstdio>
#include <initializer_list>

#include "recomp/recomp.hpp"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "%d: CHECK failed: %s\n", __LINE__, #cond); ++failures; \
} } while (0)

static recomp::Module module(std::initializer_list<uint32_t> words) {
    recomp::Module m;
    m.base = 0x1000;
    for (uint32_t w : words)
        for (unsigned shift = 0; shift < 32; shift += 8) m.data.push_back(uint8_t(w >> shift));
    return m;
}

int main() {
    // A synthetic three-case switch over values 5..7, biased into r0 from r8.
    auto m = module({0xe3580007, 0xca000005, 0xe2580005, 0x508ff100,
                     0xe12fff1e, 0xe12fff1e, 0xe12fff1e, 0xe12fff1e});
    auto in = recomp::decode(m, 0x100c, false);
    CHECK(in.flow == recomp::Flow::JumpTable);
    CHECK(in.cond == 5 && in.falls_through());
    CHECK(in.table == std::vector<uint32_t>({0x1014, 0x1018, 0x101c}));
    recomp::Program p;
    p.modules.push_back(m);
    p.config.functions.push_back({0, m.base, uint32_t(m.data.size()), false, "switch"});
    const auto analysis = recomp::analyze(p);
    const auto* f = analysis.find(0, m.base);
    CHECK(f && f->instrs.count(0x101c) && f->labels.count(0x101c));

    // Do not invent targets when the flags, source register or bound do not match.
    for (auto bad : {
             module({0xe3580007, 0xca000005, 0xe2480005, 0x508ff100}), // sub without S
             module({0xe3590007, 0xca000005, 0xe2580005, 0x508ff100}), // cmp another register
             module({0xe3580007, 0xc2000005, 0xe2580005, 0x508ff100}), // not bgt
             module({0xe3580004, 0xca000005, 0xe2580005, 0x508ff100}), // upper < lower
             module({0xe3580007, 0xca000005, 0xe2580005, 0x508ff100})  // truncated table
         }) {
        CHECK(recomp::decode(bad, 0x100c, false).flow == recomp::Flow::IndirectJump);
    }
    // Existing unsigned switch form still works.
    auto unsigned_switch = module({0xe3500001, 0x908ff100, 0xe12fff1e, 0xe12fff1e, 0xe12fff1e});
    CHECK(recomp::decode(unsigned_switch, 0x1004, false).table == std::vector<uint32_t>({0x100c, 0x1010}));
    return failures ? 1 : 0;
}
