#pragma once
#include "native_world_model.hpp"

namespace eos::world {
struct Comparison {
    size_t atlas_pixels = 0, viewport_pixels = 0, atlas_mismatch = 0, viewport_mismatch = 0, oracle_mismatch = 0;
    unsigned max_delta = 0;
    size_t raw_atlas_mismatch = 0;
    unsigned raw_max_delta = 0;
    double upload_cpu_ms = 0, upload_gpu_ms = 0, draw_cpu_ms = 0, draw_gpu_ms = 0, readback_ms = 0, verification_cpu_ms = 0;
    size_t upload_bytes = 0, gpu_payload_bytes = 0, snapshot_bytes = 0, audit_cpu_payload_peak_bytes = 0;
    std::string error;
    bool match() const { return error.empty() && !atlas_mismatch && !viewport_mismatch && !oracle_mismatch; }
};
// Game/GL thread only. draw() returns an owned source for the current compositor segment; compare() is diagnostic.
// Call shutdown before destroying the GL context.
class Renderer {
public:
    unsigned draw(const Snapshot&); // current-segment source texture; no readback
    Comparison compare(const Snapshot&, const std::string& artifact_prefix = {});
    void shutdown();
private:
    bool init(std::string& error);
    unsigned program_ = 0, vao_ = 0, inputs_[3]{}, fb_[2]{}, outputs_[2]{};
    int width_ = 0, height_ = 0;
    uint64_t epoch_ = 0, tiles_ = 0, palette_ = 0, map_ = 0;
};
}
