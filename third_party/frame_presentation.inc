// SkyPC: passive final-compositor evidence. Indexed by output texture to preserve front/back-buffer timing.
#include "ntr/frame_presentation.hpp"
#include <unordered_map>

namespace {
std::unordered_map<const void*,std::unordered_map<unsigned,ntr::FramePresentation>> skypc_frame_presentation;
void SkyPcRecordFramePresentation(const void* gpu, unsigned texture, int first, int end, uint16_t main, uint16_t sub) {
    skypc_frame_presentation[gpu][texture].append(first,end,main,sub);
    skypc_frame_presentation[gpu][texture].white_level = 252.0f/255.0f;
}
void SkyPcResetFramePresentation(const void* gpu) { skypc_frame_presentation.erase(gpu); }
}
extern "C" bool SkyPcReadFramePresentation(const void* gpu, unsigned texture, ntr::FramePresentation* out) {
    if (!out) return false;
    const auto device = skypc_frame_presentation.find(gpu);
    if (device == skypc_frame_presentation.end()) return false;
    const auto frame = device->second.find(texture);
    if (frame == device->second.end() || !frame->second.valid) return false;
    *out = frame->second; return true;
}
