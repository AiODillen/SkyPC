#include <string>
#include <cstdlib>
#include "native_sprites_pass.hpp"
#include "OpenGLSupport.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

namespace eos::sprites {
std::atomic<int> smoothing{0};
namespace {
constexpr int widths[16]={8,16,8,8,16,32,8,8,32,32,16,8,64,64,32,8};
constexpr int heights[16]={8,8,16,8,16,8,32,8,32,16,32,8,64,32,64,8};
bool before(int d,uint64_t o,int e,uint64_t p){return d>e || (d==e && o<p);}
struct State {
    GLint program,vao,buffer,active,texture,sampler,unpack_buffer,unpack[5],depthfunc;
    GLboolean depthmask,caps[4];GLint polygon[2];
    static constexpr GLenum keys[5]={GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SWAP_BYTES};
    State(){
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&buffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);glActiveTexture(GL_TEXTURE0);glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);glGetIntegeri_v(GL_SAMPLER_BINDING,0,&sampler);glBindSampler(0,0);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack_buffer);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        for(int i=0;i<5;++i){glGetIntegerv(keys[i],&unpack[i]);glPixelStorei(keys[i],i?0:1);}
        caps[0]=glIsEnabled(GL_CULL_FACE);caps[1]=glIsEnabled(GL_BLEND);caps[2]=glIsEnabled(GL_DEPTH_TEST);caps[3]=glIsEnabled(GL_RASTERIZER_DISCARD);glGetIntegerv(GL_POLYGON_MODE,polygon);glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        glGetIntegerv(GL_DEPTH_FUNC,&depthfunc);glGetBooleanv(GL_DEPTH_WRITEMASK,&depthmask);
        glDisable(GL_CULL_FACE);glDisable(GL_RASTERIZER_DISCARD);glDisable(GL_BLEND);glEnable(GL_DEPTH_TEST);glDepthFunc(GL_LESS);glDepthMask(GL_TRUE);
    }
    ~State(){
        glUseProgram(program);glBindVertexArray(vao);glBindBuffer(GL_ARRAY_BUFFER,buffer);
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,texture);glBindSampler(0,sampler);glActiveTexture(active);
        for(int i=0;i<5;++i)glPixelStorei(keys[i],unpack[i]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack_buffer);
        for(int i=0;i<4;++i){const GLenum cap=i==0?GL_CULL_FACE:i==1?GL_BLEND:i==2?GL_DEPTH_TEST:GL_RASTERIZER_DISCARD;if(caps[i])glEnable(cap);else glDisable(cap);}
        glDepthFunc(depthfunc);glDepthMask(depthmask);glPolygonMode(GL_FRONT_AND_BACK,polygon[0]);
    }
};
const char* vs=R"(#version 330 core
layout(location=0) in vec2 position;
layout(location=1) in vec2 local;
layout(location=2) in vec4 geometry;
layout(location=3) in vec4 rotation;
layout(location=4) in vec4 mode;
layout(location=5) in vec2 priority;
uniform float extra;
out vec2 coord;
flat out vec4 geom,rot,flags;
flat out float bgprio;
void main(){
    gl_Position=vec4((position+vec2(extra,0))*2.0/vec2(256+2*extra,192)-1,(priority.x*128+priority.y)/512.0,1);
    coord=local;if(mode.z>0)coord-=geometry.zw*(mode.z==3?1.0:0.5);
    geom=geometry;rot=rotation;flags=mode;bgprio=priority.x;
})";
const char* fs=R"(#version 330 core
uniform sampler2D atlas;
uniform int smoothing;
in vec2 coord;
flat in vec4 geom,rot,flags;
flat in float bgprio;
layout(location=0) out vec4 colour;
layout(location=1) out vec4 metadata;
vec4 tex(ivec2 q){
    if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,ivec2(geom.zw))))return vec4(0);
    return texelFetch(atlas,ivec2(geom.xy)+q,0);
}
bool same(vec4 a,vec4 b){return (a.a==0.0&&b.a==0.0)||a==b;}
// EPX: one source texel is cut into four half texels; a corner is rounded when the two neighbours towards it agree
// and differ from the two opposite ones. Colours are only ever copied from neighbours, so the palette is kept.
vec4 epx(ivec2 cell){
    ivec2 s=ivec2(floor(vec2(cell)*0.5)),d=(cell-2*s)*2-1;
    vec4 P=tex(s);
    if(P.a==0.0)return P;
    vec4 N=tex(s+ivec2(0,d.y)),E=tex(s+ivec2(d.x,0)),S=tex(s-ivec2(0,d.y)),W=tex(s-ivec2(d.x,0));
    if(same(N,E)&&!same(E,S)&&!same(N,W))return N;
    return P;
}
vec4 grid(ivec2 c){return smoothing==2?epx(c):tex(c);}
void main(){
    vec2 p=coord;
    if(flags.z>0)p=vec2(dot(p,rot.xy),dot(p,rot.zw))/256.0+geom.zw*0.5;
    else{if(flags.x!=0)p.x=geom.z-p.x;if(flags.y!=0)p.y=geom.w-p.y;}
    vec2 fw=fwidth(p);
    if(flags.z>0&&(any(lessThan(p,vec2(0)))||any(greaterThanEqual(p,geom.zw))))discard;
    if(smoothing==0){
        colour=texelFetch(atlas,ivec2(geom.xy)+ivec2(p),0);if(colour.a==0)discard;
    }else{
        // sharp bilinear on the (half-texel for EPX) grid: flat inside a cell, one screen pixel of blend at the edges
        float k=smoothing==2?2.0:1.0;
        float w=clamp(max(fw.x,fw.y)*k,1.0/256.0,1.0);
        vec2 q=p*k-0.5,b=floor(q),f=clamp((fract(q)-0.5)/w+0.5,0.0,1.0);
        ivec2 c=ivec2(b);
        vec4 t00=grid(c),t10=grid(c+ivec2(1,0)),t01=grid(c+ivec2(0,1)),t11=grid(c+ivec2(1,1));
        float a00=t00.a*(1.0-f.x)*(1.0-f.y),a10=t10.a*f.x*(1.0-f.y),a01=t01.a*(1.0-f.x)*f.y,a11=t11.a*f.x*f.y;
        float a=a00+a10+a01+a11;
        if(a<0.5)discard;
        colour=vec4((t00.rgb*a00+t10.rgb*a10+t01.rgb*a01+t11.rgb*a11)/a,1.0);
    }
    metadata=vec4(flags.w==1?1.0/255.0:0,0,0,bgprio/255.0);
})";
unsigned shader(GLenum kind,const char* text){
    const auto s=glCreateShader(kind);glShaderSource(s,1,&text,nullptr);glCompileShader(s);GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char b[2048];glGetShaderInfoLog(s,sizeof b,nullptr,b);std::fprintf(stderr,"native sprite shader: %s\n",b);glDeleteShader(s);return 0;}return s;
}
}
namespace { // testing: EOS_SPRITE_WHY prints why groups stay original (or "native"), every 600 scenes
const bool why_trace=std::getenv("EOS_SPRITE_WHY")!=nullptr;
std::map<std::string,unsigned> why_counts;
void note_why(const char* reason){ if(why_trace) ++why_counts[reason]; }
}
NativeScene build_scene(Journal& journal,const ntr::SpriteLayerRequest& q,const std::array<Attributes,256>& actual,const std::set<uint32_t>& neutral_palettes) {
    if(why_trace){static unsigned n=0;if(++n%600==0){std::fprintf(stderr,"sprites WHY");for(auto& [k,v]:why_counts)std::fprintf(stderr," %s=%u",k.c_str(),v);std::fprintf(stderr,"\n");why_counts.clear();}}
    NativeScene scene;scene.extra=q.extra;if(q.legacy_hud || !q.assets || q.engine<0 || q.engine>1)return scene;
    for(unsigned i=0;i<128;++i)if(q.oam[i]!=actual[q.engine*128+i]){note_why("latched-oam");return scene;}
    const auto selected=journal.selected(q.engine,actual);
    const auto ordered=journal.ordered(q.engine,actual);
    std::map<unsigned,Journal::Ordered> byslot;for(const auto& o:ordered)byslot[o.slot]=o;
    std::map<std::pair<uint64_t,unsigned>,int> emitted;std::set<uint64_t> duplicate;
    for(const auto& o:ordered)if(o.ref && !emitted.emplace(std::make_pair(o.ref->group,o.ref->fragment),int(o.slot)).second)duplicate.insert(o.ref->group);
    std::set<uint32_t> pressure;
    for(auto id:selected)if(const auto* g=journal.group(id))for(const auto& f:g->fragments)
        if(f.completed && !f.emitted && f.result!=-2)pressure.insert(g->info);
    std::map<unsigned,int> compiled;for(const auto& s:q.sprites)compiled[s.slot]=s.index;
    for(auto id:selected) {
        const auto* g=journal.group(id);
        if(!g){note_why("no-group");continue;} if(g->simple)note_why("simple-selected"); if(duplicate.count(id)){note_why("duplicate");continue;} if(!g->selected_complete){note_why("incomplete");continue;}
        // Without owned WAN images (simple objects; WANs whose images stay resident in VRAM, e.g. effects whose first fragment has
        // no image index) the fragments' committed VRAM pixels are used, as the original draws them; past OAM's reach they come
        // from the same resolved tiles.
        // A WAN group whose own pixels differ from the committed ones (a palette effect) is tried again from VRAM.
        bool vram=g->simple || g->wan_images.size()!=g->fragments.size();
        if(vram && !g->simple)note_why(("vram:"+(g->wan_reason.empty()?std::string("not captured"):g->wan_reason)).c_str());
        const auto range=journal.range(g->info);if(!range){note_why("no-range");continue;}
        std::vector<NativeSprite> sprites;bool valid=true;
        for(int attempt=0;attempt<2;++attempt){
        if(attempt){if(vram || valid)break;vram=true;valid=true;sprites.clear();note_why("vram-retry");}
        const auto read=[&](uint32_t p,uint8_t* out,size_t n) {
            const uint32_t tb=q.engine?0x06600000:0x06400000,pb=0x05000200+q.engine*0x400;
            if(p>=tb && uint64_t(p-tb)+n<=q.assets->tiles.size()){std::copy_n(q.assets->tiles.data()+p-tb,n,out);return true;}
            if(p>=pb && uint64_t(p-pb)+n<=q.assets->palette.size()){std::copy_n(q.assets->palette.data()+p-pb,n,out);return true;}
            return false;
        };
        for(unsigned i=0;i<g->fragments.size();++i) {
            const auto& f=g->fragments[i];const auto& a=f.attributes;
            NativeSprite s;s.group=id;s.fragment=i;s.x=f.x;s.y=f.y;s.attributes=a;
            const unsigned size=(a[0]>>14)|((a[1]&0xc000)>>12);s.width=widths[size];s.height=heights[size];
            auto palette=q.assets->palette;
            const unsigned source_bank=f.wan[4]>>12,bank=a[2]>>12;
            const bool preserves_palette=!f.adjusted || ((f.adjustment[2]&0xf000)==0xf000 && !(f.adjustment[5]&0xf000));
            const bool has_emitted=std::any_of(g->fragments.begin(),g->fragments.end(),[](const Fragment& part){return part.emitted;});
            const bool ordinary=preserves_palette && !(a[0]&0x2000) && !(f.parameters[5]&255) && !(f.parameters[7]&0xff00) && !(f.wan[3]&0x400) &&
                                (g->palette_custom==0xff || g->palette_custom==(f.parameters[4]&255));
            if(!vram && neutral_palettes.count(g->palette_data) && ordinary && source_bank*64+64<=g->wan_palette.size()) {
                // The game's committed palette controller proves no colour effect is active. Native assets then
                // own their palette, independent of finite DS banks or a later actor reusing the same bank.
                auto owned=palette;bool committed=true;
                for(unsigned c=0;c<16;++c){const auto* p=&g->wan_palette[source_bank*64+c*4];
                    const uint16_t colour=(p[0]>>3)|uint16_t(p[1]>>3)<<5|uint16_t(p[2]>>3)<<10;
                    owned[(bank*16+c)*2]=uint8_t(colour);owned[(bank*16+c)*2+1]=uint8_t(colour>>8);
                    if(c)committed &= owned[(bank*16+c)*2]==palette[(bank*16+c)*2] && owned[(bank*16+c)*2+1]==palette[(bank*16+c)*2+1];}
                if(!has_emitted || pressure.count(g->info) || committed){palette=owned;s.owned_palette=true;}
            }
            std::string why;
            // (above or below the screen: nothing to draw; an original copy, if the game emitted one, stays as it is)
            if(f.y < -64 || f.y>=192){note_why("y-range-skipped");continue;}
            if(vram ? !pixels(read,q.dispcnt,q.engine,a,s.width,s.height,s.rgba,why,&q.assets->ext_palette)
                         : !wan_pixels(*g,i,q.dispcnt,palette,s.width,s.height,s.rgba,why,&q.assets->ext_palette)){note_why(((vram?"vram-pixels:":"wan-pixels:")+why).c_str());valid=false;break;}
            const auto original=emitted.find({id,i});
            if(f.emitted && original==emitted.end()){note_why("emitted-unmatched");valid=false;break;}
            if((a[0]&0x100) && !f.emitted) {
                bool witnessed=false;
                for(unsigned sibling=0;sibling<g->fragments.size();++sibling) {
                    const auto& other=g->fragments[sibling];
                    witnessed |= other.emitted && (other.attributes[0]&0x100) && ((other.attributes[1]>>9)&31)==((a[1]>>9)&31) && emitted.count({id,sibling});
                }
                if(!witnessed){note_why("affine-unwitnessed");valid=false;break;}
            }
            if(original!=emitted.end() && compiled.count(original->second)){s.original=compiled[original->second];if(q.sprites[s.original].attributes!=a){note_why("attributes");valid=false;break;}}
            if(f.emitted && !vram) {
                const auto read_owned=[&](uint32_t p,uint8_t* out,size_t n) {
                    const uint32_t tb=q.engine?0x06600000:0x06400000,pb=0x05000200+q.engine*0x400;
                    if(p>=tb && uint64_t(p-tb)+n<=q.assets->tiles.size()){std::copy_n(q.assets->tiles.data()+p-tb,n,out);return true;}
                    if(p>=pb && uint64_t(p-pb)+n<=palette.size()){std::copy_n(palette.data()+p-pb,n,out);return true;}
                    return false;
                };
                std::vector<uint8_t> committed;
                if(!pixels(read_owned,q.dispcnt,q.engine,a,s.width,s.height,committed,why,&q.assets->ext_palette) || committed!=s.rgba){note_why("committed-pixels");valid=false;break;}
            }
            if(a[0]&0x100)s.affine=q.affine[(a[1]>>9)&31];
            // Insertion needs a witnessed order for every original visible object.
            if(s.original<0)for(const auto& o:q.sprites) {
                const auto slot=unsigned(o.slot);
                if(slot>=range->first && slot<range->first+range->second && (!byslot.count(slot) || byslot[slot].depth<0 || !byslot[slot].order)){note_why("order-witness");valid=false;break;}
            }
            if(!valid)break;
            sprites.push_back(std::move(s));
        }
        }
        if(!valid)continue;
        note_why("native"); if(g->simple)note_why("simple-native");
        for(auto& s:sprites){if(s.original>=0)scene.suppress.push_back(s.original);scene.sprites.push_back(std::move(s));}
    }
    // Position extra native fragments between the unchanged ranks of the original compositor's objects.
    std::map<int,std::vector<size_t>> gaps;
    for(size_t i=0;i<scene.sprites.size();++i) {
        auto& s=scene.sprites[i];if(s.original>=0){s.rank=float(s.original);continue;}
        const auto* g=journal.group(s.group);const auto& f=g->fragments[s.fragment];const auto range=*journal.range(g->info);int gap=0;
        for(const auto& o:q.sprites){const auto slot=unsigned(o.slot);if(slot<range.first)++gap;else if(slot<range.first+range.second){const auto& key=byslot[slot];if(before(key.depth,key.order,f.depth,f.order))++gap;}}
        gaps[gap].push_back(i);
    }
    for(auto& [gap,indices]:gaps) {
        if(indices.size()>512)return {}; // retain enough D24 depth precision between original ranks
        std::sort(indices.begin(),indices.end(),[&](size_t a,size_t b){const auto& x=scene.sprites[a];const auto& y=scene.sprites[b];
            const auto* group_a=journal.group(x.group);const auto* group_b=journal.group(y.group);const auto first_a=journal.range(group_a->info)->first,first_b=journal.range(group_b->info)->first;
            if(first_a!=first_b)return first_a<first_b;
            const auto& f=group_a->fragments[x.fragment];const auto& g=group_b->fragments[y.fragment];return before(f.depth,f.order,g.depth,g.order);});
        for(size_t j=0;j<indices.size();++j) {
            const float t=float(j+1)/float(indices.size()+1);
            scene.sprites[indices[j]].rank=gap==0 ? -0.5f+t*0.5f : gap==int(q.sprites.size()) ? float(gap-1)+t*0.5f : float(gap-1)+t;
        }
    }
    return scene;
}
bool Pass::prepare(const NativeScene& scene) {
    prepared_=nullptr;vertices_=0;
    if(scene.sprites.empty() || scene.sprites.size()>4096 || !SDL_GL_GetCurrentContext() || !GLAD_GL_VERSION_3_3)return false;
    if(scene.extra<0 || scene.extra>16384)return false;
    for(const auto& s:scene.sprites)if(s.width<1 || s.width>64 || s.height<1 || s.height>64 || s.rgba.size()!=size_t(s.width*s.height*4))return false;
    State state;
    if(context_!=SDL_GL_GetCurrentContext()){program_=vao_=buffer_=texture_=0;context_=SDL_GL_GetCurrentContext();}
    GLint maxsize=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maxsize);
    if(maxsize<1024 || (scene.sprites.size()+15)/16*64>unsigned(maxsize))return false;
    if(!program_) {
        const auto v=shader(GL_VERTEX_SHADER,vs),f=shader(GL_FRAGMENT_SHADER,fs);if(!v || !f){if(v)glDeleteShader(v);if(f)glDeleteShader(f);return false;}
        program_=glCreateProgram();glAttachShader(program_,v);glAttachShader(program_,f);glLinkProgram(program_);glDeleteShader(v);glDeleteShader(f);
        GLint ok=0;glGetProgramiv(program_,GL_LINK_STATUS,&ok);if(!ok){glDeleteProgram(program_);program_=0;return false;}
        glGenVertexArrays(1,&vao_);glGenBuffers(1,&buffer_);glGenTextures(1,&texture_);
    }
    glBindTexture(GL_TEXTURE_2D,texture_);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1024,int((scene.sprites.size()+15)/16*64),0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    std::vector<float> vertices;vertices.reserve(scene.sprites.size()*6*18);
    constexpr int corners[6][2]={{0,1},{1,0},{1,1},{0,1},{0,0},{1,0}};
    for(size_t i=0;i<scene.sprites.size();++i) {
        const auto& s=scene.sprites[i];const auto& a=s.attributes;
        const int mode=(a[0]>>8)&3,scale=mode==3?2:1,bw=s.width*scale,bh=s.height*scale;
        glTexSubImage2D(GL_TEXTURE_2D,0,int(i%16)*64,int(i/16)*64,s.width,s.height,GL_RGBA,GL_UNSIGNED_BYTE,s.rgba.data());
        for(const auto& c:corners) {
            const float data[18]={float(s.x+c[0]*bw),float(s.y+c[1]*bh),float(c[0]*bw),float(c[1]*bh),float(i%16*64),float(i/16*64),float(s.width),float(s.height),
                float(s.affine[0]),float(s.affine[1]),float(s.affine[2]),float(s.affine[3]),float(!mode && (a[1]&0x1000)),float(!mode && (a[1]&0x2000)),float(mode),float((a[0]>>10)&3),float((a[2]>>10)&3),s.rank};
            vertices.insert(vertices.end(),data,data+18);
        }
    }
    glUseProgram(program_);glUniform1i(glGetUniformLocation(program_,"atlas"),0);glUniform1i(glGetUniformLocation(program_,"smoothing"),std::clamp(smoothing.load(),0,2));glUniform1f(glGetUniformLocation(program_,"extra"),float(scene.extra));
    glBindVertexArray(vao_);glBindBuffer(GL_ARRAY_BUFFER,buffer_);glBufferData(GL_ARRAY_BUFFER,vertices.size()*sizeof(float),vertices.data(),GL_STREAM_DRAW);
    const int sizes[6]={2,2,4,4,4,2},offsets[6]={0,2,4,8,12,16};
    for(unsigned i=0;i<6;++i){glEnableVertexAttribArray(i);glVertexAttribPointer(i,sizes[i],GL_FLOAT,GL_FALSE,18*sizeof(float),reinterpret_cast<void*>(uintptr_t(offsets[i]*sizeof(float))));}
    const auto error=glGetError();
    if(error!=GL_NO_ERROR){std::fprintf(stderr,"native sprite upload failed: GL %x\n",error);return false;}
    prepared_=&scene;vertices_=int(scene.sprites.size()*6);return true;
}
void Pass::draw(const NativeScene& scene) {
    if(prepared_!=&scene || !vertices_ || context_!=SDL_GL_GetCurrentContext())return;
    State state;glUseProgram(program_);glBindTexture(GL_TEXTURE_2D,texture_);glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES,0,vertices_);prepared_=nullptr;vertices_=0;
}
void Pass::shutdown(){if(context_==SDL_GL_GetCurrentContext()){if(program_)glDeleteProgram(program_);if(vao_)glDeleteVertexArrays(1,&vao_);if(buffer_)glDeleteBuffers(1,&buffer_);if(texture_)glDeleteTextures(1,&texture_);}program_=vao_=buffer_=texture_=0;context_=nullptr;prepared_=nullptr;vertices_=0;}
}
