#include "ds_compare.hpp"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <cstring>

namespace ds_compare {

// (The stick goes as the floats' bits: exact, and no decimal point, which the locale may turn into a comma mid-run.)
static uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
static float from_bits(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

std::string format(const Input& in) {
    char line[160];
    std::snprintf(line, sizeof line, "F %llu %u %u %d %d %d %x %x %d\n", (unsigned long long)in.frame, in.held, in.pressed,
                  int(in.touching), in.x, in.y, bits(in.ax), bits(in.ay), in.analog);
    return line;
}

Leader::~Leader() { stop(); }

bool Leader::start(const std::filesystem::path& exe, const std::vector<std::string>& args, std::string& error) {
    std::vector<std::string> all{exe.string()};
    all.insert(all.end(), args.begin(), args.end());
    std::vector<const char*> argv;
    for (const std::string& a : all) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_INHERITED);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_INHERITED);
    process_ = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process_) {
        error = SDL_GetError();
        return false;
    }
    pipe_ = SDL_GetProcessInput(process_);
    if (!pipe_) {
        error = SDL_GetError();
        SDL_KillProcess(process_, true);
        SDL_DestroyProcess(process_);
        process_ = nullptr;
        return false;
    }
    closing_ = broken_ = false;
    writer_ = std::thread([this] { write_loop(); });
    return true;
}

void Leader::send(std::string line) {
    {
        std::lock_guard lock(mutex_);
        if (broken_ || closing_) return;
        queue_.push_back(std::move(line));
    }
    cv_.notify_one();
}

void Leader::write_loop() {
    std::unique_lock lock(mutex_);
    for (;;) {
        cv_.wait(lock, [this] { return closing_ || !queue_.empty(); });
        if (queue_.empty()) return;  // (closing and all sent)
        std::string chunk;
        while (!queue_.empty() && chunk.size() < 65536) {
            chunk += queue_.front();
            queue_.pop_front();
        }
        lock.unlock();
        // (SDL's process pipe is non-blocking: a full pipe takes part of it)
        size_t done = 0;
        bool ok = true;
        while (done < chunk.size()) {
            const size_t n = SDL_WriteIO(pipe_, chunk.data() + done, chunk.size() - done);
            done += n;
            if (done < chunk.size()) {
                if (SDL_GetIOStatus(pipe_) != SDL_IO_STATUS_NOT_READY && n == 0) {
                    ok = false;
                    break;
                }
                SDL_Delay(1);
            }
        }
        lock.lock();
        if (!ok) {
            broken_ = true;
            queue_.clear();
            return;
        }
    }
}

bool Leader::running() {
    if (!process_) return false;
    {
        std::lock_guard lock(mutex_);
        if (broken_) return false;
    }
    int code = 0;
    return !SDL_WaitProcess(process_, false, &code);
}

void Leader::stop() {
    if (!process_) return;
    {
        std::lock_guard lock(mutex_);
        closing_ = true;  // (what is queued still goes: the follower plays it before it quits)
    }
    cv_.notify_one();
    if (writer_.joinable()) writer_.join();
    SDL_DestroyProcess(process_);  // (closes the pipe: the follower sees its end and quits; it is not killed)
    process_ = nullptr;
    pipe_ = nullptr;
}

void Follower::start() {
    reader_ = std::thread([this] { read_loop(); });
    reader_.detach();  // (blocked in a read of stdin until the leader writes or goes)
}

Follower::~Follower() = default;

void Follower::read_loop() {
    char line[512];
    while (std::fgets(line, sizeof line, stdin)) {
        if (line[0] == 'F') {
            Input in;
            unsigned long long frame = 0;
            int touching = 0;
            unsigned ax = 0, ay = 0;
            if (std::sscanf(line + 1, "%llu %u %u %d %d %d %x %x %d", &frame, &in.held, &in.pressed, &touching, &in.x, &in.y,
                            &ax, &ay, &in.analog) != 9) {
                std::fprintf(stderr, "ds view: bad input line: %s", line);
                continue;
            }
            in.ax = from_bits(ax);
            in.ay = from_bits(ay);
            in.frame = frame;
            in.touching = touching != 0;
            std::lock_guard lock(mutex_);
            for (auto it = steps_.begin(); it != steps_.end();)
                if (it->first == in.frame) {
                    in.steps.push_back(it->second);
                    it = steps_.erase(it);
                } else
                    ++it;
            inputs_.push_back(std::move(in));
        } else if (line[0] == 'C') {
            unsigned long long frame = 0;
            int used = 0;
            if (std::sscanf(line + 1, "%llu %n", &frame, &used) != 1) continue;
            std::string step = line + 1 + used;
            while (!step.empty() && (step.back() == '\n' || step.back() == '\r')) step.pop_back();
            std::lock_guard lock(mutex_);
            steps_.emplace_back(frame, step);
        }
        cv_.notify_one();
    }
    {
        std::lock_guard lock(mutex_);
        eof_ = true;
    }
    cv_.notify_one();
}

int Follower::take(uint64_t frame, Input& out, int timeout_ms) {
    std::unique_lock lock(mutex_);
    const auto ready = [&] {
        while (!inputs_.empty() && inputs_.front().frame < frame) inputs_.pop_front();  // (older than wanted: skipped)
        return !inputs_.empty() || eof_;
    };
    cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
    if (!inputs_.empty() && inputs_.front().frame == frame) {
        out = std::move(inputs_.front());
        inputs_.pop_front();
        return 1;
    }
    if (!inputs_.empty()) {
        // (a gap: the leader skipped a frame number; never expected, but do not stall)
        std::fprintf(stderr, "ds view: no input for frame %llu (next %llu)\n", (unsigned long long)frame,
                     (unsigned long long)inputs_.front().frame);
        out = Input{};
        out.frame = frame;
        return 1;
    }
    return eof_ ? -1 : 0;
}

}  // namespace ds_compare
