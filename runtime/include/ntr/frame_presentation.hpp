#pragma once
#include <array>
#include <cstdint>

namespace ntr {
// Host-only evidence paired with the completed output texture, not live registers after VBlank guest updates.
struct FramePresentation {
    std::array<uint16_t,2> brightness{};
    std::array<bool,2> uniform{true,true};
    int rows = 0;
    bool valid = false;
    float white_level = 1.0f; // renderer's displayed white (GL's six-bit expansion currently reaches 252/255)
    void append(int first, int end, uint16_t main, uint16_t sub) {
        if (first == 0) *this = {};
        if (first != rows || end <= first || end > 192) { rows = -1; valid = false; return; }
        const std::array<uint16_t,2> next{main,sub};
        for (int engine=0;engine<2;++engine) {
            if (!first) brightness[engine] = next[engine];
            else uniform[engine] = uniform[engine] && brightness[engine] == next[engine];
        }
        rows = end; valid = rows == 192;
    }
};
}
