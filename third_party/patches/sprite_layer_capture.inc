    skypc_sprite_suppressed[GPU2D.Num]={};
    ntr::SpriteLayerRequest skypc_sprite_request;
    ntr::SpriteLayerReplacement skypc_sprite_replacement;
    std::array<std::array<s32,2>,128> skypc_original_positions{};
    if(skypc_sprite_gpu==&GPU && skypc_sprite_provider) {
        skypc_sprite_request.texture=SpriteTex;
        skypc_sprite_request.assets=skypc_sprite_assets[GPU2D.Num];
        skypc_sprite_request.serial=++skypc_sprite_serial;
        skypc_sprite_request.engine=GPU2D.Num;skypc_sprite_request.extra=(ScreenW/ScaleFactor-256)/2;
        skypc_sprite_request.y0=ystart;skypc_sprite_request.y1=yend;
        skypc_sprite_request.dispcnt=SpriteDispCnt;
        skypc_sprite_request.legacy_hud=GPU2D.Num==0 && (FfccHudEdges || FfccHudScale!=100);
        for(int i=0;i<128;++i)for(int j=0;j<3;++j)skypc_sprite_request.oam[i][j]=OAM[i*4+j];
        for(int i=0;i<32;++i)for(int j=0;j<4;++j)skypc_sprite_request.affine[i][j]=SpriteConfig.uRotscale[i][j];
        for(int i=0;i<NumSprites;++i) {
            const auto& cfg=SpriteConfig.uOAM[i];const int slot=skypc_sprite_slots[GPU2D.Num][i];
            ntr::SpriteInstance s; s.slot=slot;s.index=i;s.x=cfg.Position[0];s.y=cfg.Position[1];
            s.width=cfg.Size[0];s.height=cfg.Size[1];
            for(int j=0;j<3;++j)s.attributes[j]=OAM[slot*4+j];
            skypc_sprite_request.sprites.push_back(s);
        }
        skypc_sprite_replacement=skypc_sprite_provider(skypc_sprite_request);
        if(!ntr::valid_replacement(skypc_sprite_request,skypc_sprite_replacement))skypc_sprite_replacement={};
        skypc_sprite_suppressed[GPU2D.Num]={};
        for(int i:skypc_sprite_replacement.suppress)skypc_sprite_suppressed[GPU2D.Num][i]=true;
        for(const auto& p:skypc_sprite_replacement.positions) {
            auto& cfg=SpriteConfig.uOAM[p.index];skypc_original_positions[p.index]={cfg.Position[0],cfg.Position[1]};
            cfg.Position[0]=p.x;cfg.Position[1]=p.y;
        }
        if(skypc_sprite_replacement.texture) {
            glBindBuffer(GL_UNIFORM_BUFFER,SpriteConfigUBO);
            glBufferSubData(GL_UNIFORM_BUFFER,0,offsetof(sSpriteConfig,uOAM)+NumSprites*sizeof(SpriteConfig.uOAM[0]),&SpriteConfig);
        }
    }
