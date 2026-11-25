// Story jump table: the points of the main story the game can be sent to for testing (F1 > Debug > Story, --story-point).
// Rows come from the game's own scene dispatcher (EVENT_DIVIDE: SCENARIO_MAIN = chapter.step picks the routine; a set
// SCENARIO_MAIN_BIT_FLAG[3] = "back from a dungeon", DUNGEON_ENTER then picks), see tools/eos_story_points.py.
// Pure logic (no emulator access): ctest story_jump.
#pragma once
#include <string>
#include <vector>

namespace eos::story {

struct Point {
    bool back_from_dungeon = false;  // false: start of the chapter step; true: return from `dungeon` (-1 = default branch)
    int chapter = 0, step = 0, dungeon = -1;
    std::string routine;  // the game's routine that EVENT_DIVIDE then plays (information only)
};

class Table {
public:
    // Lines "start CHAPTER STEP - ROUTINE" / "return CHAPTER - DUNGEON ROUTINE"; '#' comments. Bad lines go to errors.
    void parse(const std::string& text, std::vector<std::string>* errors = nullptr);
    const std::vector<Point>& points() const { return points_; }
    // Spec forms: "8" and "8.2" (chapter [.step], start), "r9" / "r9:11" (return from a dungeon, default / dungeon 11),
    // or the exact label(). Returns nullptr when nothing matches (a chapter with no row of that step falls back to its
    // step-0 start row, then to the first row of the chapter).
    const Point* find(const std::string& spec) const;
    static std::string label(const Point&);  // "Chapter 9 start (EVENT_M08_01_02)", "Chapter 9 back from dungeon 11 (...)"
    static std::string spec(const Point&);   // "9", "9.2", "r9", "r9:11": find() resolves it to the same row

private:
    std::vector<Point> points_;
};

}  // namespace eos::story
