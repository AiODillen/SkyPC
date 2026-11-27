    if (skypc_bg_probe_enabled || (skypc_provider && skypc_provider_gpu == &GPU)) {
        for (int layer = 0; layer < 4; ++layer) {
            auto& p = skypc_bg_probe[GPU2D.Num][layer];
            const auto& cfg = LayerConfig.uBGConfig[layer];
            if (ystart == 0) {
                const auto serial = p.view.serial + 1;
                p = {};
                p.gpu = &GPU;
                p.view.serial = serial;
                p.view.stable = true;
            }
            auto& v = p.view;
            if (v.rows && (v.width != cfg.Size[0] || v.height != cfg.Size[1] || v.type != cfg.Type ||
                v.palette_offset != cfg.PalOffset || v.tile_base != cfg.TileOffset || v.map_base != cfg.MapOffset ||
                v.dispcnt != DispCnt || v.bgcnt != BGCnt[layer])) v.stable = false;
            v.engine = GPU2D.Num; v.layer = layer;
            v.width = cfg.Size[0]; v.height = cfg.Size[1]; v.type = cfg.Type;
            v.palette_offset = cfg.PalOffset; v.tile_base = cfg.TileOffset; v.map_base = cfg.MapOffset;
            v.dispcnt = DispCnt; v.bgcnt = BGCnt[layer]; v.texture = BGLayerTex[layer];
            v.enabled = UnitEnabled && !ForcedBlank && (LayerEnable & (1 << layer));
            if (ystart != v.rows) v.stable = false;
            for (int y = ystart; y < yend; ++y) {
                v.scroll[2*y] = ScanlineConfig.uScanline[y].BGOffset[layer][0];
                v.scroll[2*y+1] = ScanlineConfig.uScanline[y].BGOffset[layer][1];
            }
            v.rows = yend; v.complete = yend == 192; ++v.segments;
            v.vram = skypc_bg_vram_valid[GPU2D.Num] ? skypc_bg_vram[GPU2D.Num].data() : nullptr;
            v.vram_size = v.vram ? uint32_t(skypc_bg_vram[GPU2D.Num].size()) : 0;
        }
    }

    GLuint skypc_sources[4];
    GLint skypc_unwrap[8] = {}; // per layer: origin x, width (0: the hardware source, wrapping)
    for (int layer = 0; layer < 4; ++layer) {
        skypc_sources[layer] = BGLayerTex[layer];
        if (skypc_provider && skypc_provider_gpu == &GPU) {
            ntr::BgLayerRequest request{skypc_bg_probe[GPU2D.Num][layer].view, ystart, yend};
            const auto result = skypc_provider(request);
            if (ntr::valid_replacement(request, result)) {
                skypc_sources[layer] = result.texture;
                if (result.unwrapped) { skypc_unwrap[2*layer] = result.origin_x; skypc_unwrap[2*layer+1] = result.width; }
            }
        }
    }
