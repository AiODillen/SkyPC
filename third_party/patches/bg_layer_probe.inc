// SkyPC: passive pre-compositor layer inspection. No texture/register substitution occurs here.
// Enabled explicitly by the host, and local to the GL/emulation thread. GPU ownership rejects stale other runtimes.
static thread_local bool skypc_bg_probe_enabled = false;
struct SkyPcBgProbe { const void* gpu = nullptr; ntr::BgLayerView view; };
static thread_local SkyPcBgProbe skypc_bg_probe[2][4];
extern "C" void SkyPcEnableBgProbe(bool on) {
    if (on != skypc_bg_probe_enabled) {
        for (auto& engine : skypc_bg_probe) for (auto& p : engine) p = {};
    }
    skypc_bg_probe_enabled = on;
}
extern "C" bool SkyPcReadBgProbe(const void* gpu, int engine, int layer, ntr::BgLayerView* out) {
    if (!skypc_bg_probe_enabled || engine < 0 || engine > 1 || layer < 0 || layer > 3) return false;
    const auto& p = skypc_bg_probe[engine][layer];
    if (p.gpu != gpu || !p.view.complete) return false;
    *out = p.view;
    return true;
}

static thread_local const void* skypc_provider_gpu = nullptr;
static thread_local ntr::BgLayerProvider skypc_provider;
extern "C" void SkyPcSetBgProvider(const void* gpu, const ntr::BgLayerProvider* provider) {
    if (provider) { skypc_provider_gpu = gpu; skypc_provider = *provider; }
    else if (skypc_provider_gpu == gpu) { skypc_provider = {}; skypc_provider_gpu = nullptr; }
}

// SkyPC: each engine's BG VRAM as uploaded to VRAMTex_BG, the compositor's source (UpdateAndRender composites the section before
// it uploads the writes made since the last scanline). A native provider reads this, not live VRAM: else a tilemap the game has
// just rewritten (a ground map's next chunk) is drawn with the section's old scroll, a chunk off for one frame.
static thread_local std::vector<u8> skypc_bg_vram[2];
static thread_local bool skypc_bg_vram_valid[2] = {false, false};
static void SkyPcShadowBgVram(int engine, const u8* vram, u32 mask, u32 start, u32 len) {
    auto& s = skypc_bg_vram[engine];
    if (!skypc_bg_vram_valid[engine] || s.size() != size_t(mask) + 1) { s.assign(vram, vram + size_t(mask) + 1); skypc_bg_vram_valid[engine] = true; return; }
    if (start < s.size()) memcpy(s.data() + start, vram + start, std::min<size_t>(len, s.size() - start));
}
