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
    bool adjusted=false, tile_observed=false, emitted=false, verified=false, completed=false;
    int result=0;
    uint64_t order=0;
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
    bool complete=false, selected_complete=false;
    uint32_t info=0, image_header=0, palette_data=0;
    uint8_t palette_custom=0xff;
    uint16_t image_count=0, wan_type=0xffff;
    std::vector<std::vector<uint8_t>> wan_images;
    std::vector<uint16_t> wan_base_tiles;
    std::vector<uint8_t> wan_palette;
    size_t owned_bytes=0;
    std::string wan_reason;
    Camera camera;
    int anchor_x=0,anchor_y=0;
    // One object added without a WAN fragment (AddSimpleObjToOam: shadows), with the true position the game computed before
    // OAM's 9-bit x; drawn from its committed VRAM pixels.
    bool simple=false;
};
struct Reference {uint64_t group=0;unsigned fragment=0;Attributes attributes{};};
class Journal {
public:
    uint64_t begin(uint32_t actor,const std::array<uint8_t,124>& animation,uint32_t first);
    Group* group(uint64_t);
    void end(uint64_t);
    void object(uint32_t info,unsigned index,std::optional<Reference>,const Attributes&,int depth=-1,uint64_t order=0);
    struct Ordered {unsigned slot=0;int depth=-1;uint64_t order=0;std::optional<Reference> ref;};
    std::vector<Ordered> ordered(unsigned engine,const std::array<Attributes,256>&) const;
    std::vector<uint64_t> selected(unsigned engine,const std::array<Attributes,256>&) const;
    std::optional<std::pair<unsigned,unsigned>> range(uint32_t info) const;
    void grouping(uint32_t info);
    void grouped(uint32_t info,unsigned source,unsigned destination,const Attributes&);
    void commit(uint32_t info,unsigned first,const std::vector<Attributes>&);
    std::vector<std::pair<unsigned,Reference>> owned(const std::array<Attributes,256>&) const;
    const std::map<uint64_t,Group>& groups() const {return groups_;}
    void collect();
    void reset(){groups_.clear();batches_.clear();hardware_={};submitted_attributes_={};++next_;}
private:
    struct Tag {std::optional<Reference> ref;Attributes attributes{};int depth=-1;uint64_t order=0;};
    struct Batch {std::array<Tag,128> logical{},grouped{};std::vector<uint64_t> pending,ready,submitted;unsigned first=256,count=0;};
    std::array<Attributes,256> submitted_attributes_{};
    uint64_t next_=0;
    std::map<uint64_t,Group> groups_;
    std::map<uint32_t,Batch> batches_;
    std::array<Tag,256> hardware_{};
};
using Read=std::function<bool(uint32_t,uint8_t*,size_t)>;
// Bounded WAN byte-assembly ownership for groups without committed OBJ allocations.
bool capture_wan(Group&,const Read&,size_t budget);
// `ext`: the extended OBJ palettes (SpriteAssets::ext_palette) for 8bpp fragments when DISPCNT bit 31 is set; without them those stay original.
bool wan_pixels(const Group&,unsigned fragment,uint32_t dispcnt,const std::array<uint8_t,512>& palette,
                int width,int height,std::vector<uint8_t>& rgba,std::string& reason,const std::vector<uint8_t>* ext=nullptr);
// Raw untransformed fragment image; flip/affine/blend/order remain compositor responsibilities.
bool pixels(const Read&,uint32_t dispcnt,int engine,const Attributes&,int width,int height,std::vector<uint8_t>& rgba,std::string& reason,
            const std::vector<uint8_t>* ext=nullptr);
}
