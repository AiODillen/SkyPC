#include "native_ui_draw.hpp"
#include <algorithm>
namespace eos::native_ui {
void OamTracker::reset(){batches_.clear();hardware_={};}
void OamTracker::object(uint32_t info,unsigned index,std::optional<Key> owner,const OamAttributes& attrs) {
    if(index>=128)return;
    if(!batches_.count(info) && batches_.size()>=8){reset();}
    auto& b=batches_[info];if(index==0)b.logical={};
    b.logical[index]={owner,attrs};
}
void OamTracker::begin_group(uint32_t info) {
    auto it=batches_.find(info);if(it!=batches_.end())it->second.grouped={};
}
void OamTracker::group(uint32_t info,unsigned source,unsigned destination,const OamAttributes& attrs) {
    auto it=batches_.find(info);if(it==batches_.end() || source>=128 || destination>=128)return;
    auto& b=it->second;const auto& tag=b.logical[source];
    b.grouped[destination]={tag.attributes==attrs ? tag.owner : std::nullopt,attrs};
}
void OamTracker::commit(uint32_t info,unsigned first,const std::vector<OamAttributes>& attrs) {
    if(first>=256 || attrs.size()>256-first)return;
    auto it=batches_.find(info);
    for(size_t i=0;i<attrs.size();++i) {
        auto& dst=hardware_[first+i];dst={};
        if(it!=batches_.end() && i<128) {
            const auto& src=it->second.grouped[i];
            if(src.attributes==attrs[i])dst=src;
        }
    }
}
std::vector<OamPass> OamTracker::evidence(const Key& key) const {
    std::vector<OamPass> out;
    for(unsigned i=0;i<hardware_.size();++i)if(hardware_[i].owner==key)
        out.push_back({uint16_t(i),hardware_[i].attributes});
    return out;
}
bool DrawScopes::push(uint64_t id,Scope scope) {
    if(!id || (!contexts_.count(id) && contexts_.size()>=128))return false;
    auto& c=contexts_[id];
    if(c.overflow || c.stack.size()>=16){++c.overflow;return false;}
    c.stack.push_back(std::move(scope));return true;
}
void DrawScopes::pop(uint64_t id,uint32_t kind,uint32_t source) {
    auto it=contexts_.find(id);if(it==contexts_.end())return;
    auto& c=it->second;
    if(c.overflow){--c.overflow;return;}
    if(c.stack.empty() || c.stack.back().kind!=kind || c.stack.back().source!=source){contexts_.erase(it);return;}
    c.stack.pop_back();
    if(c.stack.empty())contexts_.erase(it);
}
std::optional<DrawScopes::Scope> DrawScopes::top(uint64_t id,uint32_t kind) const {
    auto it=contexts_.find(id);
    if(it==contexts_.end() || it->second.overflow || it->second.stack.empty() || it->second.stack.back().kind!=kind)return {};
    return it->second.stack.back();
}
void DrawTracker::reset(){pairs_={};gpu_={};frame_={};++build_;}
void DrawTracker::begin_build(){pairs_={};++build_;}
bool DrawTracker::bind(unsigned index,const Key& key,const std::array<uint8_t,128>& bytes) {
    if(index>=pairs_.size() || key.slot>=20)return false;
    auto& p=pairs_[index];
    if(p.bound){p.owner.reset();return false;} // A duplicate copy at one queue index is not a proven owner.
    p.bound=true;p.owner=key;p.bytes=bytes;return true;
}
std::optional<Key> DrawTracker::pair_owner(unsigned index) const {return index<pairs_.size() ? pairs_[index].owner : std::nullopt;}
DrawEvidence& DrawTracker::frame(const Key& key) {
    auto& f=frame_[key.slot];if(f.owner!=key){f={};f.owner=key;}return f.data;
}
bool DrawTracker::submit(unsigned index,unsigned part,const Key& key,const std::array<uint8_t,64>& bytes) {
    if(index>=20 || part>=2 || key.slot>=20)return false;
    const auto& p=pairs_[index];
    if(p.owner!=key || !std::equal(bytes.begin(),bytes.end(),p.bytes.begin()+part*64))return false;
    auto& f=frame(key);
    if(f.passes.size()>=64){f.unsupported=true;return false;}
    f.passes.push_back({build_,uint8_t(index),uint8_t(part),bytes});return true;
}
void DrawTracker::cursor(const Key& key,const std::array<uint8_t,40>& bytes) {
    if(key.slot>=20)return;
    auto& f=frame(key);++f.cursor_calls;f.cursor=bytes;
}
void DrawTracker::display(const Key& key){if(key.slot<20)++frame(key).cursor_displays;}
void DrawTracker::clear_gpu(unsigned index) {if(index==0)gpu_={};if(index<gpu_.size())gpu_[index]={};}
void DrawTracker::queued(unsigned index,uint32_t address,const Key& key,const std::array<uint8_t,40>& bytes) {
    if(index>=gpu_.size() || key.slot>=20)return;
    gpu_[index]={key,address,bytes};++frame(key).cursor_queued;
}
std::optional<Key> DrawTracker::gpu_owner(unsigned index) const {return index<gpu_.size() ? gpu_[index].owner : std::nullopt;}
bool DrawTracker::rendered(unsigned index,uint32_t address,const Key& key,const std::array<uint8_t,40>& bytes) {
    if(index>=gpu_.size() || key.slot>=20)return false;
    const auto& g=gpu_[index];if(g.owner!=key || g.address!=address || g.bytes!=bytes)return false;
    auto& f=frame(key);++f.cursor_rendered;
    if(f.cursor_textures.size()<8)f.cursor_textures.push_back(bytes);else f.unsupported=true;
    return true;
}
void DrawTracker::oam(const Key& key){if(key.slot<20)++frame(key).cursor_oam;}
DrawEvidence DrawTracker::evidence(const Key& key) const {return key.slot<20 && frame_[key.slot].owner==key ? frame_[key.slot].data : DrawEvidence{};}
void DrawTracker::end_frame(){frame_={};}
}
