#pragma once
#include "native_world_model.hpp"
#include "ntr/recomp.h"
#include "ntr/runtime.hpp"

namespace eos::world {
// Observations are owned, bounded and taken only inside the existing guest rendering callbacks.
void scene_enable(bool);
void scene_reset();
uint32_t floor_entry_address(NtrCpu*, uint32_t dungeon, int x, int y, bool bazaar);
void floor_begin(NtrCpu*, uint32_t dungeon, bool bazaar);
void floor_verify(int x, int y, uint32_t guest_entries);
void grid_begin(NtrCpu*, uint32_t dungeon, bool hidden = false);
void grid_observe(NtrCpu*, int x, int y, uint32_t entries);
// repeat: past the map's left/right edge the outer wall repeats (draw_map_window with cfie::repeat_edges), else it is mirrored.
void ground_capture(NtrCpu*, uint32_t map_render, int layers, bool wrap, bool repeat = false);
// Per side (left, right) how many edge chunk columns repeat past the map's edge, 0: none (see cfie::edge_column).
void edge_periods(NtrCpu*, uint32_t map_render, int layers, int out[2]);
// Fill a hardware-sized source from authoritative descriptors. Verify every sampled entry against the
// current committed layer; disagreement (including a pending commit) keeps the original for this segment.
struct SceneContext {
    bool dungeon=false, ground=false;
    uint32_t dungeon_address=0;
    uint16_t floor_identity=0;
    int camera_x=0, camera_y=0, extra=0;
    // The most the game's hardware map holds on each side (its ring buffer / tilemap; 0: extra). A wider picture gets an unwrapped
    // map (Snapshot::unwrapped): within ring_extra checked against the commits as before, past it from the descriptors alone.
    int ring_extra=0;
};
bool scene_project(const SceneContext&, Snapshot&, std::string& reason);
bool scene_project(ntr::Runtime&, Snapshot&, std::string& reason);
}
