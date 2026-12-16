// Playing through the online service: turns the service's room tickets (skyonline::Service::take_grants) into relay links
// (skyonline::RelayLink), keeps the link going and says what happened. No window and no SDL here: the program (main.cpp)
// owns one Play, calls tick() every frame and runs its netplay::Session over carrier().
//
// All calls are from the game thread (the link is not thread safe) and none waits for the network: the relay's name is
// looked up on a thread of its own.
//
// A VISIT is one stay in one room, host or guest. A transient loss of the relay does not end it (the link resumes by itself);
// it is over() only when the link says for good that nothing more will come.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "netplay_session.hpp"
#include "skyonline/relay_link.hpp"
#include "skyonline/service.hpp"

namespace online_play {

// The status friends see, from what the game is doing: on a dungeon floor (`dungeon` its id, -1 not on one), else with an
// open game, else in town, else just online. "Joinable" never covers a dungeon: a newcomer gets into one only through the
// vote at its start. `eu`: the ROM is the European one, the only one whose memory the program reads; with any other,
// friends are told "online" and no more.
inline skyonline::Presence presence_of(bool eu, bool town, int dungeon, bool open) {
    using Kind = skyonline::PresenceState::Kind;
    if (!eu) return {Kind::Online, 0};
    if (dungeon >= 0) return {Kind::Dungeon, dungeon > 255 ? 255 : dungeon};
    if (open) return {Kind::Joinable, 0};
    return {town ? Kind::Town : Kind::Online, 0};
}

// Whether somebody who asked to join now could get in: only then are friends shown "open game". `free`: the listing's free
// places (-1: not known yet). A shared story takes players only until the game is made.
inline bool can_join(bool listed, int free, bool guest, bool seamless, bool game_running, bool by_address) {
    return listed && free != 0 && !guest && !by_address && (seamless || !game_running);
}

// A hosted room that has become unusable: the game comes off the list too, or people would be accepted into nothing.
inline bool closes_listing(skyonline::LinkEvent::Kind kind) {
    using K = skyonline::LinkEvent::Kind;
    return kind == K::Unreachable || kind == K::ResumeFailed || kind == K::CannotRekey;
}

// A message for the player. The text names other players by their tags: show it escaped.
struct Note {
    std::string title, text;
    bool bad = false;
};

class Play {
public:
    Play();
    ~Play();  // shutdown()
    Play(const Play&) = delete;
    Play& operator=(const Play&) = delete;

    // Every frame. `service`: the running one, or null (off, restarting); a visit made with another one is left. `relay`:
    // net.relay. `dir`: the data folder.
    void tick(const std::shared_ptr<skyonline::Service>& service, const std::string& relay, const std::filesystem::path& dir);

    std::uint64_t visit() const;  // 0: none; another number: another visit (it needs another netplay::Session)
    bool hosting() const;
    bool ready() const;  // messages flow (false while connecting or reconnecting)
    bool over() const;   // there is a visit and its connection has ended for good
    bool guest() const;  // in someone else's room, the visit not over
    const std::string& host_tag() const;  // guest: who hosts

    // For the visit's netplay::Session. Keeps working when the host's link is made anew for the same room, and goes quiet
    // once the visit is left.
    netplay::Session::Carrier carrier() const;

    std::vector<skyonline::MemberInfo> members() const;  // the others, named as far as anybody knows
    bool kick(std::uint8_t slot);                        // host
    void before_big_send();                              // host: asks the relay for the room's reserve

    void leave();  // the player ends the visit: LEAVE, the files deleted, a hosted room closed
    void drop();   // the session was lost with the connection: forget the link without LEAVE (the files stay, for a resume)
    void shutdown();  // at quit: leave()

    std::vector<Note> take_notes();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace online_play
