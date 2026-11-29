// Story jump table: the points of the main story the game can be sent to for testing (F1 > Debug > Story, --story-point).
// Rows come from the game's own scene dispatcher (EVENT_DIVIDE: SCENARIO_MAIN = chapter.step picks the routine; a set
// SCENARIO_MAIN_BIT_FLAG[3] = "back from a dungeon", DUNGEON_ENTER then picks), see tools/eos_story_points.py.
// Pure logic (no emulator access): ctest story_jump.
#pragma once
#include <string>
#include <vector>

namespace eos::story {

enum class Kind { Start, Back, Routine, Scene };

struct Point {
    Kind kind = Kind::Start;  // Start: chapter.step through EVENT_DIVIDE; Back: return from `dungeon` (-1 = default branch);
                              // Routine: the game's routine `routine` requested directly; Scene: one scene script `routine` of
                              // level `level` played by itself
    int chapter = 0, step = 0, dungeon = -1;
    std::string level;
    std::string routine;  // the routine EVENT_DIVIDE then plays (Start/Back, information) or that is requested (Routine)
};

class Table {
public:
    // Lines "start CHAPTER STEP - ROUTINE" / "return CHAPTER - DUNGEON ROUTINE" / "routine CHAPTER - - NAME"; '#' comments. Bad lines go to errors.
    void parse(const std::string& text, std::vector<std::string>* errors = nullptr);
    const std::vector<Point>& points() const { return points_; }
    // Spec forms: "8" and "8.2" (chapter [.step], start), "r9" / "r9:11" (return from a dungeon, default / dungeon 11),
    // "x:EVENT_M10_03" (a routine), or the exact label(). Returns nullptr when nothing matches (a chapter with no row of that step falls back to its
    // step-0 start row, then to the first row of the chapter).
    const Point* find(const std::string& spec) const;
    static std::string label(const Point&);  // "Start (EVENT_M08_01_02)", "Back from dungeon 11 (...)", "EVENT_M08_03"
    static std::string chapter_label(int chapter);  // "Chapter 10  [story 11]" (the game's own chapter number), "Special episodes", ...
    static std::string spec(const Point&);   // "9", "9.2", "r9", "r9:11", "x:EVENT_M08_03", "s:V05P01A/M05A0102": find() resolves it to the same row
    std::vector<int> chapters() const;       // the chapters that have rows, ascending
    std::vector<const Point*> of_chapter(int chapter) const;  // its rows, in table order

private:
    std::vector<Point> points_;
};

}  // namespace eos::story
