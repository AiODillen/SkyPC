#include "story_jump.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace eos::story {

void Table::parse(const std::string& text, std::vector<std::string>* errors) {
    points_.clear();
    std::istringstream in(text);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (line.empty() || line[0] == '#') continue;
        char kind[16], dash_or_dungeon[16], level[16], routine[96];
        int a = 0, b = 0;
        Point p;
        if (std::sscanf(line.c_str(), "%15s %d %d %15s %95s", kind, &a, &b, dash_or_dungeon, routine) == 5 && std::string(kind) == "start") {
            p.chapter = a, p.step = b, p.routine = routine;
        } else if (std::sscanf(line.c_str(), "%15s %d %15s %d %95s", kind, &a, dash_or_dungeon, &b, routine) == 5 && std::string(kind) == "return") {
            p.kind = Kind::Back, p.chapter = a, p.dungeon = b, p.routine = routine;
        } else if (std::sscanf(line.c_str(), "%15s %d %15s %15s %95s", kind, &a, dash_or_dungeon, level, routine) == 5 && std::string(kind) == "scene") {
            p.kind = Kind::Scene, p.chapter = a, p.level = level, p.routine = routine;
        } else if (std::sscanf(line.c_str(), "%15s %d %15s %15s %95s", kind, &a, dash_or_dungeon, dash_or_dungeon, routine) == 5 && std::string(kind) == "routine") {
            p.kind = Kind::Routine, p.chapter = a, p.routine = routine;
        } else {
            if (errors) errors->push_back("line " + std::to_string(n) + ": " + line);
            continue;
        }
        points_.push_back(p);
    }
}

std::string Table::spec(const Point& p) {
    if (p.kind == Kind::Scene) return "s:" + p.level + "/" + p.routine;
    if (p.kind == Kind::Routine) return "x:" + p.routine;
    if (p.kind == Kind::Back) return "r" + std::to_string(p.chapter) + (p.dungeon >= 0 ? ":" + std::to_string(p.dungeon) : "");
    return std::to_string(p.chapter) + (p.step ? "." + std::to_string(p.step) : "");
}

std::string Table::label(const Point& p) {
    if (p.kind == Kind::Scene) return p.routine + " (" + p.level + ")";
    if (p.kind == Kind::Routine) return p.routine;
    std::string s = p.kind == Kind::Back ? (p.dungeon >= 0 ? "Back from dungeon " + std::to_string(p.dungeon) : std::string("Back from its dungeon"))
                                         : (p.step ? "Step " + std::to_string(p.step) : std::string("Start"));
    return s + " (" + p.routine + ")";
}

std::string Table::chapter_label(int chapter) {
    if (chapter == 100) return "Special episodes";
    if (chapter == 101) return "Other stories";
    if (chapter == 102) return "Title and common scenes";
    // SCENARIO_MAIN is one ahead of the chapter cards: 1 (EVENT_M00) is the questionnaire and the first beach scenes,
    // 2 (EVENT_M01, Beach Cave) is the game's "Chapter 1", 3 (EVENT_M02, the guild, Drenched Bluff) its "Chapter 2".
    if (chapter == 1) return "Prologue  [story 1]";
    return "Chapter " + std::to_string(chapter - 1) + "  [story " + std::to_string(chapter) + "]";
}

std::vector<int> Table::chapters() const {
    std::vector<int> out;
    for (const Point& p : points_)
        if (std::find(out.begin(), out.end(), p.chapter) == out.end()) out.push_back(p.chapter);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<const Point*> Table::of_chapter(int chapter) const {
    std::vector<const Point*> out;
    for (const Point& p : points_)
        if (p.chapter == chapter) out.push_back(&p);
    return out;
}

const Point* Table::find(const std::string& text) const {
    for (const Point& p : points_)
        if (text == label(p) || text == spec(p)) return &p;
    if (text.empty()) return nullptr;
    if (text.size() > 2 && text[1] == ':' && (text[0] == 'x' || text[0] == 's')) return nullptr;  // (an unknown routine or scene)
    const bool back = text[0] == 'r';
    char* end = nullptr;
    const char* s = text.c_str() + (back ? 1 : 0);
    const long chapter = std::strtol(s, &end, 10);
    if (end == s) return nullptr;
    int step = 0, dungeon = -1;
    if (back && *end == ':') dungeon = int(std::strtol(end + 1, nullptr, 10));
    if (!back && *end == '.') step = int(std::strtol(end + 1, nullptr, 10));
    const Point *first = nullptr, *zero = nullptr, *dflt = nullptr;
    for (const Point& p : points_) {
        if (p.chapter != chapter || p.kind == Kind::Routine || p.kind == Kind::Scene || (p.kind == Kind::Back) != back) continue;
        if (!first) first = &p;
        if (back ? p.dungeon == dungeon : p.step == step) return &p;
        if (!back && p.step == 0) zero = &p;
        if (back && p.dungeon < 0) dflt = &p;
    }
    return back ? (dflt ? dflt : first) : (zero ? zero : first);
}

}  // namespace eos::story
