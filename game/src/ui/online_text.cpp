#include "online_text.hpp"

#include <algorithm>
#include <cstdint>

namespace netui {
namespace {

// The next code point of `s` at `i`; a broken sequence gives U+FFFD for each byte it cannot use.
std::uint32_t next_code_point(std::string_view s, std::size_t& i) {
    const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(s[at]); };
    const unsigned char first = byte(i++);
    if (first < 0x80) return first;
    int more;
    std::uint32_t cp, least;
    if ((first & 0xE0) == 0xC0) more = 1, cp = first & 0x1F, least = 0x80;
    else if ((first & 0xF0) == 0xE0) more = 2, cp = first & 0x0F, least = 0x800;
    else if ((first & 0xF8) == 0xF0) more = 3, cp = first & 0x07, least = 0x10000;
    else return 0xFFFD;
    std::size_t at = i;
    for (int k = 0; k < more; k++, at++) {
        if (at >= s.size() || (byte(at) & 0xC0) != 0x80) return 0xFFFD;
        cp = cp << 6 | (byte(at) & 0x3F);
    }
    if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0xFFFD;
    i = at;
    return cp;
}

bool is_break(std::uint32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029; }

// Characters that draw nothing or change how their neighbours are drawn.
bool is_invisible(std::uint32_t c) {
    struct Range { std::uint32_t from, to; };
    static constexpr Range kRanges[] = {
        {0x0000, 0x001F}, {0x007F, 0x009F}, {0x00AD, 0x00AD}, {0x034F, 0x034F}, {0x061C, 0x061C}, {0x115F, 0x1160},
        {0x17B4, 0x17B5}, {0x180B, 0x180F}, {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x206F}, {0x3164, 0x3164},
        {0xFDD0, 0xFDEF}, {0xFE00, 0xFE0F}, {0xFEFF, 0xFEFF}, {0xFFA0, 0xFFA0}, {0xFFF0, 0xFFFB}, {0xFFFE, 0xFFFF},
        {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF},
    };
    return std::any_of(std::begin(kRanges), std::end(kRanges), [c](const Range& r) { return c >= r.from && c <= r.to; });
}

void put(std::string& out, std::uint32_t c) {
    if (c < 0x80) out += char(c);
    else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 0x3F));
    else if (c < 0x10000) out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 0x3F)), out += char(0x80 | (c & 0x3F));
    else out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 0x3F)), out += char(0x80 | (c >> 6 & 0x3F)), out += char(0x80 | (c & 0x3F));
}

bool digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool hex(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

}  // namespace

std::string clean_text(std::string_view untrusted, std::size_t max_chars) {
    std::u32string kept;
    bool gap = false;
    for (std::size_t i = 0; i < untrusted.size() && kept.size() <= max_chars;) {
        const std::uint32_t c = next_code_point(untrusted, i);
        if (is_break(c)) {
            gap = !kept.empty();
        } else if (!is_invisible(c)) {
            if (gap) kept += U' ';
            gap = false;
            kept += char32_t(c);
        }
    }
    const bool cut = kept.size() > max_chars;
    if (cut) kept.resize(max_chars > 0 ? max_chars - 1 : 0);
    std::string out;
    for (const char32_t c : kept) put(out, c);
    if (cut) put(out, 0x2026);
    return out;
}

std::string toast_text(std::string_view untrusted, std::size_t max_chars) {
    std::string out = clean_text(untrusted, max_chars);
    if (!out.empty() && out.front() == '<') out.insert(0, " ");
    return out;
}

std::string escape_rml(std::string_view untrusted, std::size_t max_chars) {
    std::string out;
    for (const char c : clean_text(untrusted, max_chars)) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

bool valid_tag_input(std::string_view tag) {
    const std::size_t at = tag.find('#');
    if (at == std::string_view::npos || at == 0 || at > 40 || tag.find('#', at + 1) != std::string_view::npos) return false;
    return tag.size() - at - 1 == 4 && digits(tag.substr(at + 1));
}

std::string preset_title(int id) {
    if (id >= 0 && std::size_t(id) < kPresets.size()) return std::string(kPresets[std::size_t(id)]);
    return "Unknown title (#" + std::to_string(id) + ")";
}
std::string tag_name(int id) {
    if (id >= 0 && std::size_t(id) < kTags.size()) return std::string(kTags[std::size_t(id)]);
    return "Tag #" + std::to_string(id);
}

std::string build_id_of(std::string_view version, std::string_view git_rev) {
    long long parts[4] = {0, 0, 0, 0};  // major, minor, patch, revision
    std::size_t i = 0;
    for (int k = 0; k < 4 && i < version.size(); k++) {
        const std::size_t from = i;
        while (i < version.size() && version[i] >= '0' && version[i] <= '9') parts[k] = std::min(parts[k] * 10 + (version[i++] - '0'), 999LL);
        if (i == from) break;
        if (i >= version.size() || (version[i] != '.' && version[i] != '-')) break;
        i++;
    }
    std::string id = std::to_string(parts[0] * 1000000 + std::min(parts[1], 99LL) * 10000 + std::min(parts[2], 99LL) * 100 +
                                    std::min(parts[3], 99LL));
    // "v1.2.3-12-g1a2b3c4-dirty" (git describe) or a bare commit.
    std::string_view commit;
    if (const std::size_t g = git_rev.rfind("-g"); g != std::string_view::npos) commit = git_rev.substr(g + 2);
    else commit = git_rev;
    commit = commit.substr(0, commit.find('-'));
    if (commit.size() >= 6 && hex(commit)) id += "-" + std::string(commit.substr(0, 12));
    return id;
}

}  // namespace netui
