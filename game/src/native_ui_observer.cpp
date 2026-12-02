#include "native_ui_observer.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace eos::observe {
namespace {
constexpr uint32_t base = 0x022A921C, stride = 0xE0;
constexpr size_t capacity = 4096;
struct Event { const char* name; uint32_t r[4], lr; int64_t cycles; };
struct Trace {
    FILE* file = nullptr;
    std::array<Event, capacity> events{};
    size_t count = 0, dropped = 0;
    std::array<std::array<uint32_t, 109>, 20> previous{};
    std::array<uint32_t, 20> pointers{};
    std::array<std::array<uint8_t, 1024>, 20> strings{};
    Trace() {
        if (const char* path = std::getenv("EOS_UI_TRACE")) {
            file = std::fopen(path, "w");
            if (!file) std::perror("EOS_UI_TRACE");
            else std::fprintf(file, "# SkyPC EU passive UI trace v1; hex words; frame events precede boundary snapshot\n");
        }
    }
    ~Trace() { if (file) std::fclose(file); }
};
Trace& trace() { static Trace t; return t; }
bool ram(uint32_t p, uint32_t bytes) { return p >= 0x02000000 && p <= 0x02400000 - bytes; }
}
void event(NtrCpu* c, const char* name) {
    auto& t = trace();
    if (!t.file) return;
    if (t.count == capacity) { ++t.dropped; return; }
    auto& e = t.events[t.count++];
    e.name = name;
    for (int i = 0; i < 4; ++i) e.r[i] = c->r[i];
    e.lr = c->r[14]; e.cycles = c->cycles;
}
void frame(ntr::Runtime& rt, uint64_t frame) {
    auto& t = trace();
    if (!t.file) return;
    const auto start = std::chrono::steady_clock::now();
    for (size_t i = 0; i < t.count; ++i) {
        const auto& e = t.events[i];
        std::fprintf(t.file, "E %llu %s %08x %08x %08x %08x lr=%08x cycles=%lld\n",
            (unsigned long long)frame, e.name, e.r[0], e.r[1], e.r[2], e.r[3], e.lr, (long long)e.cycles);
    }
    // Both screens. Completed allocations are observed here; before NewWindow has no returned ID.
    for (uint32_t slot = 0; slot < 20; ++slot) {
        const uint32_t w = base + slot * stride;
        const uint8_t valid = rt.peek8(w + 0xB6);
        const uint32_t ptr = valid ? rt.peek32(w + 12) : 0;
        if (ptr != t.pointers[slot]) {
            std::fprintf(t.file, "W %llu %u valid=%u update=%08x contents=%08x screen=%u rect=%u,%u,%u,%u\n",
                (unsigned long long)frame, slot, valid, rt.peek32(w), ptr, rt.peek8(w+8),
                rt.peek8(w+4),rt.peek8(w+5),rt.peek8(w+6),rt.peek8(w+7));
            t.previous[slot].fill(0); t.pointers[slot] = ptr;
        }
        // Raw offsets are discovery evidence, not an assumed semantic model. Never follow nested pointers.
        if (!ptr || !ram(ptr, 4)) continue;
        const uint32_t update = rt.peek32(w);
        const bool menu = update == 0x0202B8BC || update == 0x0202AEF0 || update == 0x0202C058 || update == 0x02031530
            || update == 0x0202CAFC || update == 0x0202D90C || update == 0x0202E9FC || update == 0x02030DDC;
        const uint32_t bytes = menu ? 436 : update == 0x0202F77C ? 1320
            : update == 0x022BD7B4 && rt.overlay_loaded(10) ? 420
            : update == 0x0202FA00 ? 48 : 4;
        if (!ram(ptr, bytes)) continue;
        for (uint32_t k = 0; k < (bytes < 436 ? bytes / 4 : 109u); ++k) {
            const uint32_t value = rt.peek32(ptr + 4*k);
            if (value != t.previous[slot][k]) {
                std::fprintf(t.file, "C %llu %u +%03x %08x\n", (unsigned long long)frame, slot, 4*k, value);
                t.previous[slot][k] = value;
            }
        }
        if (update == 0x0202F77C) {
            std::array<uint8_t, 1024> text{};
            for (size_t k = 0; k < text.size(); ++k) {
                text[k] = rt.peek8(ptr + 0x128 + uint32_t(k));
                if (!text[k]) break;
            }
            if (text != t.strings[slot]) {
                std::fprintf(t.file, "T %llu %u ", (unsigned long long)frame, slot);
                for (auto c : text) { if (!c) break; std::fprintf(t.file, "%02x", c); }
                std::fputc('\n', t.file); t.strings[slot] = text;
            }
        }
    }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
    std::fprintf(t.file, "F %llu events=%zu dropped=%zu extract_write_us=%lld\n", (unsigned long long)frame, t.count, t.dropped, (long long)us);
    t.count = t.dropped = 0;
}
}  // namespace eos::observe
