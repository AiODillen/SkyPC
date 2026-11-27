// Hand-made single-screen layouts for scenes that use both DS screens (GOALS.md: "Two-screen scenes"). A table names each
// scene by the game's own story/map ids and says which DS screen is shown and where the other screen's windows go
// (drawn natively). Scenes not in the table keep the automatic choice (Presenter::track). The built-in table is
// game/src/scene_layouts.txt (compiled in); a scene_layouts.txt next to settings.ini replaces it (user layouts).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace eos::scene {

// The game's scene identity, read from its script variables (SCRIPT_VARS_VALUES, EU 0x022AB9EC; pmdsky-debug
// struct script_var_value_table): ground_map +0x34, ground_enter +0x30 (s16), scenario_main +0xBC (chapter, step).
// `overlays` = the loaded overlays (bit n = overlay n), for the screens outside ground mode (title, questionnaire).
// `script` = the scene's main script request (screen_survey::script, e.g. "request/6/11/M01A0103"; "none" outside ground mode).
struct Key {
    int map = -1, enter = -1, chapter = -1, step = -1;
    uint64_t overlays = 0;
    std::string script;
    bool operator==(const Key&) const = default;
};
constexpr uint32_t kScriptVars = 0x022AB9EC;  // EU

// the physical DS screen shown; Both: the two stacked as on the DS (scenic pictures), gliding back to one screen while the other is blank
enum class Show { Auto, Top, Bottom, Both };
// The hidden screen's windows: drawn natively over the shown screen, not at all, or only its talk box (with the portrait)
enum class Other { Overlay, Hide, Talk };

struct Row {
    // Match fields (-1 = any). `ovl`: an overlay that must be loaded (-1 = any).
    int map = -1, enter = -1, chapter = -1, step = -1, ovl = -1;
    std::string script;  // the script request, whole, its last part ("M01A0103") or a prefix ending in * ("request/3/*"); empty = any
    Show show = Show::Auto;
    Other other = Other::Overlay;
    std::string note;  // the scene's name, for people reading the table
    int line = 0;      // source line, for messages
    bool matches(const Key& k) const;
};

class Table {
public:
    // Parses the table text; bad lines are skipped and reported in `errors` ("line N: why").
    bool parse(const std::string& text, std::vector<std::string>* errors = nullptr);
    // The first row that matches, or nullptr.
    const Row* find(const Key& k) const;
    // Rows written "fit map=201 ...  # note" (same match fields, no show/other): a scene whose view is kept to the map's own width
    // (no black past the map's edges: the window's bars are filled with the blurred picture and the camera hardly moves). Any
    // matching row counts, independent of the first-match row above.
    bool fits(const Key& k) const;
    size_t size() const { return rows_.size(); }
    const std::vector<Row>& rows() const { return rows_; }

private:
    std::vector<Row> rows_, fit_rows_;
};

// The compiled-in table text (game/src/scene_layouts.txt).
const char* builtin_table();
// One line describing a key, as the table writes it ("chapter=1.2 map=7 enter=3 ovl=11,13 script=request/6/11/M01A0103").
std::string describe(const Key& k);

}  // namespace eos::scene
