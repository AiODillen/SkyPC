#include "invasion_model.hpp"

#include <algorithm>

namespace invasion {
namespace {

constexpr uint16_t kSecondary = 600, kLastSpecies = 554, kLastItem = 1399, kLastMove = 558;
constexpr size_t kSkillDigits = 18;
constexpr char kDigits[] = "0123456789abcdef";

std::string hex(std::string_view bytes) {
    std::string out;
    for (const char ch : bytes) {
        const uint8_t b = uint8_t(ch);
        out += kDigits[b >> 4];
        out += kDigits[b & 15];
    }
    return out;
}
int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
bool unhex(std::string_view text, std::string& out) {
    if (text.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = digit(text[i]), lo = digit(text[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out += char(hi << 4 | lo);
    }
    return true;
}

// The pieces of `text` between `separator`s (an empty text: one empty piece).
std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> out;
    for (;;) {
        const size_t at = text.find(separator);
        out.push_back(text.substr(0, at));
        if (at == std::string_view::npos) return out;
        text.remove_prefix(at + 1);
    }
}

// A decimal number of low..high, nothing else.
template <class T>
bool number(std::string_view text, uint32_t low, uint32_t high, T& out) {
    if (text.empty() || text.size() > 6) return false;
    uint32_t v = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + uint32_t(c - '0');
    }
    if (v < low || v > high) return false;
    out = T(v);
    return true;
}

bool parse_move(std::string_view text, Move& m) {
    const auto f = split(text, '-');
    return f.size() == 4 && number(f[0], 1, kLastMove, m.id) && number(f[1], 0, 99, m.boost) &&
           number(f[2], 0, 999, m.power) && number(f[3], 0, 125, m.accuracy);
}

bool parse_member(std::string_view text, Member& m) {
    const auto f = split(text, '.');
    if (f.size() != 12) return false;
    if (!number(f[0], 1, kSecondary + kLastSpecies, m.species) || excluded_species(m.species)) return false;
    if (!number(f[1], 1, 100, m.level) || !number(f[2], 1, 999, m.hp) || !number(f[3], 0, 255, m.atk) ||
        !number(f[4], 0, 255, m.spa) || !number(f[5], 0, 255, m.def) || !number(f[6], 0, 255, m.spd) ||
        !number(f[7], 1, 999, m.iq))
        return false;
    std::string skills;
    if (f[8].size() != kSkillDigits || !unhex(f[8], skills)) return false;
    std::copy(skills.begin(), skills.end(), m.skills.begin());
    if (!number(f[9], 0, kLastItem, m.item)) return false;
    if (!unhex(f[10], m.nick) || !name_ok(m.nick)) return false;
    const auto moves = split(f[11], '_');
    if (moves.size() > kMaxMoves) return false;
    for (const std::string_view part : moves) {
        Move move;
        if (!parse_move(part, move)) return false;
        for (const Move& had : m.moves)
            if (had.id == move.id) return false;
        m.moves.push_back(move);
    }
    return true;
}

}  // namespace

bool excluded_species(uint16_t species) {
    const uint16_t base = species >= kSecondary ? uint16_t(species - kSecondary) : species;
    // 0 and everything past 554 are no species. Of the rest (EU names): 537-551 "??????????", 553 "Decoy", 554 "Statue".
    return base < 1 || base > kLastSpecies || (base >= 537 && base <= 551) || base == 553 || base == 554;
}

bool name_ok(std::string_view bytes) {
    if (bytes.size() > kMaxName) return false;
    for (const char ch : bytes) {
        const uint8_t c = uint8_t(ch);
        if (!((c >= 0x20 && c <= 0x7e) || c >= 0xa1) || c == '[' || c == ']') return false;
    }
    return true;
}

std::string encode(const Team& t) {
    std::string out = "1/" + hex(t.name);
    for (const Member& m : t.members) {
        out += '/';
        for (const uint32_t v : {uint32_t(m.species), uint32_t(m.level), uint32_t(m.hp), uint32_t(m.atk), uint32_t(m.spa),
                                 uint32_t(m.def), uint32_t(m.spd), uint32_t(m.iq)})
            out += std::to_string(v) + '.';
        out += hex({reinterpret_cast<const char*>(m.skills.data()), m.skills.size()}) + '.';
        out += std::to_string(m.item) + '.' + hex(m.nick) + '.';
        for (size_t i = 0; i < m.moves.size(); ++i) {
            const Move& v = m.moves[i];
            if (i) out += '_';
            out += std::to_string(v.id) + '-' + std::to_string(v.boost) + '-' + std::to_string(v.power) + '-' + std::to_string(v.accuracy);
        }
    }
    return out;
}

std::optional<Team> parse(std::string_view text) {
    if (text.size() > kMaxText) return std::nullopt;
    const auto parts = split(text, '/');
    if (parts.size() < 3 || parts.size() > 2 + kMaxMembers || parts[0] != "1") return std::nullopt;
    Team t;
    if (!unhex(parts[1], t.name) || t.name.empty() || !name_ok(t.name)) return std::nullopt;
    for (size_t i = 2; i < parts.size(); ++i) {
        Member m;
        if (!parse_member(parts[i], m)) return std::nullopt;
        t.members.push_back(std::move(m));
    }
    return t;
}

std::string without_names(std::string_view text) {
    std::optional<Team> t = parse(text);
    if (!t) return {};
    t->name = "Team";
    for (Member& m : t->members) m.nick.clear();
    return encode(*t);
}

}  // namespace invasion
