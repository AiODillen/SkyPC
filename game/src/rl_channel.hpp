// RecompLauncher's achievement channel (Recomp Achievements, channel version 1), the game's side. Our own code, written from
// the protocol as published in github.com/elripalda/RecompAchievements docs/SPEC.md; that repository's library is not
// linked (its license adds terms the GPL does not allow).
// RecompLauncher starts the game with RL_SESSION = a socket path (Linux, macOS) or a pipe name (Windows). Both sides send
// one JSON object per line. Without RL_SESSION, or when the launcher goes away, every call does nothing.
#pragma once

#include <cstdint>
#include <string>

namespace rl {

// Connects to RL_SESSION and says hello (console "nds", events only). `game` = our RecompLauncher id, `version` the build's.
bool connect(const std::string& game, const std::string& version);
// Same, to an explicit session path (tests).
bool connect_to(const std::string& session, const std::string& game, const std::string& version);
bool connected();
void close();

// Reads what the launcher sent (call once a frame); notes "quiet".
void poll();
// The launcher shows the unlock toasts: the game hides its own.
bool quiet();

void event(const std::string& name, uint64_t frame);  // an achievement's event fired (firing again is harmless)
void save_loaded(uint64_t frame);                     // a save was loaded (unlocks right after it count as Casual)
void casual(const std::string& reason);               // cheats, save states, debug jumps: unlocks from now count as Casual
void presence(const std::string& text);               // what the player is doing (sent when it changes, at most every 5 s)

// A JSON string literal for `s` (quotes and backslashes escaped, control characters dropped).
std::string json_escape(const std::string& s);

}  // namespace rl
