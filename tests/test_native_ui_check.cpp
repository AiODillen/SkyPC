// native_ui_check: the native selection against the game's arrow (the job board's two-line rows, a hidden native bar).
#include "native_ui_check.hpp"
#include <cstdio>
#include <string>

using namespace eos::native_ui;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// A line of text in the window's journal at glyph-top y.
static void print(Window& w, int y, const std::string& text) {
    int x = 8;
    for (const char c : text) {
        GlyphAtom g; g.requested_code = uint8_t(c); g.x = x; g.y = y; g.advance = 6;
        w.text.glyphs.push_back(g);
        x += 6;
    }
}

// The Job Bulletin Board's list: four jobs of two lines each (title at y 16, 42, ...; place 13 px lower), the window at screen y 16.
static Window job_board(uint32_t selected, int arrow_screen_y) {
    Window w; w.fn = 0x0202CAFC; w.kind = Kind::AdvancedMenu; w.y = 16; w.count = 7; w.selected = selected; w.row_line = 1;
    print(w, 2, "Job Bulletin Board");
    const char* titles[] = {"Find Blast Seed.", "Find Sleep Seed.", "Find Blast Seed.", "Please help Kabuto!"};
    for (int j = 0; j < 4; ++j) { print(w, 16 + 26 * j, titles[j]); print(w, 29 + 26 * j, "Beach Cave B2F"); }
    w.game_cursor.shown = true; w.game_cursor.kind = 1; w.game_cursor.y = arrow_screen_y;
    return w;
}

int main() {
    // The game's arrow on job 2's title (screen y 58 = line 42): the bar must be there (it once went to job 1's place line).
    {
        auto w = job_board(1, 58);
        CHECK(Snapshot::bar_line(w) == 42);
        std::vector<CheckIssue> out; check_panel(out, w, "collection menu");
        CHECK(out.empty());
    }
    // The old rule (selected + row_line as a line number, no arrow): the checker reports the difference against the game's arrow.
    {
        auto w = job_board(1, 58);
        w.game_cursor.shown = false;
        const int old_line = Snapshot::bar_line(w);  // (selected 1 + title line: line 2 = job 1's place, y 29)
        CHECK(old_line == 29);
        w.game_cursor.shown = true;
        w.input_cursor = {};  // (bar_line would now follow the arrow: check a window whose native bar is elsewhere)
        std::vector<CheckIssue> out;
        Window stale = w; stale.cursor = false;  // (no native bar: the Destination list's lost cursor)
        check_panel(out, stale, "advanced menu");
        CHECK(out.size() == 1 && out[0].what.find("shows no bar") != std::string::npos);
    }
    // A Simple menu drawn from its rows: the selected label must be the line under the arrow.
    {
        Window m; m.fn = 0x0202B8BC; m.kind = Kind::SimpleMenu; m.y = 8;
        print(m, 4, "Job Bulletin Board"); print(m, 20, "Job List"); print(m, 36, "Exit");
        for (const char* l : {"Job Bulletin Board", "Job List", "Exit"}) { Row r; r.label = l; r.enabled = true; m.rows.push_back(r); }
        m.game_cursor.shown = true; m.game_cursor.kind = 1; m.game_cursor.y = 8 + 20;
        m.selected = 1;
        std::vector<CheckIssue> ok; check_menu(ok, m); CHECK(ok.empty());
        m.selected = 0;
        std::vector<CheckIssue> bad; check_menu(bad, m);
        CHECK(bad.size() == 1 && bad[0].what.find("'Job List'") != std::string::npos);
    }
    // Checker: a difference is reported once, after it lasted kFrames frames.
    {
        Checker c; Snapshot s;
        int reported = 0;
        for (int f = 0; f < 10; ++f) reported += int(c.frame(s).size());
        CHECK(reported == 0);
    }
    if (failures) return 1;
    std::puts("native_ui_check: ok");
    return 0;
}
