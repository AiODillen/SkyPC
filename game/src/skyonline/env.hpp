// The clock and the random source of the online client, as seams: the real ones by default, replaced in tests so that
// time can be driven by hand and "random" values repeat (the online modules take a Clock& and an Rng&, never call the
// system directly). Nothing here blocks except Clock::sleep_ms, which only the service thread calls.
#pragma once

#include <cstddef>
#include <cstdint>

namespace skyonline {

struct Clock {
    virtual ~Clock() = default;
    // Wall-clock milliseconds since the Unix epoch (the server's signed-request timestamps use this scale).
    virtual std::uint64_t now_ms() const;
    // Blocks the calling thread for about `ms` milliseconds.
    virtual void sleep_ms(std::uint64_t ms);
};

struct Rng {
    virtual ~Rng() = default;
    // Fills `n` bytes from libsodium's generator (crypto.hpp random_bytes).
    virtual void bytes(std::uint8_t* out, std::size_t n);
};

// The process-wide real ones.
Clock& system_clock();
Rng& system_rng();

}  // namespace skyonline
