#include "native_world_bridge.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>

namespace eos::world {
namespace {
uint64_t env_number(const char* name, uint64_t fallback) {
    const char* s=std::getenv(name); return s ? std::strtoull(s,nullptr,10) : fallback;
}
}
void Shadow::reset() {
    model_.reset(); ++epoch_; scene_=0; active_=false; reason_.clear(); log_.close(); directory_.clear();
}
void Shadow::frame(ntr::Runtime& rt,uint64_t frame,bool enabled) {
    rt.enable_bg_probe(enabled);
    if(!enabled) {
        if(active_) { model_.reset(); ++epoch_; scene_=0; active_=false; reason_.clear(); }
        return; // keep the diagnostic stream open across off/shadow toggles
    }
    active_=true;
    if(!rt.overlay_loaded(29)) { if(scene_) { model_.reset(); scene_=0; ++epoch_; } return; }
    if(frame < env_number("EOS_WORLD_SHADOW_START",1) || frame > env_number("EOS_WORLD_SHADOW_END",UINT64_MAX) ||
        frame % std::max(uint64_t(1),env_number("EOS_WORLD_SHADOW_STEP",60))) return;
    const auto skip=[&](const std::string& why) {
        if(reason_!=why) std::fprintf(stderr,"world shadow f%llu SKIP: %s\n",(unsigned long long)frame,why.c_str());
        reason_=why;
    };
    if(rt.video().wide_extra) return skip("W0 pilot requires 4:3 (display.aspect=4:3)");
    ntr::BgLayerView source;
    if(!rt.bg_layer_view(0,3,source)) return skip("no complete GL BG3 evidence");
    if(!source.texture) return skip("no original BG3 texture to compare");
    const uint32_t dungeon=rt.peek32(0x02354138);
    if(dungeon<0x02000000 || dungeon>=0x02400000) return skip("no live dungeon");
    const uint64_t scene=uint64_t(dungeon) | (uint64_t(rt.peek8(dungeon+0x748))<<32) | (uint64_t(rt.peek8(dungeon+0x749))<<40);
    if(scene!=scene_) { model_.reset(); scene_=scene; ++epoch_; }
    const auto before=rt.state_hash();
    const auto start=std::chrono::steady_clock::now();
    const auto snapshot=model_.capture([&](uint32_t address,uint8_t* out,size_t n) {
        for(size_t i=0;i<n;) {
            if(i+4<=n && !((address+i)&3)) {
                const auto v=rt.peek32(address+uint32_t(i));
                for(int j=0;j<4;++j) out[i+j]=uint8_t(v>>(j*8));
                i+=4;
            } else { out[i]=uint8_t(rt.peek8(address+uint32_t(i))); ++i; }
        }
        return true;
    },[&](uint32_t offset){ return uint16_t(rt.peek_bg_ext_palette(offset)); },source,epoch_,frame);
    const double capture_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(!snapshot) return skip(model_.reason());
    reason_.clear();
    if(directory_.empty()) if(const char* dir=std::getenv("EOS_WORLD_SHADOW_DIR")) {
        directory_=dir;
        std::error_code ec; std::filesystem::create_directories(directory_,ec);
        if(!ec) log_.open(std::filesystem::path(directory_)/"comparison.jsonl");
        if(ec || !log_) { skip("cannot create comparison output"); directory_.clear(); return; }
    }
    std::string prefix;
    if(!directory_.empty()) { char name[48]; std::snprintf(name,sizeof name,"/frame-%09llu",(unsigned long long)frame); prefix=directory_+name; }
    const auto result=renderer_.compare(*snapshot,prefix);
    const bool guest_unchanged=before==rt.state_hash();
    std::fprintf(stderr,"world shadow f%llu %s: %dx%d scroll=%d,%d atlas=%zu/%zu viewport=%zu/%zu oracle=%zu delta=%u upload=%zu capture=%.3fms draw_gpu=%.3fms%s\n",
        (unsigned long long)frame,result.match()&&guest_unchanged?"MATCH":"MISMATCH",source.width,source.height,snapshot->scroll_x,snapshot->scroll_y,
        result.atlas_mismatch,result.atlas_pixels,result.viewport_mismatch,result.viewport_pixels,result.oracle_mismatch,result.max_delta,result.upload_bytes,
        capture_ms,result.draw_gpu_ms,result.error.c_str());
    if(log_) {
        log_<<std::fixed<<std::setprecision(6)<<"{\"frame\":"<<frame<<",\"epoch\":"<<epoch_
            <<",\"width\":"<<source.width<<",\"height\":"<<source.height<<",\"bgcnt\":"<<source.bgcnt<<",\"dispcnt\":"<<source.dispcnt
            <<",\"scroll_x\":"<<snapshot->scroll_x<<",\"scroll_y\":"<<snapshot->scroll_y
            <<",\"camera_x\":"<<int16_t(rt.peek16(dungeon+0x1A224))<<",\"camera_y\":"<<int16_t(rt.peek16(dungeon+0x1A226))
            <<",\"tiles_generation\":"<<snapshot->tiles_generation<<",\"palette_generation\":"<<snapshot->palette_generation
            <<",\"map_generation\":"<<snapshot->map_generation<<",\"atlas_pixels\":"<<result.atlas_pixels
            <<",\"atlas_mismatch\":"<<result.atlas_mismatch<<",\"viewport_mismatch\":"<<result.viewport_mismatch
            <<",\"oracle_mismatch\":"<<result.oracle_mismatch<<",\"max_delta\":"<<result.max_delta
            <<",\"raw_atlas_mismatch\":"<<result.raw_atlas_mismatch<<",\"raw_max_delta\":"<<result.raw_max_delta
            <<",\"guest_unchanged\":"<<(guest_unchanged?"true":"false")<<",\"match\":"<<(result.match()&&guest_unchanged?"true":"false")
            <<",\"capture_cpu_ms\":"<<capture_ms<<",\"upload_cpu_ms\":"<<result.upload_cpu_ms<<",\"upload_gpu_ms\":"<<result.upload_gpu_ms
            <<",\"draw_cpu_ms\":"<<result.draw_cpu_ms<<",\"draw_gpu_ms\":"<<result.draw_gpu_ms<<",\"readback_cpu_ms\":"<<result.readback_ms
            <<",\"verification_cpu_ms\":"<<result.verification_cpu_ms<<",\"upload_bytes\":"<<result.upload_bytes
            <<",\"gpu_payload_bytes\":"<<result.gpu_payload_bytes<<",\"snapshot_bytes\":"<<result.snapshot_bytes
            <<",\"audit_cpu_payload_peak_bytes\":"<<result.audit_cpu_payload_peak_bytes<<"}\n";
        log_.flush();
    }
}
}
