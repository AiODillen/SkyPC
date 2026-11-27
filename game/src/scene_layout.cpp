#include "scene_layout.hpp"

#include <cctype>
#include <cstdlib>
#include <sstream>

namespace eos::scene {

namespace {
const char kBuiltin[] =
#include "scene_layouts.inc"
    ;

bool parse_int(const std::string& s, int* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 0);
    if (*end || v < -1 || v > 0xFFFF) return false;
    *out = int(v);
    return true;
}
}  // namespace

const char* builtin_table() { return kBuiltin; }

bool Row::matches(const Key& k) const {
    return (map < 0 || map == k.map) && (enter < 0 || enter == k.enter) && (chapter < 0 || chapter == k.chapter)
           && (step < 0 || step == k.step) && (ovl < 0 || ((k.overlays >> ovl) & 1))
           && (script.empty() || k.script == script
               || (script.back() == '*' && k.script.compare(0, script.size() - 1, script, 0, script.size() - 1) == 0)
               || (k.script.size() > script.size() && k.script.compare(k.script.size() - script.size(), script.size(), script) == 0
                   && k.script[k.script.size() - script.size() - 1] == '/'));
}

bool Table::parse(const std::string& text, std::vector<std::string>* errors) {
    rows_.clear();
    fit_rows_.clear();
    std::istringstream in(text);
    std::string line;
    bool ok = true;
    for (int n = 1; std::getline(in, line); ++n) {
        std::string note;
        if (const auto hash = line.find('#'); hash != std::string::npos) {
            note = line.substr(hash + 1);
            line.resize(hash);
        }
        while (!note.empty() && std::isspace(uint8_t(note.front()))) note.erase(note.begin());
        while (!note.empty() && std::isspace(uint8_t(note.back()))) note.pop_back();
        std::istringstream words(line);
        std::string w, why;
        Row r;
        r.line = n;
        r.note = note;
        bool any = false, show = false, is_fit = false;
        while (words >> w && why.empty()) {
            if (!any && w == "fit") { is_fit = true, show = true, any = true; continue; }
            any = true;
            const auto eq = w.find('=');
            if (eq == std::string::npos) { why = "expected name=value: " + w; break; }
            const std::string name = w.substr(0, eq), value = w.substr(eq + 1);
            if (name == "map" || name == "enter" || name == "ovl") {
                int v;
                if (!parse_int(value, &v) || (name == "ovl" && (v < 0 || v > 63))) why = "bad number: " + w;
                else (name == "map" ? r.map : name == "enter" ? r.enter : r.ovl) = v;
            } else if (name == "script") {
                if (value.empty()) why = "empty script";
                else r.script = value;
            } else if (name == "chapter") {  // chapter=M or chapter=M.S (the game's scenario_main pair)
                const auto dot = value.find('.');
                if (!parse_int(value.substr(0, dot), &r.chapter)
                    || (dot != std::string::npos && !parse_int(value.substr(dot + 1), &r.step)))
                    why = "bad chapter: " + w;
            } else if (name == "show") {
                show = true;
                if (value == "top") r.show = Show::Top;
                else if (value == "bottom") r.show = Show::Bottom;
                else if (value == "auto") r.show = Show::Auto;
                else if (value == "both") r.show = Show::Both;
                else why = "show must be top, bottom, both or auto: " + w;
            } else if (name == "other") {
                if (value == "overlay") r.other = Other::Overlay;
                else if (value == "hide") r.other = Other::Hide;
                else if (value == "talk") r.other = Other::Talk;
                else why = "other must be overlay, hide or talk: " + w;
            } else {
                why = "unknown field: " + name;
            }
        }
        if (!any) continue;  // blank or comment line
        if (why.empty() && !show) why = "missing show=";
        if (why.empty() && r.map < 0 && r.enter < 0 && r.chapter < 0 && r.ovl < 0 && r.script.empty())
            why = "a row needs at least one of map/enter/chapter/ovl/script";
        if (!why.empty()) {
            ok = false;
            if (errors) errors->push_back("line " + std::to_string(n) + ": " + why);
            continue;
        }
        (is_fit ? fit_rows_ : rows_).push_back(std::move(r));
    }
    return ok;
}

const Row* Table::find(const Key& k) const {
    for (const Row& r : rows_)
        if (r.matches(k)) return &r;
    return nullptr;
}

bool Table::fits(const Key& k) const {
    for (const Row& r : fit_rows_)
        if (r.matches(k)) return true;
    return false;
}

std::string describe(const Key& k) {
    std::string s = "chapter=" + std::to_string(k.chapter) + "." + std::to_string(k.step) + " map=" + std::to_string(k.map)
                    + " enter=" + std::to_string(k.enter) + " ovl=";
    bool first = true;
    for (int i = 0; i < 64; ++i)
        if ((k.overlays >> i) & 1) {
            s += (first ? "" : ",") + std::to_string(i);
            first = false;
        }
    if (!k.script.empty()) s += " script=" + k.script;
    return s;
}

}  // namespace eos::scene
