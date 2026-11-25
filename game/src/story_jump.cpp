#include "story_jump.hpp"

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
        char kind[16], dash_or_dungeon[16], routine[96];
        int a = 0, b = 0;
        Point p;
        if (std::sscanf(line.c_str(), "%15s %d %d %15s %95s", kind, &a, &b, dash_or_dungeon, routine) == 5 && std::string(kind) == "start") {
            p.chapter = a, p.step = b, p.routine = routine;
        } else if (std::sscanf(line.c_str(), "%15s %d %15s %d %95s", kind, &a, dash_or_dungeon, &b, routine) == 5 && std::string(kind) == "return") {
            p.back_from_dungeon = true, p.chapter = a, p.dungeon = b, p.routine = routine;
        } else {
            if (errors) errors->push_back("line " + std::to_string(n) + ": " + line);
            continue;
        }
        points_.push_back(p);
    }
}

std::string Table::spec(const Point& p) {
    if (p.back_from_dungeon) return "r" + std::to_string(p.chapter) + (p.dungeon >= 0 ? ":" + std::to_string(p.dungeon) : "");
    return std::to_string(p.chapter) + (p.step ? "." + std::to_string(p.step) : "");
}

std::string Table::label(const Point& p) {
    std::string s = "Chapter " + std::to_string(p.chapter);
    if (p.back_from_dungeon) s += p.dungeon >= 0 ? " back from dungeon " + std::to_string(p.dungeon) : " back from its dungeon";
    else s += p.step ? " step " + std::to_string(p.step) : " start";
    return s + " (" + p.routine + ")";
}

const Point* Table::find(const std::string& text) const {
    for (const Point& p : points_)
        if (text == label(p) || text == spec(p)) return &p;
    if (text.empty()) return nullptr;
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
        if (p.chapter != chapter || p.back_from_dungeon != back) continue;
        if (!first) first = &p;
        if (back ? p.dungeon == dungeon : p.step == step) return &p;
        if (!back && p.step == 0) zero = &p;
        if (back && p.dungeon < 0) dflt = &p;
    }
    return back ? (dflt ? dflt : first) : (zero ? zero : first);
}

}  // namespace eos::story
