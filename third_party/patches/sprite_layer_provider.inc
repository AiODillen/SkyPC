// Runtime-local current sprite atlas provider. The original remains authoritative for unowned groups.
static thread_local const void* skypc_sprite_gpu=nullptr;
static thread_local ntr::SpriteLayerProvider skypc_sprite_provider;
static thread_local std::array<std::array<int,128>,2> skypc_sprite_slots{};
static thread_local std::array<std::shared_ptr<ntr::SpriteAssets>,2> skypc_sprite_assets;
static thread_local std::array<std::shared_ptr<ntr::SpriteAssets>,2> skypc_sprite_pending;
static thread_local std::array<std::array<bool,128>,2> skypc_sprite_suppressed{};
static thread_local std::array<uint64_t,2> skypc_sprite_palette_versions{};
static thread_local uint64_t skypc_sprite_serial=0;
extern "C" void SkyPcSetSpriteProvider(const void* gpu,const ntr::SpriteLayerProvider* provider) {
    if(provider && *provider){if(skypc_sprite_gpu!=gpu)skypc_sprite_assets={},skypc_sprite_pending={},skypc_sprite_palette_versions={};skypc_sprite_gpu=gpu;skypc_sprite_provider=*provider;}
    else if(skypc_sprite_gpu==gpu){skypc_sprite_provider={};skypc_sprite_gpu=nullptr;skypc_sprite_assets={},skypc_sprite_pending={},skypc_sprite_palette_versions={};}
}
extern "C" uint64_t SkyPcSpritePaletteVersion(const void* gpu,int engine) {
    return gpu==skypc_sprite_gpu && engine>=0 && engine<2 ? skypc_sprite_palette_versions[engine] : 0;
}
