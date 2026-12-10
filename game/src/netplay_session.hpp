// A co-op session over UDP: netplay.hpp's host or client with a socket and the clock. All calls are from the game thread;
// each one also moves the traffic along. IPv4 only for now. Either directly (the guest knows the host's address) or
// through the relay (server/skypc_relay.py; docs/superpowers/specs/2026-12-09-coop-relay.md): the host gets a room code,
// the guest joins with it, and every datagram goes through the relay.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "netplay.hpp"

namespace netplay {

class Session {
public:
    // Called while a wait goes on (window events); false gives up.
    using Idle = std::function<bool()>;

    // Listens on UDP `port` (or opens a room on `relay`, "address:port"; the code goes to `on_code`) and waits for
    // `guests` guests to be ready. Null and `error` on failure or after `seconds`.
    static std::unique_ptr<Session> host(std::uint16_t port, const std::string& game, const Start& start, int seconds,
                                         std::string& error, const std::string& relay = {},
                                         const std::function<void(const std::string&)>& on_code = {}, const Idle& idle = {}, int guests = 1);
    // Joins the host at "address:port" (with a `relay`: the room code) and waits for the start data.
    static std::unique_ptr<Session> join(const std::string& address, const std::string& game, int seconds, std::string& error,
                                         const std::string& relay = {}, const Idle& idle = {}, const Bytes& character = {});
    ~Session();

    // A lockstep session carried by something else (seamless play: mail between players): `send` puts a datagram out for
    // `peer` (the host sees guests as 1-3, a guest sees the host as 0), `receive` gets the next one that came, if any.
    struct Carrier {
        std::function<void(std::uint64_t peer, const Bytes&)> send;
        std::function<bool(std::uint64_t& peer, Bytes&)> receive;
    };
    static std::unique_ptr<Session> host(const Carrier& carrier, const std::string& game, const Start& start, int seconds,
                                         std::string& error, const Idle& idle, int guests);
    static std::unique_ptr<Session> join(const Carrier& carrier, const std::string& game, int seconds, std::string& error,
                                         const Idle& idle);

    bool hosting() const;
    const Start& start() const;  // guest: what the host sent

    Bytes character(int slot) const;  // host: the own character guest `slot` brought (empty: none)
    int slot() const;  // which player this is: the host 0, guests 1-3 in the order they came
    // Host: waits while a guest is too far behind, then gives player `slot`'s pad (false: that guest is gone).
    bool guest_pad(int slot, Pad& pad, const Idle& idle);
    void send(const Frame& frame);
    // Guest: sends this player's pad and waits for the next frame. False: the session is over (error()).
    bool next_frame(const Pad& pad, Frame& frame, const Idle& idle);
    // After frame `number` was played; `hash` of the state is compared every kHashEvery frames.
    static constexpr std::uint64_t kHashEvery = 60;
    void done(std::uint64_t number, std::uint64_t hash);

    std::uint64_t desync() const;
    const std::string& error() const;

    // Seamless play (a session opened with `guests` 0 stays open to newcomers): messages between players. poll() moves
    // the traffic along and is to be called every frame; it never waits.
    void mail(int to, const Bytes& data);
    bool poll(Mail& out);
    unsigned present() const;

private:
    struct Impl;
    explicit Session(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace netplay
