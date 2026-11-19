// Debugging: the DS comparison window (F1 > Debug > Rendering, --ds-compare). A second skypc process plays the same
// session as the original DS game (two 4:3 screens side by side, the game's own rendering, muted, read-only save) next to
// this one. It starts from a bug-dump checkpoint of this session (boot save, input history, settings timeline: replayed
// from boot, unseen) and from then on gets every frame's input from this process through its stdin (--follow-input), so
// both run the same game in lockstep. The width this process gives the game changes some of the game's own code (camera
// clamps, tile counts), so the two can drift apart in places; the follower never feeds anything back.
//
// Protocol (text lines, leader -> follower):
//   C <frame> <step>                                       a cheat for that frame (stairs / levelup N / skipfloors)
//   F <frame> <held> <pressed> <touch> <x> <y> <ax> <ay> <analog>   the input of emulated frame <frame> (ax/ay: float bits, hex)
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SDL_Process;
struct SDL_IOStream;

namespace ds_compare {

struct Input {
    uint64_t frame = 0;
    uint32_t held = 0, pressed = 0;
    bool touching = false;
    int x = 0, y = 0;
    float ax = 0, ay = 0;
    int analog = 0;                  // cfie::AnalogMovement
    std::vector<std::string> steps;  // cheats for this frame
};

std::string format(const Input& in);  // the F line (with its newline)

// The leader's end: the follower process and a writer thread, so the game thread never waits for the pipe.
class Leader {
public:
    ~Leader();
    // Starts `exe` with `args`; false (and `error`) if it could not start.
    bool start(const std::filesystem::path& exe, const std::vector<std::string>& args, std::string& error);
    void send(std::string line);
    // Whether the follower is still there (polled; it exits when its window is closed).
    bool running();
    void stop();  // closes the pipe (the follower quits at its end) and lets the process go

private:
    void write_loop();

    SDL_Process* process_ = nullptr;
    SDL_IOStream* pipe_ = nullptr;
    std::thread writer_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> queue_;
    bool closing_ = false, broken_ = false;
};

// The follower's end: reads stdin on a thread of its own.
class Follower {
public:
    void start();
    ~Follower();
    // The input of `frame`, waiting up to `timeout_ms` for it. 1: got it, 0: not yet, -1: the leader is gone.
    int take(uint64_t frame, Input& out, int timeout_ms);

private:
    void read_loop();

    std::thread reader_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Input> inputs_;
    std::vector<std::pair<uint64_t, std::string>> steps_;
    bool eof_ = false;
};

}  // namespace ds_compare
