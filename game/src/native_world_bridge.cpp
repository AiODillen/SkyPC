#include "native_world_bridge.hpp"
#include "native_world_scene.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>

extern "C" int ffcc_ground_layers[2];

namespace eos::world {
namespace {
uint64_t env_number(const char* name, uint64_t fallback) {
    const char* s=std::getenv(name); return s ? std::strtoull(s,nullptr,10) : fallback;
}
}
void Shadow::reset() {
    eos::sprites::reset(); scene_reset(); for(auto& engine:models_) for(auto& m:engine) m.reset();
    for(auto& engine:projected_maps_) for(auto& map:engine) map.clear();
    model_.reset(); ++epoch_; scene_=0; active_=false; reason_.clear(); log_.close(); directory_.clear();
}
void Shadow::supported(ntr::Runtime& rt,bool on,bool floors,bool sprites) {
    { static int last=-1; const int now=on|floors<<1|sprites<<2; if(now!=last && std::getenv("EOS_WORLD_TRACE")) std::fprintf(stderr,"world parts: supported=%d floors=%d sprites=%d\n",on,floors,sprites); last=now; }
    supported_=on; sprites_=on && sprites;
    const bool gl=rt.video().renderer==ntr::Renderer::OpenGL;
    scene_enable(on && gl);
    if (on && floors && gl) rt.set_bg_layer_provider([this,&rt](const ntr::BgLayerRequest& q){return provide(rt,q);});
    else rt.set_bg_layer_provider({});
}
ntr::BgLayerReplacement Shadow::provide(ntr::Runtime& rt,const ntr::BgLayerRequest& q) {
    const auto& v=q.source;
    if (!v.enabled) return {};
    if (rt.overlay_loaded(29)) { if (v.engine || (v.layer!=2 && v.layer!=3)) return {}; }
    else if (!rt.overlay_loaded(11) || !(ffcc_ground_layers[v.engine] & (1<<v.layer))) return {};
    auto& why=fallback_[v.engine][v.layer];
    const auto skip=[&](const std::string& message) -> ntr::BgLayerReplacement {
        if (why!=message && std::getenv("EOS_WORLD_TRACE")) std::fprintf(stderr,"world provider %d/%d FALLBACK: %s (serial %llu)\n",v.engine,v.layer,message.c_str(),(unsigned long long)v.serial);
        why=message; return {};
    };
    if (!v.stable) return skip("source changed within the frame");
    const auto read=[&](uint32_t p,uint8_t* out,size_t n) {
        for(size_t i=0;i<n;) {
            if (i+4<=n && !((p+i)&3)) {
                const auto word=rt.peek32(p+uint32_t(i));
                for(int j=0;j<4;++j) out[i+j]=uint8_t(word>>(8*j));
                i+=4;
            } else { out[i]=rt.peek8(p+uint32_t(i)); ++i; }
        }
        return true;
    };
    auto captured=models_[v.engine][v.layer].capture(read,[&](uint32_t p){return uint16_t(rt.peek_bg_ext_palette(p));},v,epoch_+1,++provided_,q.y0,q.y1);
    if (!captured) return skip(models_[v.engine][v.layer].reason());
    Snapshot current=*captured;
    std::string reason;
    if (!scene_project(rt,current,reason)) return skip(reason);
    auto& projected=projected_maps_[v.engine][v.layer];
    auto& generation=projected_generations_[v.engine][v.layer];
    if (projected!=current.map) { projected=current.map; ++generation; }
    current.map_generation=generation;
    const auto texture=visible_[v.engine][v.layer].draw(current);
    if (!texture) return skip("native draw unavailable");
    if ((!why.empty() || v.serial%120==0) && std::getenv("EOS_WORLD_TRACE"))
        std::fprintf(stderr,"world provider %d/%d SUBSTITUTE serial=%llu\n",v.engine,v.layer,(unsigned long long)v.serial);
    why.clear();
    if (current.unwrapped) {
        ntr::BgLayerReplacement r{texture,v.serial,v.engine,v.layer,current.map_width(),v.height};
        r.unwrapped=true; r.origin_x=current.origin_x; return r;
    }
    return {texture,v.serial,v.engine,v.layer,v.width,v.height};
}
void Shadow::frame(ntr::Runtime& rt,uint64_t frame,bool enabled) {
    eos::sprites::configure(rt,enabled,supported_,sprites_);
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
