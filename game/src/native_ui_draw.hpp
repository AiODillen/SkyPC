#pragma once
#include "native_ui_identity.hpp"
#include <array>
#include <map>
#include <optional>
#include <vector>

namespace eos::native_ui {
using OamAttributes=std::array<uint8_t,6>;
struct OamPass {uint16_t index=0;OamAttributes attributes{};};
// Logical append indices are reordered by priority grouping before hardware submission.
class OamTracker {
public:
    void reset();
    void object(uint32_t info,unsigned index,std::optional<Key> owner,const OamAttributes& attributes);
    void begin_group(uint32_t info);
    void group(uint32_t info,unsigned source,unsigned destination,const OamAttributes& attributes);
    void commit(uint32_t info,unsigned first,const std::vector<OamAttributes>& attributes);
    std::vector<OamPass> evidence(const Key& key) const;
private:
    struct Tag {std::optional<Key> owner;OamAttributes attributes{};};
    struct Batch {std::array<Tag,128> logical{},grouped{};};
    std::map<uint32_t,Batch> batches_;
    std::array<Tag,256> hardware_{};
};
struct DrawPass {
    uint64_t build=0;
    uint8_t pair=0,part=0;
    std::array<uint8_t,64> descriptor{};
};
struct DrawEvidence {
    std::vector<DrawPass> passes;
    uint32_t cursor_calls=0,cursor_displays=0,cursor_queued=0,cursor_rendered=0,cursor_oam=0;
    std::array<uint8_t,40> cursor{};
    std::vector<std::array<uint8_t,40>> cursor_textures;
    std::vector<OamPass> hardware_oam;
    bool unsupported=false;
    // Evidence only. BG text, OBJ pixels/palette and composition are separate gates.
};
// Bounded producer scopes are isolated by native guest fiber + CPU mode, including nested/unknown producers.
class DrawScopes {
public:
    struct Scope { uint32_t kind=0,source=0;std::optional<Key> owner; };
    bool push(uint64_t context,Scope scope);
    void pop(uint64_t context,uint32_t kind,uint32_t source);
    std::optional<Scope> top(uint64_t context,uint32_t kind) const;
    void reset(){contexts_.clear();}
private:
    struct Context {std::vector<Scope> stack;unsigned overflow=0;};
    std::map<uint64_t,Context> contexts_;
};
class DrawTracker {
public:
    void reset();
    void begin_build();
    bool bind(unsigned pair,const Key& owner,const std::array<uint8_t,128>& bytes);
    std::optional<Key> pair_owner(unsigned pair) const;
    bool submit(unsigned pair,unsigned part,const Key& current,const std::array<uint8_t,64>& bytes);
    void cursor(const Key& owner,const std::array<uint8_t,40>& bytes);
    void display(const Key& owner);
    void clear_gpu(unsigned index);
    void queued(unsigned index,uint32_t address,const Key& owner,const std::array<uint8_t,40>& bytes);
    bool rendered(unsigned index,uint32_t address,const Key& current,const std::array<uint8_t,40>& bytes);
    std::optional<Key> gpu_owner(unsigned index) const;
    void oam(const Key& owner);
    DrawEvidence evidence(const Key& key) const;
    void end_frame();
private:
    struct Pair {bool bound=false;std::optional<Key> owner;std::array<uint8_t,128> bytes{};};
    struct Gpu {std::optional<Key> owner;uint32_t address=0;std::array<uint8_t,40> bytes{};};
    struct Frame {std::optional<Key> owner;DrawEvidence data;};
    std::array<Pair,20> pairs_{};
    std::array<Gpu,128> gpu_{};
    std::array<Frame,20> frame_{};
    uint64_t build_=0;
    DrawEvidence& frame(const Key& key);
};
}
