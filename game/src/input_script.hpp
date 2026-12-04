#pragma once

// Testing: scripted input (--input-script) and its recorder (--record-input). One step per line,
// "<frame> <command> [args]", where <frame> is a frame number or +N (N frames after the previous step's frame), frame 1
// being the first emulated frame after boot, and the commands are
//   press A+Up [frames]    hold these DS buttons for a number of frames (default 1)
//   tap A+Up               these DS buttons went down this frame, even if not held (a tap shorter than a frame)
//   touch x,y [frames]     touch the bottom screen at a DS pixel (default 1 frame)
//   stick x,y [frames]     push the left stick (percent, -100 to 100, y down; default 1 frame), through the deadzone
//   analog x,y [frames]    the stick as the game gets it (-1 to 1, after the deadzone; what --record-input writes)
//   rstick x,y [frames]    push the right stick (percent, -100 to 100, y down)
//   shot file.png          save the window
//   go [frames]            testing: in a dungeon, steer the leader toward the stairs (D-pad, from the game's own positions)
//   warp                   testing: in a dungeon, warp the leader to within 2 tiles of the stairs (the game's own TryWarp)
//   stairs                 cheat: in a dungeon, at the leader's next turn it is warped onto the stairs (stairs prompt)
//   move N                 in a dungeon, the leader uses its move N (1-4) at its next turn (the move keys)
//   levelup N              cheat: in a dungeon, at the leader's next turn every team member gains N levels (Golden Seed)
//   explore 1|0            Auto-explore on / off (the action auto_explore; recorded)
//   sceneskip N            recorded by Skip cutscenes already seen: ground logic runs N extra times a frame (0 = off)
//   faint                  testing: in a dungeon, the leader faints at its next turn (the defeat's screens)
//   skipfloors             cheat: in a dungeon, at the leader's next turn go to the last floor (on it: finish the dungeon)
//   acting SPEC            testing/debugging: start a story point at the frame loop of this frame, exactly as --acting-at-frame
//                          does (SPEC: story:11, story:s:V05P01A/M05A0102, common/EVENT_M05_01, LEVEL/SCENE). Recorded by
//                          the recorder and in bug dumps so a replay repeats the jump
//   bounty TOKEN ITEM TEAM    another player's team is wanted: written into an outlaw job in town (bounty.hpp)
//   invade TOKEN REWARD TEAM  another player's team (invasion_model.hpp's string) appears on this floor if it may;
//                          beating it pays item REWARD (0: none). Recorded
//   quit                   exit
//   pass N                 co-op free roam (recorded): team slot N passes its next turn (the other player walks alone)
//   p2 press|tap|stick ... co-op: the same on player 2's controller (main.cpp: the input router gives it to the game on the
//                          turns of player 2's team member; a recording holds what the game got, so it has no p2 steps)
// Blank lines and lines starting with # are ignored, except these comments, which carry what a recording needs:
//   # require key=value ...   the emulation settings it was made with (a replay with others would drift)
//   # mark <frame> [label]    where the player marked "the bug is here" (F12 while recording)
//   # warning: ...            something that makes the replay drift after a point (a setting changed mid-run)
//   # rev / rom_sha1 / save_sha1 / ...   free text: what it was recorded with
// A replay ignores the real keyboard, mouse and gamepad unless asked not to (main.cpp, --mix-real-input).

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace input_script {

struct Step {
    std::uint64_t frame = 0, frames = 1;
    std::uint32_t buttons = 0, taps = 0;
    int touch_x = -1, touch_y = -1;
    bool stick = false;
    int stick_x = 0, stick_y = 0;
    bool analog = false;
    float analog_x = 0, analog_y = 0;
    bool rstick = false;
    int rstick_x = 0, rstick_y = 0;
    std::string shot;
    bool quit = false;
    bool go = false;    // testing: for `frames` frames the D-pad steers the dungeon leader toward the stairs
    bool warp = false;  // testing: the dungeon leader (and its team) is warped next to the stairs
    bool stairs = false;  // cheat: the leader onto the stairs (cfie::request_stairs)
    int levels = 0;       // cheat: the team gains this many levels (cfie::request_levels)
    bool skip = false;    // cheat: to the last floor / finish the dungeon (cfie::request_skip)
    bool faint = false;   // testing: in a dungeon, the leader faints at its next turn (cfie::request_faint)
    int explore = -1;     // Auto-explore on (1) / off (0) (cfie::auto_explore)
    int scene_skip = -1;  // Skip cutscenes already seen: extra ground logic passes per frame from here on (cfie::scene_repeat)
    int pass = 0;         // co-op free roam: team slot + 1 that passes its turn (`pass N`, recorded; cfie::coop_request_pass)
    int move = 0;         // move key: the leader uses move slot 1-4 (cfie::request_move)
    int player = 1;       // co-op: 2 = player 2's controller (`p2 press ...`)
    std::string invade;   // invade TOKEN TEAM: another player's team is to appear (invasion.hpp); recorded
    std::string bounty;   // bounty TOKEN ITEM TEAM: another player's team is to be a wanted team (bounty.hpp); recorded
    std::string acting;   // acting SPEC: a story point started at the frame loop of this frame (main.cpp queue_acting)
};

struct Mark {
    std::uint64_t frame = 0;
    std::string label;
};

struct Script {
    std::vector<Step> steps;                           // in frame order
    std::vector<std::pair<std::string, std::string>> require;  // from "# require key=value"
    std::vector<Mark> marks;
    std::vector<std::string> warnings;
};

// The DS button names, "A+Up" and back.
std::string button_names(std::uint32_t buttons);
bool parse_buttons(const std::string& text, std::uint32_t& out);

// Reads a script or a recording. On failure `error` says where and why.
bool load(const std::filesystem::path& path, Script& script, std::string& error);
// The settings a recording was made with against the ones a replay runs with; false and a message when they differ.
bool check_require(const Script& script, const std::map<std::string, std::string>& current, std::string& message);

// --record-input: the input of every emulated frame, as steps (held buttons, touches and the analog stick as runs).
// What it writes is flushed every couple of seconds (open runs are cut and continued), so a crash loses little.
class Recorder {
public:
    bool open(const std::filesystem::path& path);
    ~Recorder();
    void close();
    bool is_open() const { return f_ != nullptr; }
    bool good() const { return f_ && !std::ferror(f_); }
    // A comment line for the file's header ("rev abc123", "require cpu_speed=4 ...").
    void comment(const std::string& text);
    // The input for emulated frame `frame`: buttons held, buttons that went down since the last frame, the touch, the stick.
    void add(std::uint64_t frame, std::uint32_t held, std::uint32_t pressed, bool touching, int x, int y, float ax, float ay);
    void flush();  // Finish current runs through the last sampled frame; keep recording.
    void mark(std::uint64_t frame, const std::string& label = {});
    void warning(std::uint64_t frame, const std::string& text);
    void command(std::uint64_t frame, const std::string& text);  // a step line, e.g. "stairs" (cheats a replay must repeat)

private:
    void end_runs(std::uint64_t frame);
    void restart_runs(std::uint64_t frame);

    std::FILE* f_ = nullptr;
    std::uint32_t last_held_ = 0;
    bool last_touching_ = false;
    int last_x_ = 0, last_y_ = 0;
    float last_ax_ = 0, last_ay_ = 0;
    std::uint64_t held_from_ = 0, touch_from_ = 0, analog_from_ = 0, last_frame_ = 0;
    std::chrono::steady_clock::time_point flushed_{};
};

}  // namespace input_script
