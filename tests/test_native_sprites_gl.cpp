#include "native_sprites_renderer.hpp"
#include "native_sprites_pass.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"%d: %s (GL %x)\n",__LINE__,#x,glGetError());std::exit(1);}}while(0)
std::vector<GLint> state() {
    std::vector<GLint> out;
    for(GLenum key:{GL_ACTIVE_TEXTURE,GL_TEXTURE_BINDING_2D,GL_PIXEL_UNPACK_BUFFER_BINDING,GL_PIXEL_PACK_BUFFER_BINDING,
        GL_CURRENT_PROGRAM,GL_VERTEX_ARRAY_BINDING,GL_ARRAY_BUFFER_BINDING,GL_DEPTH_FUNC,GL_DEPTH_WRITEMASK,
        GL_READ_FRAMEBUFFER_BINDING,GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_BUFFER,GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SWAP_BYTES,GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,
        GL_PACK_SKIP_ROWS,GL_PACK_SWAP_BYTES}){GLint v;glGetIntegerv(key,&v);out.push_back(v);}
    for(GLenum key:{GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_FRAMEBUFFER_SRGB,GL_RASTERIZER_DISCARD})out.push_back(glIsEnabled(key));
    return out;
}
// A simple object (a shadow: AddSimpleObjToOam, no WAN data) past OAM's reach, parked below the screen in OAM: drawn at its true
// place with its committed VRAM pixels.
void simple_object() {
    using namespace eos::sprites;
    Journal journal;const auto id=journal.begin(0,{},0);auto* g=journal.group(id);CHECK(g);
    Fragment f;f.wan[3]=0x800;f.tile_observed=f.emitted=f.verified=f.completed=true;f.order=1;f.x=-300;f.y=20;f.depth=10;
    f.attributes={192,uint16_t(f.x&511),1};g->simple=true;g->info=1;g->fragments={f};
    journal.object(1,0,Reference{id,0,f.attributes},f.attributes,10,1);
    journal.end(id);g->selected_complete=true;journal.grouping(1);journal.grouped(1,0,0,f.attributes);journal.commit(1,0,{f.attributes});
    std::array<Attributes,256> actual{};actual[0]=f.attributes;
    ntr::SpriteLayerRequest q;q.engine=0;q.extra=384;q.dispcnt=16;q.oam[0]=f.attributes;
    auto assets=std::make_shared<ntr::SpriteAssets>();assets->generation=1;assets->tiles.assign(64,0);
    for(unsigned i=32;i<64;++i)assets->tiles[i]=0x11;
    assets->palette[2]=31;q.assets=assets;
    const auto scene=build_scene(journal,q,actual);
    CHECK(scene.sprites.size()==1 && scene.sprites[0].x==-300 && scene.sprites[0].y==20 && !scene.sprites[0].owned_palette);
    CHECK(scene.sprites[0].rgba.size()==256 && scene.sprites[0].rgba[0]>=248 && scene.sprites[0].rgba[1]==0 && scene.sprites[0].rgba[3]==255);
    g->simple=false;CHECK(build_scene(journal,q,actual).sprites.size()==1);  // (a WAN group without owned images: its VRAM pixels too)
    g->fragments[0].tile_observed=false;journal.end(id);CHECK(build_scene(journal,q,actual).sprites.empty());  // (no resolved tile: original)
}
void native_pass() {
    using namespace eos::sprites;
    // 150 independently owned selected groups, committed with no OAM slots at all.
    Journal journal;std::array<uint8_t,124> control{};
    for(unsigned i=0;i<150;++i) {
        const auto id=journal.begin(0x02010000+i*128,control,0x02008000+i*10);auto* g=journal.group(id);g->info=1;g->wan_type=1;g->palette_data=0x02001900;
        Fragment f;f.source=g->first_fragment;f.wan[3]=0x800;f.tile_observed=f.completed=true;f.result=-1;
        f.x=-384+int(i%128)*8;f.y=8+int(i/128)*8;f.depth=100;f.order=i*2+1;f.attributes={uint16_t(f.y),uint16_t(f.x&511),0};
        g->fragments={f};
        if(i==0){g->fragments[0].wan[3]=0;auto second=f;second.source+=10;second.x+=8;second.attributes[1]=uint16_t(second.x&511);++second.order;g->fragments.push_back(second);}
        journal.end(id);CHECK(g->selected_complete && !g->complete);
        g->wan_images.assign(g->fragments.size(),std::vector<uint8_t>(32,0x11));g->wan_base_tiles.assign(g->fragments.size(),0);g->wan_palette.resize(64);
        g->wan_palette[4]=i?uint8_t(((i*5)%32)*8):255;
        g->wan_palette[5]=uint8_t(((i*7)%32)*8);g->wan_palette[6]=uint8_t((i/32)*8);
    }
    journal.grouping(1);std::vector<Attributes> blank(128,Attributes{0x200,0,0});journal.commit(1,0,std::vector<Attributes>(blank.begin(),blank.begin()+112));journal.commit(2,112,std::vector<Attributes>(16,Attributes{0x200,0,0}));
    std::array<Attributes,256> actual{};std::copy(blank.begin(),blank.end(),actual.begin());
    ntr::SpriteLayerRequest q;q.engine=0;q.extra=384;q.dispcnt=16;std::copy(blank.begin(),blank.end(),q.oam.begin());
    auto assets=std::make_shared<ntr::SpriteAssets>();assets->generation=1;assets->palette[2]=31;q.assets=assets;
    CHECK(build_scene(journal,q,actual).sprites.size()==2);
    const std::set<uint32_t> neutral={0x02001900};
    auto scene=build_scene(journal,q,actual,neutral);CHECK(scene.sprites.size()==151 && scene.suppress.empty());
    CHECK(std::all_of(scene.sprites.begin(),scene.sprites.end(),[](const NativeSprite& s){return s.owned_palette;}));
    std::set<std::array<uint8_t,3>> colours;for(const auto& sprite:scene.sprites)colours.insert({sprite.rgba[0],sprite.rgba[1],sprite.rgba[2]});CHECK(colours.size()==150);
    CHECK(std::count_if(scene.sprites.begin(),scene.sprites.end(),[](const NativeSprite& s){return s.group==1;})==2);
    auto* multi=journal.group(1);multi->fragments[1].parameters[5]=1;
    const auto unsupported=build_scene(journal,q,actual,neutral);CHECK(unsupported.sprites.size()==149);
    CHECK(std::none_of(unsupported.sprites.begin(),unsupported.sprites.end(),[](const NativeSprite& s){return s.group==1;}));multi->fragments[1].parameters[5]=0;
    multi->fragments[0].attributes[0]|=0x100;CHECK(build_scene(journal,q,actual,neutral).sprites.size()==149);multi->fragments[0].attributes[0]&=~0x100;
    q.oam[0][2]=1;CHECK(build_scene(journal,q,actual).sprites.empty());q.oam[0][2]=0;
    q.legacy_hud=true;CHECK(build_scene(journal,q,actual).sprites.empty());q.legacy_hud=false;
    auto dense=scene;
    CHECK(scene.sprites.front().x < -256 && scene.sprites[127].x>511);
    // Ordering, semitransparency metadata, flips and affine/double-size transforms.
    const auto square=[](int x,int y,uint8_t red,uint8_t green){NativeSprite p;p.x=x;p.y=y;p.width=p.height=8;p.rgba.resize(256);
        for(unsigned i=0;i<64;++i){p.rgba[i*4]=red;p.rgba[i*4+1]=green;p.rgba[i*4+3]=255;}return p;};
    auto red=square(0,40,255,0);red.attributes[2]=0x800;scene.sprites.push_back(red);
    auto green=square(0,40,0,255);green.attributes[2]=0x400;scene.sprites.push_back(green);
    auto behind=square(0,40,255,0);behind.attributes[2]=0x400;behind.rank=1;scene.sprites.push_back(behind);
    auto semi=square(16,40,255,0);semi.attributes={0x400,0,0xc00};scene.sprites.push_back(semi);
    auto flip=square(32,40,0,0);flip.attributes[1]=0x1000;
    for(int y=0;y<8;++y)for(int x=0;x<8;++x)flip.rgba[(y*8+x)*4+(x<4?0:1)]=255;
    scene.sprites.push_back(flip);
    auto affine=flip;affine.x=48;affine.attributes={0x100,0,0};affine.affine={0,256,-256,0};scene.sprites.push_back(affine);
    auto doubled=square(64,40,255,0);doubled.attributes={0x300,0,0};doubled.affine={256,0,0,256};scene.sprites.push_back(doubled);
    GLuint output[2],fb,depth;glGenTextures(2,output);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    for(GLenum k:{GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS})glPixelStorei(k,0);
    for(auto t:output){glBindTexture(GL_TEXTURE_2D,t);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1024,192,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);}
    glGenFramebuffers(1,&fb);glBindFramebuffer(GL_FRAMEBUFFER,fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,output[0],0);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,output[1],0);
    glGenRenderbuffers(1,&depth);glBindRenderbuffer(GL_RENDERBUFFER,depth);glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,1024,192);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,depth);
    const GLenum attachments[2]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};glDrawBuffers(2,attachments);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    glDisable(GL_SCISSOR_TEST);glDisable(GL_RASTERIZER_DISCARD);glViewport(0,0,1024,192);glDepthMask(GL_TRUE);
    glClearColor(0,0,0,0);glClearDepth(1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    GLuint poisoned;glGenBuffers(1,&poisoned);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,poisoned);glBufferData(GL_PIXEL_UNPACK_BUFFER,64,nullptr,GL_STATIC_DRAW);
    glPixelStorei(GL_UNPACK_ROW_LENGTH,37);glPixelStorei(GL_UNPACK_SKIP_PIXELS,3);glPixelStorei(GL_UNPACK_SKIP_ROWS,2);glPixelStorei(GL_UNPACK_SWAP_BYTES,1);
    glEnable(GL_RASTERIZER_DISCARD);glEnable(GL_CULL_FACE);glEnable(GL_BLEND);glDisable(GL_DEPTH_TEST);glDepthFunc(GL_GREATER);glDepthMask(GL_FALSE);
    const auto before=state();Pass pass;CHECK(pass.prepare(scene) && state()==before);pass.draw(scene);
    CHECK(state()==before && glGetError()==GL_NO_ERROR);
    Atlas reader;const auto colour=reader.read(output[0],1024,192),flags=reader.read(output[1],1024,192);
    const auto c=[&](int x,int y,int channel){return colour[(y*1024+x+384)*4+channel];};
    const auto m=[&](int x,int y,int channel){return flags[(y*1024+x+384)*4+channel];};
    for(unsigned i=0;i<150;++i)if(i!=1){const auto& sprite=scene.sprites[i?i+1:0];for(unsigned channel=0;channel<4;++channel)CHECK(c(sprite.x,sprite.y,channel)==sprite.rgba[channel]);}
    CHECK(c(-384,8,0)==251 && c(632,8,1)==202 && c(-216,16,3)==255);
    CHECK(c(0,40,0)==0 && c(0,40,1)==255 && m(0,40,3)==1);
    CHECK(m(16,40,0)==1 && m(16,40,3)==3);
    CHECK(c(32,40,1)==255 && c(39,40,0)==255);
    CHECK(c(48,40,0)==255 && c(48,47,1)==255);
    CHECK(c(64,40,3)==0 && c(68,44,0)==255 && c(75,51,0)==255 && c(76,51,3)==0);
    // More native ranks than D16 can distinguish in one original interval; queue back-to-front.
    for(auto& sprite:dense.sprites){sprite.x=80;sprite.y=80;}
    std::reverse(dense.sprites.begin(),dense.sprites.end());CHECK(pass.prepare(dense));pass.draw(dense);
    const auto ordered=reader.read(output[0],1024,192);CHECK(ordered[(80*1024+80+384)*4]==251 && ordered[(80*1024+80+384)*4+1]==0);
    CHECK(state()==before && glGetError()==GL_NO_ERROR);
    pass.shutdown();glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glDeleteBuffers(1,&poisoned);
    glBindFramebuffer(GL_FRAMEBUFFER,0);glDeleteFramebuffers(1,&fb);glDeleteRenderbuffers(1,&depth);glDeleteTextures(2,output);
    std::puts("PASS: independent 150-actor/151-fragment submission, owned palettes/atomic fallback, beyond packed edges, native order/priority, flip/affine/double-size/blend metadata and GL isolation");
}
int main() {
    if(!SDL_Init(SDL_INIT_VIDEO))return 77;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    auto* window=SDL_CreateWindow("sprite GL test",64,64,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
    auto context=window?SDL_GL_CreateContext(window):nullptr;
    if(!context || !gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))){SDL_Quit();return 77;}
    std::vector<uint8_t> original(1024*512*4);
    for(size_t i=0;i<original.size();++i)original[i]=uint8_t(i*13+i/4096);
    GLuint source;glGenTextures(1,&source);glBindTexture(GL_TEXTURE_2D,source);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1024,512,0,GL_RGBA,GL_UNSIGNED_BYTE,original.data());
    GLuint buffers[2];glGenBuffers(2,buffers);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,buffers[0]);glBufferData(GL_PIXEL_UNPACK_BUFFER,64,nullptr,GL_STATIC_DRAW);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,buffers[1]);glBufferData(GL_PIXEL_PACK_BUFFER,64,nullptr,GL_STATIC_DRAW);
    for(GLenum key:{GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS})glPixelStorei(key,7);
    glPixelStorei(GL_PACK_SWAP_BYTES,1);glPixelStorei(GL_UNPACK_SWAP_BYTES,1);
    glActiveTexture(GL_TEXTURE5);glBindTexture(GL_TEXTURE_2D,source);
    glEnable(GL_SCISSOR_TEST);glScissor(2,2,1,1);glEnable(GL_FRAMEBUFFER_SRGB);glEnable(GL_RASTERIZER_DISCARD);
    CHECK(glGetError()==GL_NO_ERROR);
    const auto before=state();eos::sprites::Atlas atlas;
    eos::sprites::AtlasImage a{17,16,32,std::vector<uint8_t>(16*32*4,37)},b{127,64,64,std::vector<uint8_t>(64*64*4,219)};
    const auto native=atlas.draw(source,{a,b});CHECK(native && native!=source && state()==before && glGetError()==GL_NO_ERROR);
    auto expected=original;
    for(const auto* p:{&a,&b})for(int y=0;y<p->height;++y)for(int x=0;x<p->width;++x)for(int c=0;c<4;++c)
        expected[(((p->index>>4)*64+y)*1024+(p->index&15)*64+x)*4+c]=p->rgba[(y*p->width+x)*4+c];
    CHECK(atlas.read(native,1024,512)==expected && state()==before);
    CHECK(atlas.read(source,1024,512)==original && state()==before);
    CHECK(atlas.read(source,64,64).empty() && state()==before);
    CHECK(!atlas.draw(source,{a,a}) && state()==before);
    auto bad=a;bad.index=128;CHECK(!atlas.draw(source,{bad}) && state()==before);
    bad=a;bad.rgba.pop_back();CHECK(!atlas.draw(source,{bad}));
    // Reusing the private target must discard the previous native frame's patches.
    const auto fresh=atlas.draw(source,{a});CHECK(fresh==native);
    auto expected2=original;for(int y=0;y<a.height;++y)for(int x=0;x<a.width;++x)for(int c=0;c<4;++c)
        expected2[((64+y)*1024+64+x)*4+c]=37;
    CHECK(atlas.read(fresh,1024,512)==expected2 && state()==before && glGetError()==GL_NO_ERROR);
    atlas.shutdown();CHECK(atlas.draw(source,{a}) && state()==before);atlas.shutdown();
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glDeleteBuffers(2,buffers);glDeleteTextures(1,&source);
    simple_object();
    native_pass();
    SDL_GL_DestroyContext(context);SDL_DestroyWindow(window);SDL_Quit();
    std::puts("PASS: native sprite atlas, unowned/original preservation, frame refresh, bad descriptors, poisoned GL state and resource reset");
}
