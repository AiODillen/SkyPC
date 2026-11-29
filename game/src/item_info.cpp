#include "item_info.hpp"

#include "ntr/rom.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace eos::item_info {
namespace {
std::mutex mutex;
Info current;

void utf8(std::string& out, unsigned char c) {
    if (c < 0x80) out += char(c);
    else out += char(0xC0 | (c >> 6)), out += char(0x80 | (c & 0x3F));
}
void escaped(std::string& out, unsigned char c) {
    if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '&') out += "&amp;";
    else utf8(out, c);
}
// Colours of the game's [CS:x] text codes as the panel shows them (E: terms, K: Pokémon, I: items, others: emphasis).
const char* colour(char c) {
    switch (c) {
    case 'K': return "#7fd6ff";
    case 'I': return "#ffb35c";
    case 'E': return "#ffe27a";
    default: return "#ffe27a";
    }
}
const char* category_name(int c) {
    switch (c) {
    case 0: return "Thrown item (straight)";
    case 1: return "Thrown item (arc)";
    case 2: return "Berry, Seed or Drink";
    case 3: return "Food or Gummi";
    case 4: return "Held item";
    case 5: return "TM / HM";
    case 6: return "Money";
    case 9: return "Orb";
    case 10: return "Link Box";
    case 11: return "Used TM";
    case 12: case 13: case 14: return "Treasure Box";
    case 15: return "Exclusive item";
    default: return "Item";
    }
}
const char* move_category_name(int c) { return c == 0 ? "Physical" : c == 1 ? "Special" : "Other"; }
}  // namespace

void publish(const Info& info) {
    std::lock_guard lock(mutex);
    current = info;
}
Info latest() {
    std::lock_guard lock(mutex);
    return current;
}

bool Strings::load(const std::vector<uint8_t>& rom, char language) {
    data_.clear();
    try {
        const ntr::Rom r = ntr::Rom::from_bytes(rom);
        auto f = r.find_file(std::string("MESSAGE/text_") + language + ".str");
        if (!f) f = r.find_file("MESSAGE/text_e.str");
        if (!f) return false;
        const auto bytes = r.fat_file(f->id);
        data_.assign(bytes.begin(), bytes.end());
    } catch (const std::exception&) {
        data_.clear();
    }
    return !data_.empty();
}

std::string Strings::raw(uint32_t id) const {
    if (id == 0 || data_.size() < 4) return {};
    auto rd = [&](size_t at) { return uint32_t(data_[at]) | uint32_t(data_[at+1]) << 8 | uint32_t(data_[at+2]) << 16 | uint32_t(data_[at+3]) << 24; };
    const uint32_t count = rd(0) / 4;
    if (id > count || size_t(id) * 4 > data_.size()) return {};
    const uint32_t at = rd(size_t(id - 1) * 4);
    std::string s;
    for (size_t i = at; i < data_.size() && data_[i]; ++i) s += char(data_[i]);
    return s;
}

std::string plain(const std::string& raw) {
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '[') {
            const size_t e = raw.find(']', i);
            if (e != std::string::npos) { i = e; continue; }
        }
        if (raw[i] == '\n') { out += ' '; continue; }
        utf8(out, (unsigned char)raw[i]);
    }
    return out;
}

std::string html(const std::string& raw_in) {
    // Later pages ([C]) and the help lines with button icons ("Select detail: ...") are the game's own controls: not shown.
    std::string raw = raw_in.substr(0, raw_in.find("[C]"));
    std::string kept;
    for (size_t start = 0; start <= raw.size();) {
        size_t end = raw.find('\n', start);
        if (end == std::string::npos) end = raw.size();
        const std::string line = raw.substr(start, end - start);
        if (line.find("[M:B") == std::string::npos && line.find("[CLUM_SET") == std::string::npos) kept += line + '\n';
        start = end + 1;
    }
    while (!kept.empty() && (kept.back() == '\n' || kept.back() == ' ')) kept.pop_back();
    std::string out;
    bool span = false;
    int newlines = 0;
    for (size_t i = 0; i < kept.size(); ++i) {
        const char c = kept[i];
        if (c == '[') {
            const size_t e = kept.find(']', i);
            if (e == std::string::npos) break;
            const std::string tag = kept.substr(i + 1, e - i - 1);
            i = e;
            if (tag.rfind("CS:", 0) == 0 && tag.size() > 3) {
                if (span) out += "</span>";
                out += std::string("<span style=\"color: ") + colour(tag[3]) + "\">";
                span = true;
            } else if (tag == "CR") {
                if (span) out += "</span>";
                span = false;
            } else if (tag == "BAR") {
                if (span) out += "</span>";
                span = false;
                out += "<div class=\"rule\"/>";
                newlines = 2;  // (the rule ends the line: the line break after it is not drawn)
            } else if (tag.rfind("M:S", 0) == 0) {
                out += "<span style=\"color: #ffe27a\">*</span>";  // (a rarity star: the game font has no \u2605)
            }
            continue;  // ([LS:n] / [LE] links, icons and other codes: dropped)
        }
        if (c == '\n') {
            if (++newlines <= 2) out += "<br/>";
            continue;
        }
        newlines = 0;
        escaped(out, (unsigned char)c);
    }
    if (span) out += "</span>";
    return out;
}

int iq_skill(const std::string& label, const Strings& text) {
    for (uint32_t id = 1; id < kIqCount; ++id) {
        const std::string name = plain(text.raw(kIqNameBase + id));
        if (name.size() < 3) continue;
        // (the row is the name after the guest's check-mark icon, read as "?" or a space)
        if (label.size() >= name.size() && label.compare(label.size() - name.size(), name.size(), name) == 0) {
            const size_t at = label.size() - name.size();
            if (at == 0 || !std::isalnum((unsigned char)label[at - 1])) return int(id);
        }
    }
    return -1;
}

int move_by_name(const std::string& label, const Strings& text) {
    static std::vector<std::string> names;  // (read once: the language does not change while a ROM runs)
    static const Strings* from = nullptr;
    if (from != &text || names.empty()) {
        names.assign(kMoveCount, std::string());
        for (uint32_t id = 1; id < kMoveCount; ++id) names[id] = plain(text.raw(kMoveNameBase + id));
        from = &text;
    }
    int best = -1;
    size_t best_len = 0;
    for (uint32_t id = 1; id < kMoveCount; ++id) {
        const std::string& n = names[id];
        if (n.size() <= best_len || n.empty() || n[0] == '[' || n[0] == '?') continue;
        const size_t at = label.find(n);
        // (a whole name: what follows is not a letter, e.g. "Tackle" in "Tackle   30/30", not "Pound" in "Pounding")
        if (at != std::string::npos && (at + n.size() == label.size() || !std::isalpha((unsigned char)label[at + n.size()])))
            best = int(id), best_len = n.size();
    }
    return best;
}

std::string move_html(const Move& m, const Strings& text) {
    const auto esc = [](const std::string& t) {
        std::string o;
        for (char c : t) { if (c == '<') o += "&lt;"; else if (c == '&') o += "&amp;"; else o += c; }
        return o;
    };
    // The type in the game's type colours (the move list's own colours are not per type).
    static const char* const kTypeColour[] = {"#a8a8a8", "#c8c8a8", "#f08030", "#6890f0", "#78c850", "#f8d030", "#98d8d8", "#d84838",
                                              "#b058b0", "#e0c068", "#a890f0", "#f85888", "#a8b820", "#b8a038", "#8060a8", "#7038f8",
                                              "#906858", "#b8b8d0", "#a8a8a8"};
    const int type = m.type >= 0 && m.type < 19 ? m.type : 0;
    std::string out = "<div class=\"info-name\">" + esc(plain(text.raw(kMoveNameBase + uint32_t(m.id))));
    if (m.ginseng > 0) out += " +" + std::to_string(m.ginseng);
    out += "</div><div class=\"info-line\"><span style=\"color:" + std::string(kTypeColour[type]) + "\">" + esc(plain(text.raw(kTypeNameBase + uint32_t(type))))
           + "</span> &#183; " + move_category_name(m.category) + "</div>";
    // The numbers the Info pages show as stars, in a small grid: Power, Accuracy, PP (and hits / critical chance when they matter).
    const auto cell = [](const std::string& label, const std::string& value) {
        return "<div class=\"move-stat\"><div class=\"move-stat-label\">" + label + "</div><div class=\"move-stat-value\">" + value + "</div></div>";
    };
    const std::string power = m.category == 2 || m.power <= 0 ? "-" : std::to_string(m.power + m.ginseng);
    const std::string accuracy = m.accuracy >= 125 || m.accuracy <= 0 ? "Sure hit" : std::to_string(m.accuracy) + "%";
    const std::string pp = m.pp >= 0 ? std::to_string(m.pp) + "/" + std::to_string(m.max_pp) : std::to_string(m.max_pp);
    out += "<div class=\"move-stats\">" + cell("Power", power) + cell("Accuracy", accuracy) + cell("PP", pp);
    if (m.strikes > 1) out += cell("Hits", std::to_string(m.strikes));
    out += "</div>";
    std::string range = plain(text.raw(kRangeBase + uint32_t(m.range)));
    out += "<div class=\"info-line\"><span class=\"move-range-label\">Range</span> " + esc(range) + "</div>";
    // The description: the Info text's first page ("Basic Information"), without its heading and the page-turn line.
    const std::string raw = text.raw(kMoveInfoBase + uint32_t(m.id));
    std::string desc;
    size_t start = raw.find('\n');
    start = start == std::string::npos ? raw.size() : start + 1;
    for (size_t at = start; at < raw.size();) {
        size_t end = raw.find('\n', at);
        if (end == std::string::npos) end = raw.size();
        const std::string line = raw.substr(at, end - at);
        if (line.rfind("[C]", 0) == 0 || line.find("[CLUM_SET") != std::string::npos) break;
        desc += line + "\n";
        at = end + 1;
    }
    while (!desc.empty() && desc.back() == '\n') desc.pop_back();
    out += "<div class=\"rule\"/><div class=\"info-text\">" + html(desc) + "</div>";
    return out;
}

std::string iq_html(int skill, const Strings& text) {
    std::string out = "<div class=\"info-name\">";
    for (unsigned char c : plain(text.raw(kIqNameBase + uint32_t(skill)))) {
        if (c == '<') out += "&lt;"; else if (c == '&') out += "&amp;"; else out += char(c);
    }
    out += "</div><div class=\"info-line\">IQ skill</div><div class=\"rule\"/><div class=\"info-text\">" +
           html(text.raw(kIqDescBase + uint32_t(skill))) + "</div>";
    return out;
}

std::string panel_html(const Info& info, const Strings& text) {
    std::string out = "<div class=\"info-name\">";
    for (unsigned char c : plain(text.raw(kNameBase + uint32_t(info.item)))) {
        if (c == '<') out += "&lt;"; else if (c == '&') out += "&amp;"; else out += char(c);
    }
    out += "</div><div class=\"info-line\">";
    out += category_name(info.category);
    out += "</div>";
    char buf[160];
    if (info.buy > 0 || info.sell > 0) {
        std::snprintf(buf, sizeof buf, "<div class=\"info-line\">Buy %d &#183; Sell %d</div>", info.buy, info.sell);
        out += buf;
    }
    if (info.move >= 0) {
        std::string type;
        for (unsigned char c : plain(text.raw(info.type_string))) type += char(c);
        std::snprintf(buf, sizeof buf, "<div class=\"info-line\">%s/%s &#183; Power %d &#183; Accuracy %d%% &#183; PP %d</div>",
                      type.c_str(), move_category_name(info.move_category), info.power, info.accuracy, info.pp);
        out += buf;
    }
    out += "<div class=\"rule\"/><div class=\"info-text\">" + html(text.raw(kLongBase + uint32_t(info.item))) + "</div>";
    return out;
}
}  // namespace eos::item_info
