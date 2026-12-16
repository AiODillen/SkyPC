// Co-op netplay (docs/COOP.md, build step 4): lockstep. Every peer runs the same build from its own ROM; only inputs
// travel. A guest sends its pad to the host; the host's input router turns all pads into what the game gets in each frame
// (as for the DS comparison window, ds_compare.hpp) and every guest plays that stream. State is only compared (a hash now
// and then).
//
// This file has no sockets and no clock: datagrams go in through receive(), come out of flush(), and the caller passes the
// time in milliseconds. So the same code runs over direct UDP, through the online relay (skyonline/relay_link.hpp) and in the tests.
//
//   Link    reliable, ordered messages of any size over datagrams that may be lost, doubled or reordered
//   Host    accepts up to three guests, checks they run the same game, sends them the start data, orders the input
//   Client  joins a host, sends its pad, gets the frames
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace netplay {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint16_t kProtocol = 3;
constexpr int kMaxPlayers = 4;
// The biggest datagram this layer makes. Through the online relay a datagram travels as the plaintext of one E2E APP packet (29 bytes of
// overhead) inside one relay DATA body (at most 1157 bytes), so it must stay at or below 1157 - 29 = 1128; 1100 leaves a margin. (Direct UDP
// took 1200 in older builds; lower is fine.)
constexpr std::size_t kMaxDatagram = 1100;
// The biggest datagram this layer ACCEPTS. Peers of the same protocol revision (3) made datagrams of up to 1200 bytes before the
// send size was lowered, so a new build still reads those; it only sends kMaxDatagram or less (so protocol 3 is not bumped).
constexpr std::size_t kMaxReceive = 1200;
static_assert(kMaxReceive >= kMaxDatagram, "a build must accept what it sends");
constexpr std::size_t kMaxSave = 256 * 1024;
constexpr std::uint64_t kLinkTimeoutMs = 30000;  // (a peer that loads the game does not answer for a while)

class Link {
public:
    // Queues a message; it arrives complete and after every message queued before it.
    void send(const Bytes& message);
    // A datagram from the other end. False: not one of ours (ignored).
    bool receive(const std::uint8_t* data, std::size_t size, std::uint64_t now);
    // The next complete message, if one has arrived.
    bool take(Bytes& message);
    // Datagrams to put on the wire now (new data, resends, acknowledgements, a keepalive).
    std::vector<Bytes> flush(std::uint64_t now);
    // Nothing heard for kLinkTimeoutMs, or the other end broke the protocol.
    bool dead(std::uint64_t now) const;
    bool idle() const { return out_.empty(); }  // everything sent has been acknowledged

private:
    struct Fragment {
        std::uint32_t seq;
        bool last;
        Bytes data;
        std::uint64_t sent_at = 0;  // 0: not sent yet
        int sends = 0;
    };
    std::deque<Fragment> out_;
    std::uint32_t next_seq_ = 0;
    std::map<std::uint32_t, std::pair<bool, Bytes>> early_;  // arrived ahead of a missing one
    std::uint32_t expected_ = 0;
    Bytes partial_;
    std::deque<Bytes> ready_;
    bool ack_due_ = false, broken_ = false;
    std::uint64_t last_heard_ = 0, last_sent_ = 0;
};

// One player's controller for one frame.
struct Pad {
    std::uint32_t held = 0, pressed = 0;
    bool touching = false;
    std::int16_t x = 0, y = 0;
    float ax = 0, ay = 0;
    std::uint8_t analog = 0;  // cfie::AnalogMovement
    bool operator==(const Pad&) const = default;
};

// What the game gets in one emulated frame, the same for every peer.
struct Frame {
    std::uint64_t number = 0;
    Pad input;
    std::vector<std::string> steps;  // commands for this frame (input_script words: "pass 1", "move 2", ...)
};

// A message between players outside the frame stream (seamless play: presence, dungeon votes, runs). Delivered complete,
// in the order sent; the machine others connect to passes it on.
struct Mail {
    int from = 0;
    Bytes data;
};
constexpr int kEveryone = 0xFF;
constexpr std::size_t kMaxQueuedMail = 4096;
constexpr std::size_t kMaxQueuedMailBytes = 8u << 20;  // (a peer's mail that is not taken is not kept without end)

// Why a guest's session is over; Client::error() is the words for the player (a refusal: the host's own words, which
// must therefore never be compared).
enum class End { None, HostEnded, HostSilent, Refused, Broken };

// What a guest needs to start the same game as the host.
struct Start {
    std::string require;  // the settings that change the game, as a recording's "# require" line
    Bytes save;           // the host's save (read-only on the guest)
    Bytes console;        // the console profile (initial.wfc)
};

class Host {
public:
    // `game`: build id and ROM checksum; a guest with another one is refused.
    Host(std::string game, Start start);

    void receive(std::uint64_t peer, const std::uint8_t* data, std::size_t size, std::uint64_t now);
    std::vector<std::pair<std::uint64_t, Bytes>> flush(std::uint64_t now);

    int guests() const;  // connected
    unsigned present() const;  // bit per player connected (bit 0: this one)
    // To player `to` or kEveryone else.
    void mail(int to, const Bytes& data);
    bool take_mail(Mail& out);
    bool all_ready() const;
    // Starts the game: from here nobody else can join.
    void begin() { begun_ = true; }
    // The peer ids 1-3 are the seats to give them (a carried session knows who is who).
    void name_seats() { named_ = true; }
    // The carrier says `peer` is gone for good: its seat is free at once (no timeout), so that whoever is given the same
    // peer id next starts afresh and is not taken for them.
    void forget(std::uint64_t peer);
    // Tells the guests the session is over; idle() is true once they have everything.
    void end();
    bool idle() const;
    // Whether a new frame may be made: false while some guest is too far behind.
    bool can_advance() const;
    // Player `slot`'s pad for the next frame: the oldest one waiting, else the buttons still held. False: no such player.
    bool pad(int slot, Pad& out);
    Bytes character(int slot) const { return slot > 0 && slot < kMaxPlayers ? guest_[slot].character : Bytes{}; }
    // Sends the next frame to the guests; frame numbers go up.
    void send(const Frame& frame);
    // The host's state after frame `number`; guests send theirs for the same frames.
    void hash(std::uint64_t number, std::uint64_t value);
    // The first frame at which a guest's state differed, or 0.
    std::uint64_t desync() const { return desync_; }
    int desync_slot() const { return desync_slot_; }

private:
    struct Guest {
        std::uint64_t peer = 0;
        Link link;
        bool joined = false, ready = false, gone = false;
        std::deque<Pad> pads;
        Pad last;
        Bytes character;
        std::uint64_t played = 0;
        std::map<std::uint64_t, std::uint64_t> hashes;
    };
    void handle(int slot, const Bytes& message);
    void compare(Guest& g, int slot);
    void drop(Guest& g);

    std::string game_;
    Start start_;
    Guest guest_[kMaxPlayers];  // [0] unused: the host itself
    void deliver(int from, int to, const Bytes& data);
    std::deque<Mail> mail_;
    std::size_t mail_bytes_ = 0;  // of mail_
    unsigned roster_ = 1;  // what the guests were last told
    std::map<std::uint64_t, std::uint64_t> hashes_;
    std::uint64_t made_ = 0, desync_ = 0;
    int desync_slot_ = 0;
    bool begun_ = false, named_ = false;
};

class Client {
public:
    explicit Client(std::string game);

    void receive(const std::uint8_t* data, std::size_t size, std::uint64_t now);
    std::vector<Bytes> flush(std::uint64_t now);

    int slot() const { return slot_; }  // 1-3 once welcomed
    const Start* start() const { return have_start_ ? &start_data_ : nullptr; }
    const std::string& error() const { return error_; }  // refused, or the host is gone
    End end() const { return end_; }                     // ... which of those
    void ready(const Bytes& character = {});  // with the guest's own character, if it has one
    void input(const Pad& pad);  // this player's pad, once per frame shown
    bool take(Frame& frame);     // the next frame to play, in order
    void played(std::uint64_t number);
    void hash(std::uint64_t number, std::uint64_t value);
    std::uint64_t desync() const { return desync_; }
    void leave();
    unsigned present() const { return present_; }
    void mail(int to, const Bytes& data);
    bool take_mail(Mail& out);

private:
    void handle(const Bytes& message);
    void fail(End end, std::string why) { end_ = end, error_ = std::move(why); }

    std::deque<Mail> mail_;
    std::size_t mail_bytes_ = 0;
    End end_ = End::None;
    unsigned present_ = 1;
    Link link_;
    Start start_data_;
    std::deque<Frame> frames_;
    std::string error_;
    std::uint64_t desync_ = 0, reported_ = 0;
    int slot_ = 0;
    bool have_start_ = false;
};

}  // namespace netplay
