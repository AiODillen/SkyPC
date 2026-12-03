#pragma once
// The item ledger on the running game (item_ledger.hpp): reads the game's item places and keeps <save>.ledger beside the
// save. It only reads guest memory. EOS_LEDGER_TRACE=1 logs every new, moved and ended item and each commit.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

struct NtrCpu;

namespace ledger {

struct State;  // item_ledger.hpp
struct Origin;

// How guest memory is read: the host between frames, or a guest hook.
struct Mem {
    std::function<uint32_t(uint32_t)> r8, r16, r32;
};

// The save the game was started (or came back to the title) with: restores its snapshot, or the newest one. With
// `read_only` no file is written.
std::string run_id();  // the dungeon visit being played (empty: none)
void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only);
void tick(const Mem& m, uint64_t frame, bool dungeon, bool ground, int slot_overlay);          // once per guest frame while a game is being played: read, observe, settle
// Told what the ledger holds: after each write of its file, and after the first look at a save already in it.
void on_commit(std::function<void(const State&)> told);
void on_save(std::span<const uint8_t> save);      // the game wrote its save: remembers what is held at this write
void flushed(std::span<const uint8_t> save);      // the save went to disk: commits that under its hash, writes the ledger

// From guest hooks (ledger_hooks.cpp).
void compacted(NtrCpu* c, uint32_t items);  // RemoveEmptyItems closed the gaps of the list at `items`
void used(NtrCpu* c);                       // an item is about to be used up
void storage_compacting(NtrCpu* c);         // MaybeUpdateStorage, before and after
void storage_compacted(NtrCpu* c);
void spawned(NtrCpu* c, uint32_t pos, uint32_t item);  // SpawnItem put the item at `item` on the tile at `pos`
void throwing(NtrCpu* c);                   // UseThrowableItem, before and after
void thrown(NtrCpu* c);
void no_held(uint32_t lr);                  // AddItemToBagNoHeld, before
void adding_from(NtrCpu* c);                // an add to bag or storage, before and after
void added_to(NtrCpu* c);
void removing(NtrCpu* c);                   // a call that removes items, before
void picking(uint32_t pos);                // TryLeaderItemPickUp, before (0: after)
void adding(NtrCpu* c);                     // AddItemToBag, before and after
void added(NtrCpu* c, bool ok);
void lifting(NtrCpu* c, uint32_t pos);      // RemoveGroundItem is about to take the item off the tile at `pos`
void fainting(NtrCpu* c, uint32_t entity);  // HandleFaint, before and after
void fainted(NtrCpu* c, uint32_t entity);
// For the host's own gifts: what appears between these two calls has this origin.
void next_items_from(NtrCpu* c, Origin origin);
void items_done(NtrCpu* c);

}  // namespace ledger
