#include "native_world_renderer.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdio>

namespace eos::world {
namespace {
using Clock = std::chrono::steady_clock;
double ms(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now()-start).count(); }
// Every state changed by this diagnostic pass is restored, including pixel buffers/strides and sampler overrides.
struct GlScope {
    GLint program, vao, draw, read, active, polygon[2], viewport[4], unpack_buffer, pack_buffer;
    GLint tex[3], sampler[3], unpack[5], pack[4];
    GLboolean colour[4], enabled[9];
    static constexpr GLenum caps[9] = {GL_BLEND, GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE,
        GL_RASTERIZER_DISCARD, GL_FRAMEBUFFER_SRGB, GL_DITHER, GL_COLOR_LOGIC_OP};
    static constexpr GLenum up[5] = {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SWAP_BYTES};
    static constexpr GLenum pk[4] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_ROWS};
    GlScope() {
        glGetIntegerv(GL_CURRENT_PROGRAM,&program); glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active); glGetIntegerv(GL_VIEWPORT,viewport); glGetIntegerv(GL_POLYGON_MODE,polygon);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack_buffer); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack_buffer);
        glGetBooleani_v(GL_COLOR_WRITEMASK,0,colour);
        for (int i=0;i<9;++i) { enabled[i]=glIsEnabled(caps[i]); glDisable(caps[i]); }
        for (int i=0;i<3;++i) {
            glActiveTexture(GL_TEXTURE0+i); glGetIntegerv(GL_TEXTURE_BINDING_2D,&tex[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING,i,&sampler[i]); glBindSampler(i,0);
        }
        for (int i=0;i<5;++i) { glGetIntegerv(up[i],&unpack[i]); glPixelStorei(up[i],i==0?1:0); }
        for (int i=0;i<4;++i) { glGetIntegerv(pk[i],&pack[i]); glPixelStorei(pk[i],i==0?1:0); }
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0); glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        glColorMaski(0,true,true,true,true); glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
    }
    ~GlScope() {
        glUseProgram(program); glBindVertexArray(vao);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,draw); glBindFramebuffer(GL_READ_FRAMEBUFFER,read);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]); glPolygonMode(GL_FRONT_AND_BACK,polygon[0]);
        glColorMaski(0,colour[0],colour[1],colour[2],colour[3]);
        for (int i=0;i<9;++i) if(enabled[i]) glEnable(caps[i]); else glDisable(caps[i]);
        for (int i=0;i<3;++i) {
            glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,tex[i]); glBindSampler(i,sampler[i]);
        }
        glActiveTexture(active);
        for (int i=0;i<5;++i) glPixelStorei(up[i],unpack[i]);
        for (int i=0;i<4;++i) glPixelStorei(pk[i],pack[i]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack_buffer); glBindBuffer(GL_PIXEL_PACK_BUFFER,pack_buffer);
    }
};
constexpr const char* vs = R"(#version 330 core
void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0,1); }
)";
constexpr const char* fs = R"(#version 330 core
uniform usampler2D uMap;
uniform usampler2D uTiles;
uniform usampler2D uPalette;
uniform ivec2 uSize, uScroll;
uniform int uEight, uExtended;
out vec4 colour;
void main() {
    ivec2 p=(ivec2(gl_FragCoord.xy)+uScroll)%uSize;
    uint entry=texelFetch(uMap,p/8,0).r;
    int tile=int(entry&1023u);
    ivec2 q=p%8;
    if ((entry&1024u)!=0u) q.x=7-q.x;
    if ((entry&2048u)!=0u) q.y=7-q.y;
    uint index=texelFetch(uTiles,ivec2((tile%32)*8,(tile/32)*8)+q,0).r;
    int bank=int(entry>>12);
    int pal=int(index)+(uEight!=0 ? (uExtended!=0 ? bank*256 : 0) : bank*16);
    uint c=texelFetch(uPalette,ivec2(pal%256,pal/256),0).r;
    colour=vec4(vec3((c&31u)*2u,((c>>5)&31u)*2u+(c>>15),((c>>10)&31u)*2u)/63.0,index==0u?0.0:1.0);
}
)";
unsigned shader(GLenum kind, const char* text, std::string& error) {
    unsigned s=glCreateShader(kind); glShaderSource(s,1,&text,nullptr); glCompileShader(s);
    GLint ok=0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if (!ok) { char b[2048]; glGetShaderInfoLog(s,sizeof b,nullptr,b); error=b; glDeleteShader(s); return 0; }
    return s;
}
void params() {
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);
}
void png(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
    // Layer row zero represents game y=0; do not flip this like a final-window GL screenshot.
    auto* surface=SDL_CreateSurfaceFrom(w,h,SDL_PIXELFORMAT_RGBA32,const_cast<uint8_t*>(rgba.data()),w*4);
    if (surface) { if (!SDL_SavePNG(surface,path.c_str())) std::fprintf(stderr,"world PNG: %s\n",SDL_GetError()); SDL_DestroySurface(surface); }
}
size_t diff(const std::vector<uint8_t>& a,const std::vector<uint8_t>& b,unsigned& max_delta,bool payload=true) {
    size_t n=0;
    for (size_t i=0;i<a.size();i+=4) {
        bool different=false;
        for (int c=0;c<4;++c) {
            // Match the compositor's exact decoding, rather than adding a colour tolerance. The low two RGB bits
            // are UNORM conversion padding and can differ by one byte between GL implementations.
            const int shift=payload && c<3 ? 2 : 0;
            const unsigned d=unsigned(std::abs((int(a[i+c])>>shift)-(int(b[i+c])>>shift)));
            different|=d!=0; max_delta=std::max(max_delta,d);
        }
        n+=different;
    }
    return n;
}
}
bool Renderer::init(std::string& error) {
    if (program_) return true;
    if (!GLAD_GL_VERSION_3_3) { error="native world shadow requires GL 3.3"; return false; }
    const unsigned a=shader(GL_VERTEX_SHADER,vs,error), b=shader(GL_FRAGMENT_SHADER,fs,error);
    if (!a || !b) { if(a) glDeleteShader(a); if(b) glDeleteShader(b); return false; }
    program_=glCreateProgram(); glAttachShader(program_,a); glAttachShader(program_,b); glLinkProgram(program_);
    glDeleteShader(a); glDeleteShader(b);
    GLint ok=0; glGetProgramiv(program_,GL_LINK_STATUS,&ok);
    if(!ok) { error="native world shader link failed"; glDeleteProgram(program_); program_=0; return false; }
    glGenVertexArrays(1,&vao_); glGenTextures(3,inputs_); glGenTextures(2,outputs_); glGenFramebuffers(2,fb_);
    for(int i=0;i<3;++i) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,inputs_[i]); params(); }
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_,"uMap"),0); glUniform1i(glGetUniformLocation(program_,"uTiles"),1);
    glUniform1i(glGetUniformLocation(program_,"uPalette"),2);
    return true;
}
unsigned Renderer::draw(const Snapshot& s) {
    // Content was revalidated against this segment's committed source before this call. Reuse only identical assets.
    if (outputs_[0] && epoch_==s.epoch && width_==s.source.width && height_==s.source.height &&
        tiles_==s.tiles_generation && palette_==s.palette_generation && map_==s.map_generation) return outputs_[0];
    Comparison result;
    GlScope scope;
    if (!init(result.error)) return 0;
    const bool fresh=epoch_!=s.epoch;
    const auto upload=Clock::now();
    if(fresh || tiles_!=s.tiles_generation) {
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,inputs_[1]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R8UI,256,256,0,GL_RED_INTEGER,GL_UNSIGNED_BYTE,s.tiles.data());
        result.upload_bytes+=s.tiles.size();
    }
    if(fresh || palette_!=s.palette_generation) {
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,inputs_[2]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R16UI,256,16,0,GL_RED_INTEGER,GL_UNSIGNED_SHORT,s.palette.data());
        result.upload_bytes+=s.palette.size()*2;
    }
    if(fresh || map_!=s.map_generation) {
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,inputs_[0]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R16UI,s.source.width/8,s.source.height/8,0,GL_RED_INTEGER,GL_UNSIGNED_SHORT,s.map.data());
        result.upload_bytes+=s.map.size()*2;
    }
    if(width_!=s.source.width || height_!=s.source.height) {
        for(int i=0;i<2;++i) {
            glBindTexture(GL_TEXTURE_2D,outputs_[i]); params();
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,i?256:s.source.width,i?192:s.source.height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb_[i]); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,outputs_[i],0);
            if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) result.error="native world FBO incomplete";
        }
        width_=s.source.width; height_=s.source.height;
    }
    result.upload_cpu_ms=ms(upload);
    const auto draw=Clock::now();
    glUseProgram(program_); glBindVertexArray(vao_);
    for(int i=0;i<3;++i) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,inputs_[i]); }
    glUniform2i(glGetUniformLocation(program_,"uSize"),width_,height_);
    glUniform1i(glGetUniformLocation(program_,"uEight"),s.eight_bit); glUniform1i(glGetUniformLocation(program_,"uExtended"),s.extended);
    for(int i=0;i<1;++i) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb_[i]); glViewport(0,0,i?256:width_,i?192:height_);
        glUniform2i(glGetUniformLocation(program_,"uScroll"),i?((s.scroll_x%width_+width_)%width_):0,i?((s.scroll_y%height_+height_)%height_):0);
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    result.draw_cpu_ms=ms(draw);
    if (!result.error.empty()) { width_=height_=0; return 0; }
    epoch_=s.epoch; tiles_=s.tiles_generation; palette_=s.palette_generation; map_=s.map_generation;
    return outputs_[0];
}
Comparison Renderer::compare(const Snapshot& s,const std::string& prefix) {
    Comparison result;
    GlScope scope;
    if(!init(result.error)) return result;
    const bool fresh=epoch_!=s.epoch;
    GLuint query[3]; glGenQueries(3,query); glQueryCounter(query[0],GL_TIMESTAMP);
    const auto upload=Clock::now();
    if(fresh || tiles_!=s.tiles_generation) {
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,inputs_[1]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R8UI,256,256,0,GL_RED_INTEGER,GL_UNSIGNED_BYTE,s.tiles.data());
        result.upload_bytes+=s.tiles.size();
    }
    if(fresh || palette_!=s.palette_generation) {
        glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,inputs_[2]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R16UI,256,16,0,GL_RED_INTEGER,GL_UNSIGNED_SHORT,s.palette.data());
        result.upload_bytes+=s.palette.size()*2;
    }
    if(fresh || map_!=s.map_generation) {
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,inputs_[0]);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R16UI,s.source.width/8,s.source.height/8,0,GL_RED_INTEGER,GL_UNSIGNED_SHORT,s.map.data());
        result.upload_bytes+=s.map.size()*2;
    }
    if(width_!=s.source.width || height_!=s.source.height) {
        for(int i=0;i<2;++i) {
            glBindTexture(GL_TEXTURE_2D,outputs_[i]); params();
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,i?256:s.source.width,i?192:s.source.height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb_[i]); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,outputs_[i],0);
            if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) result.error="native world FBO incomplete";
        }
        width_=s.source.width; height_=s.source.height;
    }
    result.upload_cpu_ms=ms(upload); glQueryCounter(query[1],GL_TIMESTAMP);
    const auto draw=Clock::now();
    glUseProgram(program_); glBindVertexArray(vao_);
    for(int i=0;i<3;++i) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,inputs_[i]); }
    glUniform2i(glGetUniformLocation(program_,"uSize"),width_,height_);
    glUniform1i(glGetUniformLocation(program_,"uEight"),s.eight_bit); glUniform1i(glGetUniformLocation(program_,"uExtended"),s.extended);
    for(int i=0;i<2;++i) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fb_[i]); glViewport(0,0,i?256:width_,i?192:height_);
        glUniform2i(glGetUniformLocation(program_,"uScroll"),i?((s.scroll_x%width_+width_)%width_):0,i?((s.scroll_y%height_+height_)%height_):0);
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    result.draw_cpu_ms=ms(draw); glQueryCounter(query[2],GL_TIMESTAMP);
    const auto read=Clock::now();
    std::vector<uint8_t> native(size_t(width_*height_*4)), viewport(256*192*4), reference(native.size()), refview(viewport.size());
    glBindFramebuffer(GL_READ_FRAMEBUFFER,fb_[0]); glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0,0,width_,height_,GL_RGBA,GL_UNSIGNED_BYTE,native.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER,fb_[1]); glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0,0,256,192,GL_RGBA,GL_UNSIGNED_BYTE,viewport.data());
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,s.source.texture);
    // Synthetic tests can omit an original layer and still compare the shader to the CPU oracle.
    if(s.source.texture) glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,reference.data());
    else reference=raster(s,false);
    for(int y=0;y<192;++y) for(int x=0;x<256;++x) {
        const int sx=((x+s.scroll_x)%width_+width_)%width_, sy=((y+s.scroll_y)%height_+height_)%height_;
        std::copy_n(reference.data()+(sy*width_+sx)*4,4,refview.data()+(y*256+x)*4);
    }
    result.readback_ms=ms(read);
    GLuint64 times[3]; for(int i=0;i<3;++i) glGetQueryObjectui64v(query[i],GL_QUERY_RESULT,&times[i]); glDeleteQueries(3,query);
    result.upload_gpu_ms=double(times[1]-times[0])/1e6; result.draw_gpu_ms=double(times[2]-times[1])/1e6;
    const auto verify=Clock::now();
    result.atlas_pixels=size_t(width_*height_); result.viewport_pixels=256*192;
    result.atlas_mismatch=diff(native,reference,result.max_delta); result.viewport_mismatch=diff(viewport,refview,result.max_delta);
    result.oracle_mismatch=diff(native,raster(s,false),result.max_delta);
    result.raw_atlas_mismatch=diff(native,reference,result.raw_max_delta,false);
    result.verification_cpu_ms=ms(verify);
    result.gpu_payload_bytes=s.tiles.size()+s.palette.size()*2+s.map.size()*2+native.size()+viewport.size();
    result.snapshot_bytes=sizeof(Snapshot)+s.map.capacity()*sizeof(uint16_t);
    result.audit_cpu_payload_peak_bytes=3*native.size()+2*viewport.size(); // buffers + temporary CPU oracle/diff; excludes PNG/driver internals
    if(!prefix.empty()) {
        png(prefix+"-native.png",native,width_,height_); png(prefix+"-original.png",reference,width_,height_);
        png(prefix+"-viewport.png",viewport,256,192); png(prefix+"-reference-viewport.png",refview,256,192);
        std::vector<uint8_t> difference(native.size());
        for(size_t i=0;i<difference.size();i+=4) {
            const int alpha_delta=std::abs(int(native[i+3])-int(reference[i+3]));
            for(int c=0;c<3;++c) difference[i+c]=uint8_t(std::max(alpha_delta,4*std::abs((int(native[i+c])>>2)-(int(reference[i+c])>>2))));
            difference[i+3]=255;
        }
        png(prefix+"-diff.png",difference,width_,height_);
    }
    epoch_=s.epoch; tiles_=s.tiles_generation; palette_=s.palette_generation; map_=s.map_generation;
    return result;
}
void Renderer::shutdown() {
    if(!program_) return;
    glDeleteProgram(program_); glDeleteVertexArrays(1,&vao_); glDeleteTextures(3,inputs_);
    glDeleteTextures(2,outputs_); glDeleteFramebuffers(2,fb_);
    program_=vao_=0; std::fill_n(inputs_,3,0); std::fill_n(outputs_,2,0); std::fill_n(fb_,2,0);
    width_=height_=0; epoch_=tiles_=palette_=map_=0;
}
}
