#include "native_sprites_renderer.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"%d: %s (GL %x)\n",__LINE__,#x,glGetError());std::exit(1);}}while(0)
std::vector<GLint> state() {
    std::vector<GLint> out;
    for(GLenum key:{GL_ACTIVE_TEXTURE,GL_TEXTURE_BINDING_2D,GL_PIXEL_UNPACK_BUFFER_BINDING,GL_PIXEL_PACK_BUFFER_BINDING,
        GL_READ_FRAMEBUFFER_BINDING,GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_BUFFER,GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SWAP_BYTES,GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,
        GL_PACK_SKIP_ROWS,GL_PACK_SWAP_BYTES}){GLint v;glGetIntegerv(key,&v);out.push_back(v);}
    for(GLenum key:{GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_FRAMEBUFFER_SRGB,GL_RASTERIZER_DISCARD})out.push_back(glIsEnabled(key));
    return out;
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
    SDL_GL_DestroyContext(context);SDL_DestroyWindow(window);SDL_Quit();
    std::puts("PASS: native sprite atlas, unowned/original preservation, frame refresh, bad descriptors, poisoned GL state and resource reset");
}
