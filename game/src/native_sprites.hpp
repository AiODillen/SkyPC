#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace eos::sprites {
using Attributes=std::array<uint16_t,3>;
struct Fragment {
    uint32_t source=0, control=0;
    std::array<uint16_t,5> wan{};
    std::array<uint16_t,8> parameters{};
    std::array<uint16_t,6> adjustment{};
    bool adjusted=false, tile_observed=false, emitted=false, verified=false;
    uint16_t tile=0;
    int x=0,y=0,depth=0;
    Attributes attributes{};
};
// Passive reconstruction from the selected WAN fragment and existing tile resolver result.
// Coordinates stay signed until the compositor; the packed copies are used only as commit witnesses.
bool assemble(Fragment&);
struct Camera {uint32_t owner=0;int x=0,y=0;bool valid=false;};
struct Group {
    uint64_t id=0;
    uint32_t actor=0, first_fragment=0;
    std::array<uint8_t,124> animation{};
    std::vector<Fragment> fragments;
    bool complete=false;
    Camera camera;
    int anchor_x=0,anchor_y=0;
};
struct Reference {uint64_t group=0;unsigned fragment=0;Attributes attributes{};};
class Journal {
public:
    uint64_t begin(uint32_t actor,const std::array<uint8_t,124>& animation,uint32_t first);
    Group* group(uint64_t);
    void end(uint64_t);
    void object(uint32_t info,unsigned index,std::optional<Reference>,const Attributes&);
    void grouping(uint32_t info);
    void grouped(uint32_t info,unsigned source,unsigned destination,const Attributes&);
    void commit(uint32_t info,unsigned first,const std::vector<Attributes>&);
    std::vector<std::pair<unsigned,Reference>> owned(const std::array<Attributes,256>&) const;
    const std::map<uint64_t,Group>& groups() const {return groups_;}
    void collect();
    void reset(){groups_.clear();batches_.clear();hardware_={};++next_;}
private:
    struct Tag {std::optional<Reference> ref;Attributes attributes{};};
    struct Batch {std::array<Tag,128> logical{},grouped{};};
    uint64_t next_=0;
    std::map<uint64_t,Group> groups_;
    std::map<uint32_t,Batch> batches_;
    std::array<Tag,256> hardware_{};
};
using Read=std::function<bool(uint32_t,uint8_t*,size_t)>;
// Raw untransformed fragment image; flip/affine/blend/order remain compositor responsibilities.
bool pixels(const Read&,uint32_t dispcnt,int engine,const Attributes&,int width,int height,std::vector<uint8_t>& rgba,std::string& reason);
}
