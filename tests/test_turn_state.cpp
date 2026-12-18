// The co-op turn indicator's state (game/src/coop_turn.cpp): who is shown at turn in each phase of a round, the chips, the words,
// the hold that keeps the pill from flickering and the players' colours. Pure functions: no ROM, no game.
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

#include "coop_turn.hpp"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            failures++;                                                          \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

using namespace coop;

namespace {

// A fight (enemy in view) of `players`, this game plays `view`, `acting` chooses now.
TurnInput fight(int players, int view, int acting) {
    TurnInput in;
    in.shown = true, in.players = players, in.view = view, in.acting = acting;
    in.input_phase = true, in.enemy_in_view = true;
    return in;
}

const char* const kNames[4] = {"Pikachu", "Eevee", "", "Gible"};

void test_hidden() {
    TurnInput in = fight(2, 0, 0);
    in.shown = false;
    CHECK(turn_state(in).kind == TurnKind::Hidden);  // town, single player, the setting off: nothing
    in = fight(1, 0, 0);
    CHECK(turn_state(in).kind == TurnKind::Hidden);  // one player is no co-op
    CHECK(turn_headline(turn_state(in), kNames).empty());
    CHECK(turn_trace(TurnState{}) == "hidden");
}

void test_turns() {
    // Your own turn: the chips before you are done, you are choosing, the others wait.
    TurnState s = turn_state(fight(3, 1, 1));
    CHECK(s.kind == TurnKind::YourTurn && s.seat == 1 && s.mine && s.players == 3);
    CHECK(s.chip[0] == Chip::Done && s.chip[1] == Chip::Choosing && s.chip[2] == Chip::Waiting && s.chip[3] == Chip::None);
    CHECK(turn_headline(s, kNames) == "YOUR TURN");
    // Another player's turn: this game waits for them, with the nickname.
    s = turn_state(fight(2, 0, 1));
    CHECK(s.kind == TurnKind::TheirTurn && s.seat == 1 && !s.mine);
    CHECK(s.chip[0] == Chip::Done && s.chip[1] == Chip::Choosing);
    CHECK(turn_headline(s, kNames) == "Waiting for Player 2 (Eevee)");
    // ... without a known nickname just the number.
    s = turn_state(fight(3, 0, 2));
    CHECK(turn_headline(s, kNames) == "Waiting for Player 3");
    // The first player's own turn: nobody has chosen yet.
    s = turn_state(fight(4, 0, 0));
    CHECK(s.kind == TurnKind::YourTurn && s.chip[0] == Chip::Choosing && s.chip[1] == Chip::Waiting && s.chip[3] == Chip::Waiting);
    // One PC: whoever's pad is read shows as PLAYER N: NAME, never "your turn" or "waiting for".
    s = turn_state(fight(2, -1, 1));
    CHECK(s.kind == TurnKind::PadTurn && s.seat == 1);
    CHECK(turn_headline(s, kNames) == "PLAYER 2: Eevee");
    CHECK(turn_headline(turn_state(fight(3, -1, 2)), kNames) == "PLAYER 3");
    // A seat that is not in the game (acting beyond the players) is not guessed at.
    CHECK(turn_state(fight(2, 0, 3)).kind == TurnKind::Resolving);
    CHECK(turn_state(fight(2, 0, -1)).kind == TurnKind::Resolving);
}

void test_speed_mask() {
    // Player 2's Pokemon is slower: no turn in this fraction. It shows as such, not as waiting, and the order skips it.
    TurnInput in = fight(3, 0, 0);
    in.acts = 0b101;
    TurnState s = turn_state(in);
    CHECK(s.chip[0] == Chip::Choosing && s.chip[1] == Chip::Idle && s.chip[2] == Chip::Waiting);
    in.acting = 2;
    s = turn_state(in);
    CHECK(s.chip[0] == Chip::Done && s.chip[1] == Chip::Idle && s.chip[2] == Chip::Choosing);
    // No mask yet (0): everybody takes part.
    in.acts = 0;
    CHECK(turn_state(in).chip[1] == Chip::Done);
}

void test_resolving_and_free_roam() {
    // The players have chosen; the moves, the partners and the enemies are shown: everyone done, nobody awaited.
    TurnInput in = fight(3, 1, 0);
    in.input_phase = false;
    in.acts = 0b011;
    TurnState s = turn_state(in);
    CHECK(s.kind == TurnKind::Resolving && s.seat == -1);
    CHECK(s.chip[0] == Chip::Done && s.chip[1] == Chip::Done && s.chip[2] == Chip::Idle);
    CHECK(turn_headline(s, kNames) == "Moves resolving...");
    // No enemy in view: free roam, whether or not a turn is open (each step is a round of its own).
    in.enemy_in_view = false;
    s = turn_state(in);
    CHECK(s.kind == TurnKind::FreeRoam && s.chip[0] == Chip::Free && s.chip[1] == Chip::Free && s.chip[2] == Chip::Free);
    in.input_phase = true;
    CHECK(turn_state(in).kind == TurnKind::FreeRoam);
    CHECK(turn_headline(s, kNames) == "Free roam: walk freely");
}

void test_away_and_answers() {
    // A player who left: their chip says so, and when their turn comes the headline does too (their Pokemon is the AI's).
    TurnInput in = fight(3, 0, 1);
    in.lost = 0b010;
    TurnState s = turn_state(in);
    CHECK(s.kind == TurnKind::Away && s.seat == 1 && s.chip[1] == Chip::Away && s.chip[0] == Chip::Done && s.chip[2] == Chip::Waiting);
    CHECK(turn_headline(s, kNames) == "Player 2 (AI)");
    in.acting = 2;
    s = turn_state(in);
    CHECK(s.kind == TurnKind::TheirTurn && s.chip[1] == Chip::Away && s.chip[2] == Chip::Choosing);
    // A question (recruiting, which move to forget): its player answers, the others wait, whatever the round was doing.
    in = fight(2, 0, 0);
    in.answering = 2;
    s = turn_state(in);
    CHECK(s.kind == TurnKind::Answering && s.seat == 1 && !s.mine);
    CHECK(s.chip[1] == Chip::Choosing && s.chip[0] == Chip::Waiting);
    CHECK(turn_headline(s, kNames) == "Player 2 is answering a question");
    in.view = 1;
    s = turn_state(in);
    CHECK(s.mine && turn_headline(s, kNames) == "You are answering a question");
    in.enemy_in_view = false, in.input_phase = false;
    CHECK(turn_state(in).kind == TurnKind::Answering);
    in.answering = 3;  // (not a player of this game)
    CHECK(turn_state(in).kind != TurnKind::Answering);
}

void test_chip_words_and_trace() {
    CHECK(std::string(chip_word(Chip::Done)) == "done" && std::string(chip_word(Chip::Choosing)) == "choosing" &&
          std::string(chip_word(Chip::Waiting)) == "waiting");
    CHECK(turn_trace(turn_state(fight(3, 0, 1))) == "waiting for P2 [done,choosing,waiting]");
    CHECK(turn_trace(turn_state(fight(2, 0, 0))) == "your turn P1 [choosing,waiting]");
    CHECK(turn_trace(turn_state(fight(2, -1, 1))) == "pad turn P2 [done,choosing]");
    TurnInput in = fight(2, 0, 0);
    in.enemy_in_view = false;
    CHECK(turn_trace(turn_state(in)) == "free roam [free,free]");
    in.enemy_in_view = true, in.input_phase = false;
    CHECK(turn_trace(turn_state(in)) == "resolving [done,done]");
}

void test_hold() {
    TurnTracker t(6);
    TurnInput hidden;
    CHECK(t.update(0, hidden).kind == TurnKind::Hidden);
    // Appearing is at once.
    CHECK(t.update(1, fight(2, 0, 0)).kind == TurnKind::YourTurn);
    // The hand-over to the next player has a frame or two with no turn open: not shown.
    TurnInput gap = fight(2, 0, 1);
    gap.input_phase = false;
    for (int f = 2; f < 5; ++f) CHECK(t.update(f, gap).kind == TurnKind::YourTurn);
    CHECK(t.update(5, fight(2, 0, 1)).kind == TurnKind::YourTurn);  // (a candidate again, the count starts over)
    for (int f = 6; f < 10; ++f) CHECK(t.update(f, fight(2, 0, 1)).kind == TurnKind::YourTurn);
    CHECK(t.update(11, fight(2, 0, 1)).kind == TurnKind::TheirTurn);  // held 6 frames
    // A change that does not hold never shows.
    for (int f = 12; f < 40; ++f) {
        TurnInput in = fight(2, 0, 1);
        if (f % 4 == 0) in.input_phase = false;  // (flickers every 4 frames)
        CHECK(t.update(f, in).kind == TurnKind::TheirTurn);
    }
    // Vanishing (the dungeon is over, the setting off) is at once, and it comes back at once.
    CHECK(t.update(41, hidden).kind == TurnKind::Hidden);
    CHECK(t.update(42, fight(2, 0, 0)).kind == TurnKind::YourTurn);
    t.reset();
    CHECK(t.state().kind == TurnKind::Hidden);
}

void test_colours() {
    std::set<std::string> seen;
    for (int i = 0; i < 4; ++i) {
        const std::string c = seat_colour(i);
        CHECK(c.size() == 7 && c[0] == '#');
        seen.insert(c);
    }
    CHECK(seen.size() == 4);  // four different colours (Okabe and Ito's: told apart with the usual colour vision deficiencies)
    CHECK(std::string(seat_colour(-1)) == seat_colour(0) && std::string(seat_colour(9)) == seat_colour(3));
    // The colour is never the only cue: every headline about a player carries the number, every chip its word.
    for (int p = 0; p < 4; ++p) {
        const TurnState s = turn_state(fight(4, 0, p));
        const std::string h = turn_headline(s, kNames);
        CHECK(p == 0 ? h == "YOUR TURN" : h.find(std::to_string(p + 1)) != std::string::npos);
        for (int i = 0; i < 4; ++i) CHECK(std::strlen(chip_word(s.chip[i])) > 0);
    }
}

}  // namespace

int main() {
    test_hidden();
    test_turns();
    test_speed_mask();
    test_resolving_and_free_roam();
    test_away_and_answers();
    test_chip_words_and_trace();
    test_hold();
    test_colours();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("turn state: ok");
    return 0;
}
