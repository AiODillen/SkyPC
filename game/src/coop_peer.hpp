// What a peer sent, checked before any of it is used (docs/COOP.md "Online play"): a peer may be a stranger whose
// game is changed. Pure (no game, no network), so tests can throw random bytes at it.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace coop::peer {
using Bytes = std::vector<std::uint8_t>;

// A seamless mail message (main.cpp seamless_dispatch; its first byte is the kind). False: it is dropped.
bool mail_ok(const Bytes& message);

// The starter's package of a shared dungeon (the 'K' message without its kind byte).
struct Package {
    int players = 0, yours = 0;  // 2..4, and this game's place in them (1..players-1)
    Bytes characters[3];         // team_member entries; all zeroes: none
    std::string settings;        // the settings line
    Bytes state;                 // coop::run::kPackageSize bytes of the starter's game
};
std::optional<Package> parse_package(const Bytes& body);

// What a guest takes home (beside its own save, and from there into it): the character's entry as it is now, as it was
// brought, and the items (6 bytes each). False: nothing of it is kept or written.
bool progress_ok(const Bytes& now, const Bytes& brought, const Bytes& items);
}  // namespace coop::peer
