#include "coop_turn.hpp"

namespace coop {

namespace {
bool bit(unsigned mask, int i) { return mask >> i & 1; }
}  // namespace

TurnState turn_state(const TurnInput& in) {
    TurnState s;
    if (!in.shown || in.players < 2) return s;
    s.players = in.players > 4 ? 4 : in.players;
    const int n = s.players;
    const bool acting_ok = in.acting >= 0 && in.acting < n;
    const bool asked = in.answering >= 1 && in.answering <= n;
    // Who has a turn in this part of the round: an unknown mask counts everybody.
    const auto acts = [&](int i) { return in.acts == 0 || bit(in.acts, i); };
    // The headline first, then the chips that go with it.
    if (asked) {
        s.kind = TurnKind::Answering, s.seat = in.answering - 1, s.mine = in.view < 0 || s.seat == in.view;
    } else if (!in.enemy_in_view) {
        s.kind = TurnKind::FreeRoam;
    } else if (!in.input_phase || !acting_ok) {
        s.kind = TurnKind::Resolving;
    } else if (bit(in.lost, in.acting)) {
        s.kind = TurnKind::Away, s.seat = in.acting;
    } else if (in.view < 0) {
        s.kind = TurnKind::PadTurn, s.seat = in.acting, s.mine = true;
    } else if (in.acting == in.view) {
        s.kind = TurnKind::YourTurn, s.seat = in.acting, s.mine = true;
    } else {
        s.kind = TurnKind::TheirTurn, s.seat = in.acting;
    }
    for (int i = 0; i < n; ++i) {
        Chip& c = s.chip[i];
        if (bit(in.lost, i)) c = Chip::Away;
        else if (s.kind == TurnKind::FreeRoam) c = Chip::Free;
        else if (s.kind == TurnKind::Answering) c = i == s.seat ? Chip::Choosing : Chip::Waiting;
        else if (!acts(i)) c = Chip::Idle;
        else if (s.kind == TurnKind::Resolving) c = Chip::Done;
        else c = i < in.acting ? Chip::Done : i == in.acting ? Chip::Choosing : Chip::Waiting;
    }
    return s;
}

const TurnState& TurnTracker::update(std::uint64_t frame, const TurnInput& in) {
    const TurnState now = turn_state(in);
    if (now == shown_) {
        candidate_ = now;
        return shown_;
    }
    if (now.kind == TurnKind::Hidden || shown_.kind == TurnKind::Hidden) {  // (appearing and vanishing at once)
        shown_ = candidate_ = now;
        return shown_;
    }
    if (now != candidate_) candidate_ = now, since_ = frame;
    if (frame - since_ >= hold_) shown_ = now;
    return shown_;
}

namespace {
std::string player(int seat, const char* name) {
    std::string t = "Player " + std::to_string(seat + 1);
    if (name && *name) t += " (" + std::string(name) + ")";
    return t;
}
}  // namespace

std::string turn_headline(const TurnState& s, const char* const (&names)[4]) {
    const char* name = s.seat >= 0 && s.seat < 4 ? names[s.seat] : "";
    switch (s.kind) {
        case TurnKind::Hidden: return "";
        case TurnKind::FreeRoam: return "Free roam: walk freely";
        case TurnKind::YourTurn: return "YOUR TURN";
        case TurnKind::TheirTurn: return "Waiting for " + player(s.seat, name);
        case TurnKind::PadTurn: {
            std::string t = "PLAYER " + std::to_string(s.seat + 1);
            if (name && *name) t += ": " + std::string(name);
            return t;
        }
        case TurnKind::Away: return "Player " + std::to_string(s.seat + 1) + " (AI)";
        case TurnKind::Resolving: return "Moves resolving...";
        case TurnKind::Answering:
            return s.mine ? "You are answering a question" : "Player " + std::to_string(s.seat + 1) + " is answering a question";
    }
    return "";
}

const char* chip_word(Chip c) {
    switch (c) {
        case Chip::None: return "";
        case Chip::Done: return "done";
        case Chip::Choosing: return "choosing";
        case Chip::Waiting: return "waiting";
        case Chip::Idle: return "no turn";
        case Chip::Free: return "free";
        case Chip::Away: return "AI";
    }
    return "";
}

std::string turn_trace(const TurnState& s) {
    std::string t;
    const std::string p = "P" + std::to_string(s.seat + 1);
    switch (s.kind) {
        case TurnKind::Hidden: return "hidden";
        case TurnKind::FreeRoam: t = "free roam"; break;
        case TurnKind::YourTurn: t = "your turn " + p; break;
        case TurnKind::TheirTurn: t = "waiting for " + p; break;
        case TurnKind::PadTurn: t = "pad turn " + p; break;
        case TurnKind::Away: t = "away " + p; break;
        case TurnKind::Resolving: t = "resolving"; break;
        case TurnKind::Answering: t = std::string(s.mine ? "answering (you) " : "answering ") + p; break;
    }
    t += " [";
    for (int i = 0; i < s.players; ++i) t += (i ? "," : "") + std::string(chip_word(s.chip[i]));
    return t + "]";
}

const char* seat_colour(int seat) {
    static const char* const kColours[4] = {"#56b4e9", "#e69f00", "#009e73", "#cc79a7"};  // sky blue, orange, green, pink
    return kColours[seat < 0 ? 0 : seat > 3 ? 3 : seat];
}

}  // namespace coop
