// See invasion_director.hpp. Europe; the layout is pmdsky-debug's struct monster and struct team_member_table.
#include "invasion_director.hpp"

#include <algorithm>
#include <cstdio>

namespace invasion {
namespace {

constexpr uint32_t kDungeonPtr = 0x02354138, kTeamEntities = 0x12B28, kTeamName = 0x022AC258;
constexpr uint32_t kItemTablePtr = 0x020AFF78, kMoveDataPtr = 0x020AFFB0, kTeamTablePtr = 0x020B138C;
constexpr uint32_t kActiveRoster = 0x984C, kTeamMemberSize = 0x68, kTeamMemberId = 0xC, kTeamMemberName = 0x5E;
constexpr uint32_t kEntityMonster = 0xB4, kCannotGiveItems = 0x161;  // (set for guests)
constexpr uint8_t kCategoryHeldItems = 4;
constexpr int kSettleFrames = 60;

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// A game string of at most ten bytes, without what the others would refuse.
std::string text(const ledger::Mem& m, uint32_t at) {
    std::string out;
    for (uint32_t i = 0; i < kMaxName; ++i) {
        const char c = char(m.r8(at + i));
        if (!c) break;
        if (name_ok(std::string(1, c))) out += c;
    }
    return out;
}

std::optional<Member> read_member(const ledger::Mem& m, uint32_t info) {
    const auto held = [](uint32_t v, uint32_t low, uint32_t high) { return std::clamp(v, low, high); };
    Member out;
    out.species = uint16_t(m.r16(info + 2));
    if (excluded_species(out.species)) return std::nullopt;
    out.level = uint8_t(held(m.r8(info + 0xA), 1, 100));
    out.iq = uint16_t(held(m.r16(info + 0xE), 1, 999));
    out.hp = uint16_t(held(m.r16(info + 0x12) + m.r16(info + 0x16), 1, 999));
    out.atk = uint8_t(m.r8(info + 0x1A)), out.spa = uint8_t(m.r8(info + 0x1B));
    out.def = uint8_t(m.r8(info + 0x1C)), out.spd = uint8_t(m.r8(info + 0x1D));
    for (uint32_t i = 0; i < out.skills.size(); ++i) out.skills[i] = uint8_t(m.r8(info + 0x9C + i));
    const uint32_t items = m.r32(kItemTablePtr), item = m.r16(info + 0x66);
    if ((m.r8(info + 0x62) & 1) && item < 1400 && in_ram(items) && m.r8(items + item * 16 + 4) == kCategoryHeldItems)
        out.item = uint16_t(item);
    const uint32_t moves = m.r32(kMoveDataPtr);
    for (uint32_t i = 0; i < kMaxMoves && in_ram(moves); ++i) {
        const uint32_t at = info + 0x124 + 8 * i;
        if (!(m.r8(at) & 1)) continue;
        Move v;
        v.id = uint16_t(m.r16(at + 4));
        if (!v.id || v.id > 558 || std::any_of(out.moves.begin(), out.moves.end(), [&](const Move& had) { return had.id == v.id; }))
            continue;
        v.boost = uint8_t(held(m.r8(at + 7), 0, 99));
        v.power = uint16_t(held(m.r16(moves + v.id * 26), 0, 999));
        v.accuracy = uint8_t(held(m.r8(moves + v.id * 26 + 0xA), 0, 125));
        out.moves.push_back(v);
    }
    if (out.moves.empty()) return std::nullopt;
    // The nickname is the active roster's, if that entry is this monster.
    const uint32_t table = m.r32(kTeamTablePtr), slot = m.r16(info + 0xC);
    const uint32_t roster = in_ram(table) ? m.r32(table + kActiveRoster) : 0;
    if (in_ram(roster) && slot < kMaxMembers && m.r16(roster + slot * kTeamMemberSize + kTeamMemberId) == out.species)
        out.nick = text(m, roster + slot * kTeamMemberSize + kTeamMemberName);
    return out;
}

}  // namespace

std::optional<Team> read_own_team(const ledger::Mem& m) {
    const uint32_t d = m.r32(kDungeonPtr);
    if (!in_ram(d)) return std::nullopt;
    Team out;
    out.name = text(m, kTeamName);
    if (out.name.empty()) out.name = "Team";
    for (uint32_t i = 0; i < kMaxMembers; ++i) {
        const uint32_t e = m.r32(d + kTeamEntities + 4 * i);
        if (!in_ram(e) || m.r32(e) != 1) continue;
        const uint32_t info = m.r32(e + kEntityMonster);
        if (!in_ram(info) || m.r8(info + kCannotGiveItems)) continue;
        if (auto member = read_member(m, info)) out.members.push_back(std::move(*member));
    }
    if (out.members.empty() || !parse(encode(out))) return std::nullopt;
    return out;
}

std::optional<Director::Ask> Director::entry(const Seen& s, bool share, bool invasions,
                                             const std::function<std::optional<std::string>()>& team, bool bounties) {
    if (s.run != run_) {
        run_ = s.run;
        frames_ = 0, rolled_floor_ = -1;
        if (held_) std::fprintf(stderr, "invasion: candidate dropped (run over)\n");
        held_.reset();
    }
    if (run_.empty() || run_ == asked_ || !s.dungeon || (!share && !invasions && !bounties)) return std::nullopt;
    if (++frames_ <= kSettleFrames) return std::nullopt;
    const std::optional<std::string> t = team();
    if (!t) return std::nullopt;
    asked_ = run_;
    return Ask{run_, *t, invasions && s.cleared && !s.coop, bounties && !s.coop};
}

void Director::offer(online::Candidate c) {
    if (c.run.empty() || c.run != run_) {
        std::fprintf(stderr, "invasion: candidate dropped (run over)\n");
        return;
    }
    held_ = std::move(c);
}

std::optional<std::string> Director::roll(const Seen& s, bool invasions, int rate, uint32_t random) {
    if (!held_ || !invasions || s.run != held_->run || !s.dungeon || !s.cleared || s.coop || s.floor == rolled_floor_)
        return std::nullopt;
    rolled_floor_ = s.floor;
    const int chance = std::min(100, rate <= 0 ? held_->chance / 2 : rate >= 2 ? held_->chance * 2 : held_->chance);
    if (int(random % 100) >= chance) return std::nullopt;
    return held_->token + " " + std::to_string(held_->reward) + " " + held_->team;
}

void Director::arrived(const std::string& token) {
    if (held_ && held_->token == token) held_.reset();
}

}  // namespace invasion
