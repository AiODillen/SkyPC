#include "world_fixture.hpp"
#include "native_world_renderer.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"%d: %s (GL error %x)\n",__LINE__,#x,glGetError()); std::exit(1); } } while(0)
static std::vector<GLint> state() {
    std::vector<GLint> s;
    for(auto p:{GL_CURRENT_PROGRAM,GL_VERTEX_ARRAY_BINDING,GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_FRAMEBUFFER_BINDING,
        GL_ACTIVE_TEXTURE,GL_PIXEL_UNPACK_BUFFER_BINDING,GL_PIXEL_PACK_BUFFER_BINDING,GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SWAP_BYTES,GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS}) {
        GLint v; glGetIntegerv(p,&v); s.push_back(v);
    }
    GLint v[4]; glGetIntegerv(GL_VIEWPORT,v); s.insert(s.end(),v,v+4);
    glGetIntegerv(GL_POLYGON_MODE,v); s.insert(s.end(),v,v+2);
    GLboolean colour[4]; glGetBooleani_v(GL_COLOR_WRITEMASK,0,colour); for(auto c:colour) s.push_back(c);
    for(auto cap:{GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_STENCIL_TEST,GL_CULL_FACE,GL_RASTERIZER_DISCARD,GL_FRAMEBUFFER_SRGB,GL_DITHER,GL_COLOR_LOGIC_OP}) s.push_back(glIsEnabled(cap));
    GLint active; glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    for(int i=0;i<3;++i) {
        glActiveTexture(GL_TEXTURE0+i); GLint t,b; glGetIntegerv(GL_TEXTURE_BINDING_2D,&t); glGetIntegeri_v(GL_SAMPLER_BINDING,i,&b);
        s.push_back(t); s.push_back(b);
    }
    glActiveTexture(active); return s;
}
int main() {
    if(!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr,"SKIP: %s\n",SDL_GetError()); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window* window=SDL_CreateWindow("world GL test",96,96,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
    SDL_GLContext context=window?SDL_GL_CreateContext(window):nullptr;
    if(!context || !gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) { std::fprintf(stderr,"SKIP: GL unavailable\n"); SDL_Quit(); return 77; }
    WorldFixture f; eos::world::Model model; auto snapshot=f.capture(model); CHECK(snapshot);
    auto source=*snapshot;
    auto reference=eos::world::raster(source,false);
    reference[4*17]^=4; // corrupt a compositor-consumed colour bit, not UNORM padding
    GLuint original; glGenTextures(1,&original); glBindTexture(GL_TEXTURE_2D,original);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,512,256,0,GL_RGBA,GL_UNSIGNED_BYTE,reference.data());
    source.source.texture=original;
    auto padding_only=reference; padding_only[4*17]^=4; padding_only[4*17]^=1;
    GLuint padding_texture; glGenTextures(1,&padding_texture); glBindTexture(GL_TEXTURE_2D,padding_texture);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,512,256,0,GL_RGBA,GL_UNSIGNED_BYTE,padding_only.data());

    GLuint sentinel, vao, fb, buffers[2], sampler;
    glGenTextures(1,&sentinel); glGenVertexArrays(1,&vao); glBindVertexArray(vao);
    glGenFramebuffers(1,&fb); glBindFramebuffer(GL_FRAMEBUFFER,fb);
    glGenBuffers(2,buffers);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,buffers[0]); glBufferData(GL_PIXEL_UNPACK_BUFFER,64,nullptr,GL_STATIC_DRAW);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,buffers[1]); glBufferData(GL_PIXEL_PACK_BUFFER,64,nullptr,GL_STATIC_DRAW);
    glGenSamplers(1,&sampler); glSamplerParameteri(sampler,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    for(int i=0;i<3;++i) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,sentinel); glBindSampler(i,sampler); }
    glActiveTexture(GL_TEXTURE7); glViewport(5,7,61,67); glScissor(2,3,1,1); glPolygonMode(GL_FRONT_AND_BACK,GL_LINE);
    glColorMaski(0,false,true,false,true);
    for(auto p:{GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS}) glPixelStorei(p,13);
    glPixelStorei(GL_UNPACK_SWAP_BYTES,1);
    for(auto cap:{GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_STENCIL_TEST,GL_CULL_FACE,GL_RASTERIZER_DISCARD,GL_FRAMEBUFFER_SRGB,GL_COLOR_LOGIC_OP}) glEnable(cap);
    CHECK(glGetError()==GL_NO_ERROR);
    const auto before=state();
    eos::world::Renderer renderer;
    const auto visible=renderer.draw(source);
    CHECK(visible && visible!=original && state()==before && glGetError()==GL_NO_ERROR);
    // Production draw restores the poisoned caller state and independently resolves changed assets.
    const auto mismatch=renderer.compare(source);
    std::fprintf(stderr,"GL layer check: atlas=%zu viewport=%zu oracle=%zu delta=%u raw=%zu raw_delta=%u error=%s\n",
        mismatch.atlas_mismatch,mismatch.viewport_mismatch,mismatch.oracle_mismatch,mismatch.max_delta,
        mismatch.raw_atlas_mismatch,mismatch.raw_max_delta,mismatch.error.c_str());
    CHECK(mismatch.error.empty() && mismatch.atlas_mismatch==1 && mismatch.viewport_mismatch==1 && mismatch.oracle_mismatch==0);
    CHECK(state()==before && glGetError()==GL_NO_ERROR);
    auto padding_source=source; padding_source.source.texture=padding_texture;
    const auto padding=renderer.compare(padding_source);
    CHECK(padding.match() && padding.raw_atlas_mismatch>0 && state()==before); // ignored low RGB bits are reported separately
    const auto match=renderer.compare(*snapshot);
    CHECK(match.match() && match.upload_bytes==0);
    CHECK(state()==before && glGetError()==GL_NO_ERROR);
    f.colour(7,0x7FFF); const auto changed=f.capture(model);
    const auto palette=renderer.compare(*changed);
    CHECK(palette.match() && palette.upload_bytes==8192 && state()==before);
    const auto new_epoch=f.capture(model,77);
    const auto reowned=renderer.compare(*new_epoch);
    CHECK(reowned.match() && reowned.upload_bytes>8192 && state()==before);
    renderer.shutdown();
    const auto rebuilt=renderer.compare(*new_epoch); CHECK(rebuilt.match() && rebuilt.upload_bytes>8192 && state()==before);
    renderer.shutdown();
    // The original source remains byte-identical; shadow comparison never writes it.
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0); glPixelStorei(GL_PACK_ROW_LENGTH,0); glPixelStorei(GL_PACK_SKIP_PIXELS,0); glPixelStorei(GL_PACK_SKIP_ROWS,0);
    glBindTexture(GL_TEXTURE_2D,original); std::vector<uint8_t> after(reference.size()); glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,after.data());
    CHECK(after==reference);
    const auto production=renderer.draw(*new_epoch);
    CHECK(production && production!=original);
    glBindTexture(GL_TEXTURE_2D,production);
    glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,after.data());
    const auto oracle=eos::world::raster(*new_epoch,false);
    for(size_t i=0;i<after.size();++i) CHECK((after[i]>>(i%4==3?0:2))==(oracle[i]>>(i%4==3?0:2)));
    renderer.shutdown();
    glDeleteTextures(1,&original); glDeleteTextures(1,&padding_texture); glDeleteTextures(1,&sentinel); glDeleteFramebuffers(1,&fb); glDeleteBuffers(2,buffers);
    glDeleteSamplers(1,&sampler); glDeleteVertexArrays(1,&vao);
    SDL_GL_DestroyContext(context); SDL_DestroyWindow(window); SDL_Quit();
    std::puts("PASS: native GL/CPU oracle, layer mismatch detection, content cache, context reset and full GL state restoration");
}
