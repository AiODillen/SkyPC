#include "native_ui_check.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace eos::native_ui {
namespace {

// The journal's lines by glyph-top y (window px): the text of each, runs joined left to right.
std::map<int, std::string> lines_by_y(const Window& w) {
    auto runs = Snapshot::runs(w);
    std::sort(runs.begin(), runs.end(), [](const TextRun& a, const TextRun& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
    std::map<int, std::string> out;
    for (const auto& r : runs) {
        auto& t = out[r.y];
        if (!t.empty()) t += ' ';
        t += r.text;
    }
    return out;
}

// The journal line under the game's arrow (its y), or -1: the arrow's screen y is within 6 px of the line's glyph top.
int arrow_line(const Window& w, const std::map<int, std::string>& lines, const Window::InputCursor& arrow) {
    int best = -1, dist = 7;
    for (const auto& [y, text] : lines) {
        const int d = std::abs(y - (arrow.y - w.y));
        if (d < dist) dist = d, best = y;
    }
    return best;
}

std::string norm(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) if (std::isalnum(c) || c >= 0x80) out += char(std::tolower(c));
    return out;
}

std::string quoted(const std::map<int, std::string>& lines, int y) {
    const auto it = lines.find(y);
    return it == lines.end() ? std::string("(none)") : "'" + it->second + "' (y " + std::to_string(y) + ")";
}

void add(std::vector<CheckIssue>& out, const Window& w, const char* panel, const std::string& what) {
    char head[96];
    std::snprintf(head, sizeof head, "%s fn=%08x slot=%d: ", panel, w.fn, int(w.key.slot));
    out.push_back({w.fn, int(w.key.slot), head + what});
}

}  // namespace

// A panel drawn from the journal (rich, advanced, collection, moves lists): its bar line against the game's arrow.
void check_panel(std::vector<CheckIssue>& out, const Window& w, const char* panel) {
    const auto lines = lines_by_y(w);
    if (lines.empty()) return;  // (nothing printed yet: the panel is not drawn either)
    const Window::InputCursor* arrow = w.input_cursor.shown ? &w.input_cursor : w.game_cursor.shown ? &w.game_cursor : nullptr;
    const int native = Snapshot::bar_line(w);
    // (no arrow shown: some windows point at their row another way, so only a shown arrow is a reference)
    if (!arrow) return;
    const int game = arrow_line(w, lines, *arrow);
    if (game < 0) return;  // (the arrow is beside no printed line: a scroll or a redraw in progress)
    if (native < 0) add(out, w, panel, "the game's arrow is on " + quoted(lines, game) + " but the native panel shows no bar");
    else if (native != game) add(out, w, panel, "the game's arrow is on " + quoted(lines, game) + " but the native bar is on " + quoted(lines, native));
}

// A Simple/Parent menu drawn natively from its rows: the selected row's label against the line under the game's arrow.
void check_menu(std::vector<CheckIssue>& out, const Window& w) {
    if (!w.game_cursor.shown) return;
    const auto lines = lines_by_y(w);
    const int game = arrow_line(w, lines, w.game_cursor);
    if (game < 0) return;
    if (!w.cursor || w.selected >= w.rows.size()) {
        add(out, w, "menu", "the game's arrow is on " + quoted(lines, game) + " but the native menu shows no bar");
        return;
    }
    const std::string label = norm(w.rows[w.selected].label), line = norm(lines.at(game));
    if (label.empty() || line.find(label) == std::string::npos)
        add(out, w, "menu", "the game's arrow is on " + quoted(lines, game) + " but the native bar is on '" + w.rows[w.selected].label + "'");
}

std::vector<CheckIssue> check_snapshot(const Snapshot& s) {
    std::vector<CheckIssue> out;
    if (const auto* w = s.menu()) check_menu(out, *w);
    for (const auto* w : s.rich_menus()) check_panel(out, *w, "rich menu");
    if (const auto* w = s.advanced()) check_panel(out, *w, "advanced menu");
    if (const auto* w = s.collection()) check_panel(out, *w, "collection menu");
    if (const auto* w = s.moves()) check_panel(out, *w, "moves list");
    return out;
}

std::vector<CheckIssue> Checker::frame(const Snapshot& s) {
    const auto now = check_snapshot(s);
    std::vector<Seen> next;
    std::vector<CheckIssue> report;
    for (const auto& issue : now) {
        Seen e{issue.what, 1, false};
        for (const auto& old : seen_)
            if (old.key == issue.what) e = old, ++e.frames;
        if (e.frames >= kFrames && !e.reported) e.reported = true, report.push_back(issue);
        next.push_back(e);
    }
    seen_ = std::move(next);
    return report;
}

}  // namespace eos::native_ui
