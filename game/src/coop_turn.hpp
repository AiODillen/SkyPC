#pragma once
// The co-op turn indicator (docs/COOP.md "Turn indicator"): who is at turn in a dungeon with 2-4 players. Pure functions of
// what the hooks already publish (cfie::coop_acting_slot, coop_input_phase, coop_acts_mask ...), so nothing here touches the
// game, the emulation or the network: it is only the picture of the pill at the top of the dungeon view. Unit-tested without
// a ROM (tests/test_turn_state.cpp).
#include <cstdint>
#include <string>

namespace coop {

// What the game and the session say right now. Seats are team slots 0-3 (player N = slot N - 1, as the input router has it);
// a mask holds one bit per seat.
struct TurnInput {
    bool shown = false;         // a dungeon is on with co-op (or a seamless run) and 2+ players; false: the pill is hidden
    int players = 0;            // 2-4
    int view = -1;              // the seat this game plays; -1: all of them on this PC (one or two pads)
    int acting = -1;            // the seat whose input is awaited, or was last (cfie::coop_acting_slot); -1 none
    bool input_phase = false;   // the players' choosing part of the round is on (not the animations and the enemies' turns)
    bool enemy_in_view = false; // an enemy is in view of a player's Pokemon: the turn waits for whoever is acting
    unsigned acts = 0;          // seats with a turn in this part of the round (0: not known)
    unsigned lost = 0;          // seats whose player is gone (their Pokemon does not wait for anyone)
    int answering = 0;          // 1-based player who is answering a question of the game (recruiting, forgetting a move); 0 none
};

enum class TurnKind : std::uint8_t {
    Hidden,
    FreeRoam,    // no enemy in view: nobody waits, everyone walks
    YourTurn,    // this game's player chooses now
    TheirTurn,   // another player chooses now: this game waits for them
    PadTurn,     // one PC for all: the player whose pad is read now
    Away,        // the seat that would choose is gone (its Pokemon acts by itself)
    Resolving,   // the moves, the partners' and the enemies' turns are being shown
    Answering,   // a player answers a question (recruiting, which move to forget)
};

// One chip per player: where it stands in this part of the round.
enum class Chip : std::uint8_t {
    None,      // not in the game
    Done,      // has chosen
    Choosing,  // is choosing
    Waiting,   // has not chosen yet
    Idle,      // has no turn in this part of the round (a slower Pokemon)
    Free,      // free roam: nobody waits
    Away,      // gone
};

struct TurnState {
    TurnKind kind = TurnKind::Hidden;
    int seat = -1;         // the player the kind is about (YourTurn, TheirTurn, PadTurn, Away, Answering), else -1
    bool mine = false;     // ... and it is this game's own player (Answering: this player is the one asked)
    int players = 0;       // chips shown
    Chip chip[4] = {};
    bool operator==(const TurnState& o) const {
        return kind == o.kind && seat == o.seat && mine == o.mine && players == o.players && chip[0] == o.chip[0] && chip[1] == o.chip[1] &&
               chip[2] == o.chip[2] && chip[3] == o.chip[3];
    }
    bool operator!=(const TurnState& o) const { return !(*this == o); }
};

// The state for these inputs (no memory: the same inputs give the same state).
TurnState turn_state(const TurnInput& in);

// Keeps the picture from flickering: a new state is shown once it has held for `hold` frames (the hand-over from one player to
// the next and each step of a free-roam round are a frame or two long). Appearing and vanishing are at once.
class TurnTracker {
public:
    explicit TurnTracker(unsigned hold = 6) : hold_(hold) {}
    const TurnState& update(std::uint64_t frame, const TurnInput& in);
    const TurnState& state() const { return shown_; }
    void reset() { *this = TurnTracker(hold_); }

private:
    unsigned hold_;
    TurnState shown_, candidate_;
    std::uint64_t since_ = 0;
};

// The words. `names` are the Pokemon's nicknames by seat (may be empty strings). Player N is 1-based.
std::string turn_headline(const TurnState& s, const char* const (&names)[4]);
const char* chip_word(Chip c);
// The same for one seat as a log line: "waiting P2 (slot 1) [P1 done]" and the like (EOS_COOP_TRACE, the scenarios' expects).
std::string turn_trace(const TurnState& s);

// The colours of the four players (colour-blind safe, after Okabe and Ito), as "#rrggbb". The number is always shown too.
const char* seat_colour(int seat);

}  // namespace coop
