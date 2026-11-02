#include "native_sprites_renderer.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <array>
#include <set>

namespace eos::sprites {
namespace {
// Only transfer/upload state changes here. Never alter the original atlas or the compositor's GL state.
struct UploadScope {
    GLint active,tex,unpack_buffer,pack_buffer,read,draw,readbuf,unpack[5],pack[5];
    static constexpr GLenum up[5]={GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SWAP_BYTES};
    static constexpr GLenum pk[5]={GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_SWAP_BYTES};
    UploadScope(){
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);glGetIntegerv(GL_TEXTURE_BINDING_2D,&tex);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack_buffer);glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack_buffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);glGetIntegerv(GL_READ_BUFFER,&readbuf);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        for(int i=0;i<5;++i){glGetIntegerv(up[i],&unpack[i]);glGetIntegerv(pk[i],&pack[i]);glPixelStorei(up[i],i?0:1);glPixelStorei(pk[i],i?0:1);}
    }
    ~UploadScope(){
        glBindFramebuffer(GL_READ_FRAMEBUFFER,read);glReadBuffer(readbuf);glBindFramebuffer(GL_DRAW_FRAMEBUFFER,draw);
        glActiveTexture(active);glBindTexture(GL_TEXTURE_2D,tex);
        for(int i=0;i<5;++i){glPixelStorei(up[i],unpack[i]);glPixelStorei(pk[i],pack[i]);}
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack_buffer);glBindBuffer(GL_PIXEL_PACK_BUFFER,pack_buffer);
    }
};
}
std::vector<uint8_t> Atlas::read(unsigned texture,int width,int height) {
    if(!texture || width<1 || height<1 || width>4096 || height>4096)return {};
    UploadScope scope;std::vector<uint8_t> out(size_t(width)*height*4);
    glBindTexture(GL_TEXTURE_2D,texture);
    GLint w=0,h=0;glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&w);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&h);
    if(w!=width || h!=height)return {};
    glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,out.data());return out;
}
unsigned Atlas::draw(unsigned original,const std::vector<AtlasImage>& images) {
    if(!original || images.empty() || !SDL_GL_GetCurrentContext())return 0;
    std::set<int> seen;
    for(const auto& i:images)if(i.index<0 || i.index>=128 || !seen.insert(i.index).second || i.width<1 || i.width>64 ||
        i.height<1 || i.height>64 || i.rgba.size()!=size_t(i.width*i.height*4))return 0;
    UploadScope scope;
    if(context_!=SDL_GL_GetCurrentContext()){texture_=framebuffer_=0;context_=SDL_GL_GetCurrentContext();}
    if(original==texture_)return 0;
    glBindTexture(GL_TEXTURE_2D,original);
    GLint w=0,h=0;glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&w);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&h);
    if(w!=1024 || h!=512)return 0;
    if(!texture_) {
        glGenTextures(1,&texture_);glBindTexture(GL_TEXTURE_2D,texture_);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1024,512,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);glGenFramebuffers(1,&framebuffer_);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffer_);glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,original,0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return 0;
    glBindTexture(GL_TEXTURE_2D,texture_);glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,1024,512);
    for(const auto& i:images)glTexSubImage2D(GL_TEXTURE_2D,0,(i.index&15)*64,(i.index>>4)*64,i.width,i.height,GL_RGBA,GL_UNSIGNED_BYTE,i.rgba.data());
    return glGetError()==GL_NO_ERROR ? texture_ : 0;
}
void Atlas::shutdown() {
    if(context_==SDL_GL_GetCurrentContext()){if(texture_)glDeleteTextures(1,&texture_);if(framebuffer_)glDeleteFramebuffers(1,&framebuffer_);}
    texture_=framebuffer_=0;context_=nullptr;
}
}
