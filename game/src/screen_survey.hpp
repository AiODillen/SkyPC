#pragma once
#include <cstdint>
#include <string>
namespace ntr { class Runtime; struct Frame; }
namespace video { struct LayoutSettings; }
namespace eos::native_ui { struct Snapshot; }
namespace eos::screen_survey {
// Test-only, cached environment gate. No capture/readback/allocation when disabled.
bool enabled();
void frame(ntr::Runtime&, const ntr::Frame&, uint64_t, const native_ui::Snapshot*, const video::LayoutSettings&);
void finish();
// The scene's main script request ("request/6/11/M01A0103", "common/72", "none"): the scene layout key (scene_layout.hpp).
std::string script(ntr::Runtime&);
}
