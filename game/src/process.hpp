// Runs a program and captures what it prints. Used by setup to run the bundled compiler and linker.
#pragma once

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace proc {

struct Result {
    bool started = false;  // false: the program could not be started (`output` says why)
    int exit_code = -1;
    std::string output;    // stdout and stderr together
};

// Runs `exe` with `args` (no shell, no console window) and waits for it. If `cancel` becomes true the program is
// killed and the result's exit code is -1; so too once it has printed more than `max_output` bytes.
Result run(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::atomic<bool>* cancel = nullptr,
           size_t max_output = static_cast<size_t>(-1));

// This program's own executable.
std::filesystem::path self_exe();

// Starts `exe` with `args` as an independent process (it keeps running after this one exits); false if it could not start.
bool spawn(const std::filesystem::path& exe, const std::vector<std::string>& args);

// Like spawn, for "start this program again in my place" (load a dump, a save spot): the caller quits right after. When the
// environment names a relaunch file (SKYPC_RELAUNCH_FILE, set by `./dev game`, whose container ends with this process and would
// kill an independent child) the arguments are written there, NUL-separated, and the wrapper starts the program again.
bool respawn(const std::filesystem::path& exe, const std::vector<std::string>& args);

}  // namespace proc
