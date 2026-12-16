// A co-op session: netplay.hpp's host or client with the clock and a way to move datagrams. All calls are from the game
// thread; each one also moves the traffic along. Either over its own UDP socket, directly (the guest knows the host's
// address; IPv4 only), or over a Carrier: the online relay link (skyonline/relay_link.hpp) or seamless play's mail.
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

    // Listens on UDP `port` and waits for `guests` guests to be ready. Null and `error` on failure or after `seconds`.
    static std::unique_ptr<Session> host(std::uint16_t port, const std::string& game, const Start& start, int seconds,
                                         std::string& error, const Idle& idle = {}, int guests = 1);
    // Joins the host at "address:port" and waits for the start data.
    static std::unique_ptr<Session> join(const std::string& address, const std::string& game, int seconds, std::string& error,
                                         const Idle& idle = {}, const Bytes& character = {});
    ~Session();

    // A session carried by something else: `send` puts a datagram out for `peer` (the host sees guests as 1-3, a guest sees
    // the host as 0), `receive` gets the next one that came, if any. Both must stay usable as long as the Session lives.
    struct Carrier {
        std::function<void(std::uint64_t peer, const Bytes&)> send;
        std::function<bool(std::uint64_t& peer, Bytes&)> receive;
        // Optional, host side: the next peer id that now is somebody else (or nobody): its seat is dropped before anything
        // more is received (netplay::Host::forget). False: none waits.
        std::function<bool(std::uint64_t& peer)> gone;
    };
    // With `guests` 0 the host does not wait: whoever comes later joins (seamless play).
    static std::unique_ptr<Session> host(const Carrier& carrier, const std::string& game, const Start& start, int seconds,
                                         std::string& error, const Idle& idle, int guests);
    static std::unique_ptr<Session> join(const Carrier& carrier, const std::string& game, int seconds, std::string& error,
                                         const Idle& idle, const Bytes& character = {});
    // A guest that does not wait (joining while the game runs): call joined() every frame until it is true, or error() says
    // why not. There is no time limit: the caller gives up.
    static std::unique_ptr<Session> joining(const Carrier& carrier, const std::string& game, const Bytes& character = {});
    bool joined();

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
    End end() const;  // a guest's: which way the session is over (End::None while it is not, or for the host)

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
