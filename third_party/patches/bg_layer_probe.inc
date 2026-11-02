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
