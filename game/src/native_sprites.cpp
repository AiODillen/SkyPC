#include "native_sprites.hpp"
#include <algorithm>
#include <set>

namespace eos::sprites {
bool assemble(Fragment& f) {
    if(!f.tile_observed)return false;
    const auto& w=f.wan;const auto& p=f.parameters;
    Attributes a{uint16_t(w[2]&0xfcff),uint16_t(w[3]&0xf1ff),w[4]};
    if(f.adjusted)for(unsigned i=0;i<3;++i)a[i]=(a[i]&f.adjustment[i])|f.adjustment[i+3];
    f.x=int16_t((a[1]&511)+int16_t(p[0])-256);
    f.y=int16_t((w[2]&1023)+int16_t(p[1])-512);
    f.depth=std::clamp(int(p[3])+int8_t(w[1]>>8),0,319);
    a[0]=(a[0]&~0x20ffu)|(f.y&255)|((p[6]&1)<<13);
    a[1]=(a[1]&~511u)|(f.x&511);
    a[2]=(a[2]&~1023u)|(f.tile&1023);
    if(!(w[3]&0x400)) {
        unsigned pal=p[4]&255;
        if(!uint8_t(p[7]>>8))pal+=(a[2]>>12);
        a[2]=(a[2]&0xfff)|((pal&15)<<12);
    }
    a[2]=(a[2]&0xfff)|((((a[2]>>12)+(p[5]&255))&15)<<12);
    f.attributes=a;return true;
}
uint64_t Journal::begin(uint32_t actor,const std::array<uint8_t,124>& animation,uint32_t first) {
    if(groups_.size()>=2048)return 0;
    const auto id=++next_;Group g;g.id=id;g.actor=actor;g.first_fragment=first;g.animation=animation;groups_[id]=std::move(g);return id;
}
Group* Journal::group(uint64_t id){auto i=groups_.find(id);return i==groups_.end()?nullptr:&i->second;}
void Journal::end(uint64_t id) {
    auto* g=group(id);if(!g || g->fragments.empty() || g->fragments.size()>128)return;
    bool ok=g->first_fragment!=0,selected=ok;
    for(unsigned i=0;i<g->fragments.size();++i) {
        const auto& f=g->fragments[i];
        ok &= f.source==g->first_fragment+i*10 && f.emitted && f.verified && f.tile_observed;
        const bool last=bool(f.wan[3]&0x800)==(i+1==g->fragments.size());
        ok &= last;
        selected &= f.source==g->first_fragment+i*10 && f.tile_observed && f.completed && last &&
                    (!f.emitted || f.verified) && (f.result==0 || f.result==-1 || f.result==-2);
    }
    g->complete=ok;g->selected_complete=selected;
    if(g->info && (!batches_.count(g->info) ? batches_.size()<8 : true))batches_[g->info].pending.push_back(id);
}
void Journal::object(uint32_t info,unsigned index,std::optional<Reference> ref,const Attributes& attrs,int depth,uint64_t order) {
    if(index>=128)return;
    if(!batches_.count(info) && batches_.size()>=8)return;
    if(ref && ref->attributes!=attrs)ref.reset();
    if(index==0)batches_[info].logical={};
    batches_[info].logical[index]={ref,attrs,depth,order};
}
void Journal::grouping(uint32_t info){if(auto i=batches_.find(info);i!=batches_.end()) {
    i->second.grouped={};i->second.ready=std::move(i->second.pending);i->second.pending.clear();
}}
void Journal::grouped(uint32_t info,unsigned src,unsigned dst,const Attributes& attrs) {
    auto b=batches_.find(info);if(b==batches_.end() || src>=128 || dst>=128)return;
    auto tag=b->second.logical[src];if(tag.attributes!=attrs){tag.ref.reset();tag.depth=-1;tag.order=0;}
    tag.attributes=attrs;b->second.grouped[dst]=tag;
}
void Journal::commit(uint32_t info,unsigned first,const std::vector<Attributes>& attrs) {
    if(first>=256 || attrs.size()>128 || attrs.size()>256-first)return;
    auto b=batches_.find(info);
    for(unsigned i=0;i<attrs.size();++i) {
        Tag tag{};
        if(b!=batches_.end())tag=b->second.grouped[i];
        if(tag.attributes!=attrs[i]){tag.ref.reset();tag.depth=-1;tag.order=0;}
        tag.attributes=attrs[i];hardware_[first+i]=tag;submitted_attributes_[first+i]=attrs[i];
    }
    // A complete hardware transfer is the commit witness for this render batch, even for culled groups.
    if(b!=batches_.end()){b->second.submitted=b->second.ready;b->second.first=first;b->second.count=unsigned(attrs.size());}
}
std::vector<Journal::Ordered> Journal::ordered(unsigned engine,const std::array<Attributes,256>& actual) const {
    std::vector<Ordered> out;if(engine>1)return out;
    for(unsigned i=engine*128;i<(engine+1)*128;++i) {
        const auto& t=hardware_[i];
        if(((actual[i][0]>>8)&3)==2)continue;
        if(t.attributes!=actual[i])out.push_back({i%128,-1,0,{}});
        else out.push_back({i%128,t.depth,t.order,t.ref});
    }
    return out;
}
std::vector<uint64_t> Journal::selected(unsigned engine,const std::array<Attributes,256>& actual) const {
    std::vector<uint64_t> out;if(engine>1)return out;
    for(const auto& [_,batch]:batches_) {
        if(!batch.count || batch.first>=256 || batch.first/128!=engine || (batch.first+batch.count-1)/128!=engine)continue;
        bool exact=true;
        for(unsigned i=batch.first;i<batch.first+batch.count;++i)exact &= submitted_attributes_[i]==actual[i];
        if(exact)out.insert(out.end(),batch.submitted.begin(),batch.submitted.end());
    }
    return out;
}
std::optional<std::pair<unsigned,unsigned>> Journal::range(uint32_t info) const {
    const auto b=batches_.find(info);if(b==batches_.end() || !b->second.count || b->second.first>=256)return {};
    return std::make_pair(b->second.first%128,b->second.count);
}
std::vector<std::pair<unsigned,Reference>> Journal::owned(const std::array<Attributes,256>& attrs) const {
    std::vector<std::pair<unsigned,Reference>> out;
    std::map<uint64_t,std::vector<unsigned>> slots;
    for(unsigned i=0;i<256;++i) {
        const auto& tag=hardware_[i];if(tag.ref)slots[tag.ref->group].push_back(i);
    }
    for(const auto& [id,indices]:slots) {
        auto it=groups_.find(id);if(it==groups_.end() || !it->second.complete || indices.size()!=it->second.fragments.size())continue;
        std::set<unsigned> seen;bool ok=true;
        for(unsigned i:indices) {
            const auto& tag=hardware_[i];const auto& r=*tag.ref;
            ok &= r.fragment<it->second.fragments.size() && tag.attributes==attrs[i] && r.attributes==attrs[i] && seen.insert(r.fragment).second;
        }
        if(ok)for(unsigned i:indices)out.emplace_back(i,*hardware_[i].ref);
    }
    return out;
}
void Journal::collect() {
    std::set<uint64_t> keep;
    for(const auto& t:hardware_)if(t.ref)keep.insert(t.ref->group);
    // Logical/grouped references must remain valid until the next hardware transfer.
    for(const auto& [_,b]:batches_) {for(auto id:b.pending)keep.insert(id);for(auto id:b.ready)keep.insert(id);for(auto id:b.submitted)keep.insert(id);}
    for(const auto& [_,b]:batches_)for(const auto* list:{&b.logical,&b.grouped})for(const auto& t:*list)if(t.ref)keep.insert(t.ref->group);
    for(auto i=groups_.begin();i!=groups_.end();)if(!keep.count(i->first))i=groups_.erase(i);else ++i;
}
bool pixels(const Read& read,uint32_t dc,int engine,const Attributes& a,int width,int height,std::vector<uint8_t>& out,std::string& why,
            const std::vector<uint8_t>* ext) {
    const auto fail=[&](const char* s){why=s;out.clear();return false;};
    if(engine<0 || engine>1 || width<8 || width>64 || height<8 || height>64 || width%8 || height%8)return fail("invalid dimensions");
    if(((a[0]>>10)&3)>=2 || ((a[0]>>14)&3)==3 || (a[0]&0x1000))return fail("OBJ window/bitmap/mosaic/shape");
    const bool eight=a[0]&0x2000;
    const bool extended=eight && (dc&0x80000000);
    if(extended && (!ext || ext->size()!=16*256*2))return fail("extended OBJ palette");
    const unsigned base=(a[2]&1023)<<(dc&16 ? 5+((dc>>20)&3):5);
    const unsigned stride=dc&16 ? (width/8)*(eight?64:32):1024;
    const unsigned limit=engine?0x20000:0x40000;
    std::array<uint8_t,512> palette{};
    if(!read(0x05000200+engine*0x400,palette.data(),palette.size()))return fail("palette read");
    out.resize(width*height*4);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const unsigned off=base+(x/8)*(eight?64:32)+(y/8)*stride+(y%8)*(eight?8:4)+(eight?x%8:(x%8)/2);
        // Reject wrap instead of silently reading unrelated tile allocations.
        if(off>=limit)return fail("OBJ tile bounds");
        uint8_t value=0;if(!read((engine?0x06600000:0x06400000)+off,&value,1))return fail("tile read");
        const unsigned index=eight?value:((value>>((x&1)*4))&15);
        const unsigned pi=index+(eight?0:(a[2]>>12)*16);
        const uint16_t c=extended ? (*ext)[((a[2]>>12)*256+index)*2]|uint16_t((*ext)[((a[2]>>12)*256+index)*2+1])<<8 : palette[pi*2]|uint16_t(palette[pi*2+1])<<8;
        auto* dst=&out[(y*width+x)*4];
        const unsigned rgb[3]={(c&31)*2u,((c>>5)&31)*2u+(c>>15),((c>>10)&31)*2u};
        for(unsigned i=0;i<3;++i)dst[i]=uint8_t((rgb[i]*255+31)/63);
        dst[3]=index?255:0;
    }
    why.clear();return true;
}
}
