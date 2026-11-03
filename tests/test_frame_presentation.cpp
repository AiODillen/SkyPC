#include "ntr/frame_presentation.hpp"
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"%d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
int main() {
    ntr::FramePresentation a, b;
    a.append(0,192,0x8008,0x4010);
    CHECK(a.valid && a.uniform[0] && a.uniform[1]);
    CHECK(a.brightness[0]==0x8008 && a.brightness[1]==0x4010);
    // The next back buffer cannot overwrite the completed front buffer's effect phase.
    b.append(0,192,0x8009,0);
    CHECK(a.brightness[0]==0x8008 && b.brightness[0]==0x8009);
    a.append(0,64,0,0x8008);
    CHECK(!a.valid);
    a.append(64,128,0,0x8009);
    a.append(128,192,0,0x8009);
    CHECK(a.valid && a.uniform[0] && !a.uniform[1]); // split-screen effect is not uniform
    CHECK(a.brightness[0]==0 && a.brightness[1]==0x8008);
    a.append(0,48,0,0);
    a.append(64,192,0,0); CHECK(!a.valid); // missing rows
    a.append(0,192,0,0); CHECK(a.valid && a.uniform[1]); // recycled texture starts fresh
    a.append(190,192,0,0); CHECK(!a.valid); // overlap
    a.append(0,193,0,0); CHECK(!a.valid); // invalid range
    std::puts("PASS: completed-frame brightness, front/back isolation, split effects, invalid coverage and texture reuse");
}
