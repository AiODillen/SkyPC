#include "native_ui_bridge.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"
namespace eos::native_ui {
namespace { Model model; }
void lifecycle_new(NtrCpu* c) {
    // NewWindow uses the first free slot. Conservatively revoke even if an allocation later fails.
    for (int i = 0; i < 20; ++i) if (!ntr_rd8(c,window_list+i*window_stride+0xB6)) { model.invalidate(i); return; }
    model.invalidate_all();
}
void lifecycle_slot(int slot) { model.invalidate(slot); }
void lifecycle_reset() { model.reset(); }
std::shared_ptr<const Snapshot> capture(ntr::Runtime& rt, uint64_t frame) {
    uint64_t overlays = 0;
    for (int i = 0; i < 36; ++i) if (rt.overlay_loaded(i)) overlays |= uint64_t(1)<<i;
    model.scene(overlays);
    return model.capture([&](uint32_t a, uint8_t* dst, size_t n) {
        if (n > 0x400000 || a < 0x02000000 || a > 0x02400000-n) return false;
        for (size_t i = 0; i < n; ++i) dst[i] = rt.peek8(a+uint32_t(i));
        return true;
    },frame);
}
}
