#include "skyonline/env.hpp"

#include <chrono>
#include <thread>

#include "skyonline/crypto.hpp"

namespace skyonline {

std::uint64_t Clock::now_ms() const {
    using namespace std::chrono;
    return std::uint64_t(duration_cast<milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

void Clock::sleep_ms(std::uint64_t ms) {
    if (ms) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void Rng::bytes(std::uint8_t* out, std::size_t n) { random_bytes(out, n); }

Clock& system_clock() {
    static Clock c;
    return c;
}

Rng& system_rng() {
    static Rng r;
    return r;
}

}  // namespace skyonline
