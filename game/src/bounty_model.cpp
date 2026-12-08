// The state string (docs/superpowers/plans/2026-12-04-wanted-team-bounties.md):
//   "1" ";" made-today ";" [ bounty { "+" bounty } ] ";" [ run ]
//   bounty = type,dungeon,floor,client,target,description,token,item,attempted,team[,backup,original x 3]  (type 11)
//   run    = floorkey,pending,token,[ id:item { "*" id:item } ],waiting
#include "bounty_model.hpp"

#include <algorithm>
#include <charconv>

#include "invasion_model.hpp"

namespace bounty {
namespace {

constexpr uint16_t kSecondary = 600, kLastId = 1154, kLastItem = 1399;
constexpr size_t kMaxUp = 4, kMaxWaiting = 3;

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> out;
    for (;;) {
        const size_t at = text.find(separator);
        out.push_back(text.substr(0, at));
        if (at == std::string_view::npos) return out;
        text.remove_prefix(at + 1);
    }
}
template <class T>
bool number(std::string_view text, int64_t low, int64_t high, T& out) {
    int64_t v = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (error != std::errc{} || end != text.data() + text.size() || v < low || v > high) return false;
    out = T(v);
    return true;
}
bool token_ok(std::string_view t) { return t.size() == 32 && t.find_first_not_of("0123456789abcdef") == std::string_view::npos; }

bool parse_bounty(std::string_view text, Bounty& b) {
    const auto f = split(text, ',');
    Job& j = b.job;
    if (f.size() < 10 || !number(f[0], kTypeArrest, kTypeChallenge, j.type) || f.size() != (j.type == kTypeChallenge ? 14u : 10u))
        return false;
    if ( !number(f[1], 1, 255, j.dungeon) || !number(f[2], 1, 255, j.floor) ||
        !number(f[3], 1, kLastId, j.client) || !number(f[4], 1, kLastId, j.target) ||
        !number(f[5], INT32_MIN, INT32_MAX, j.description) || !token_ok(f[6]) || !number(f[7], 0, kLastItem, b.item) ||
        !number(f[8], 0, 1, b.attempted) || !invasion::parse(f[9]))
        return false;
    b.token = f[6], b.team = f[9];
    if (j.type != kTypeChallenge) return true;
    if (invasion::parse(f[9])->members.size() < 3 || !number(f[10], 1, kLastId, j.backup)) return false;
    for (size_t i = 0; i < b.original.size(); ++i)
        if (!number(f[11 + i], 1, kLastId, b.original[i])) return false;
    return true;
}
bool parse_run(std::string_view text, Run& r) {
    const auto f = split(text, ',');
    if (f.size() != 5 || !number(f[0], 0, 0xffff, r.floor_key) || !number(f[1], 0, 1, r.pending) || !token_ok(f[2]) ||
        !number(f[4], 0, kMaxWaiting, r.waiting))
        return false;
    r.token = f[2];
    if (f[3].empty()) return true;
    for (const std::string_view one : split(f[3], '*')) {
        const auto pair = split(one, ':');
        invasion::Invader v;
        if (pair.size() != 2 || !number(pair[0], 0, UINT32_MAX, v.id) || !number(pair[1], 0, kLastItem, v.item)) return false;
        r.up.push_back(v);
    }
    return r.up.size() <= kMaxUp;
}

// The form a job may name in place of one the game's check refuses (EU ids).
uint16_t ordinary_form(uint16_t base) {
    if (base >= 202 && base <= 228) return 201;  // Unown
    if (base >= 380 && base <= 382) return 379;  // Castform
    if (base >= 419 && base <= 421) return 418;  // Deoxys
    if (base == 279) return 278;                 // Kecleon, purple
    if (base == 384) return 383;                 // Celebi, shiny
    if (base == 461) return 460;                 // Cherrim
    if (base == 535) return 534;                 // Shaymin, Sky
    if (base == 536) return 529;                 // Giratina, Origin
    return base;
}

}  // namespace

std::string encode(const State& s) {
    std::string out = std::string("1;") + (s.made_today ? "1" : "0") + ";";
    for (size_t i = 0; i < s.list.size(); ++i) {
        const Bounty& b = s.list[i];
        if (i) out += '+';
        out += std::to_string(b.job.type) + ',' + std::to_string(b.job.dungeon) + ',' + std::to_string(b.job.floor) + ',' +
               std::to_string(b.job.client) + ',' + std::to_string(b.job.target) + ',' + std::to_string(b.job.description) + ',' +
               b.token + ',' + std::to_string(b.item) + ',' + (b.attempted ? "1," : "0,") + b.team;
        if (b.job.type == kTypeChallenge) {
            out += ',' + std::to_string(b.job.backup);
            for (const uint16_t species : b.original) out += ',' + std::to_string(species);
        }
    }
    out += ';';
    if (s.run) {
        const Run& r = *s.run;
        out += std::to_string(r.floor_key) + (r.pending ? ",1," : ",0,") + r.token + ',';
        for (size_t i = 0; i < r.up.size(); ++i)
            out += (i ? "*" : "") + std::to_string(r.up[i].id) + ':' + std::to_string(r.up[i].item);
        out += ',' + std::to_string(r.waiting);
    }
    return out;
}

std::optional<State> parse(std::string_view text) {
    if (text.size() > kMaxState) return std::nullopt;
    const auto parts = split(text, ';');
    State s;
    if (parts.size() != 4 || parts[0] != "1" || !number(parts[1], 0, 1, s.made_today)) return std::nullopt;
    if (!parts[2].empty())
        for (const std::string_view one : split(parts[2], '+')) {
            Bounty b;
            if (!parse_bounty(one, b) || s.list.size() >= kMaxBounties) return std::nullopt;
            s.list.push_back(std::move(b));
        }
    if (!parts[3].empty()) {
        Run r;
        if (!parse_run(parts[3], r)) return std::nullopt;
        for (const Bounty& b : s.list)
            if (b.token == r.token)
                if (const auto team = invasion::parse(b.team); !team || r.waiting >= team->members.size()) return std::nullopt;
        s.run = std::move(r);
    }
    return s;
}

std::vector<uint16_t> species_candidates(uint16_t species) {
    const bool female = species >= kSecondary;
    const uint16_t base = ordinary_form(female ? uint16_t(species - kSecondary) : species);
    std::vector<uint16_t> out;
    for (const uint16_t v : {species, uint16_t(female ? base + kSecondary : base), base})
        if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
    return out;
}

std::optional<size_t> choose(std::span<const Job> board, const std::function<bool(uint8_t)>& cleared) {
    for (size_t i = 0; i < board.size(); ++i) {
        const Job& j = board[i];
        if (j.status == kStatusBoard && j.type == kTypeArrest && j.subtype <= kLastPlainArrest && j.dungeon && j.floor && cleared(j.dungeon)) return i;
    }
    return std::nullopt;
}

bool open_letter(const Job& cafe) {
    return cafe.status == kStatusBoard && cafe.type == kTypeChallenge && cafe.subtype == kNormalChallenge && cafe.dungeon &&
           cafe.floor && cafe.client && cafe.target && cafe.backup;
}

void prune(State& s, std::span<const Job> board, std::span<const Job> accepted) {
    std::erase_if(s.list, [&](const Bounty& b) {
        const auto here = [&](const Job& j) { return j.status && j.same(b.job); };
        return std::none_of(board.begin(), board.end(), here) && std::none_of(accepted.begin(), accepted.end(), here);
    });
    if (s.run && std::none_of(s.list.begin(), s.list.end(), [&](const Bounty& b) { return b.token == s.run->token; })) s.run.reset();
}

std::vector<size_t> failed(const State& s, std::span<const Job> accepted) {
    std::vector<size_t> out;
    for (size_t i = accepted.size(); i-- > 0;) {
        const Job& j = accepted[i];
        if (!j.status || j.status == kStatusCompleted) continue;
        if (std::any_of(s.list.begin(), s.list.end(), [&](const Bounty& b) { return b.job.type == kTypeArrest && b.attempted && b.job.same(j); })) out.push_back(i);
    }
    return out;
}

}  // namespace bounty
