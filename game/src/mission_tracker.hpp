// The dungeon menu's mission tracker (user, 2026-11-29): what the team is in this dungeon for. The story goal (a story visit: reach
// the end), another team's rescue, and every job of the Job List that takes place in this dungeon, with its goal, its floor and
// where that floor is from here; jobs in other dungeons are counted. Read from the game's memory (EU addresses in the .cpp); the
// lines are built by a pure function (ctest mission_tracker) and drawn by the overlay (ui::TeamPanelView::tracker).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ntr { class Runtime; }

namespace eos::mission_tracker {

// One job of the Job List (struct mission, 32 bytes).
struct Mission {
    int status = 0;   // enum mission_status: 0 empty, 4 suspended, 5/7/8 accepted, 6 done
    int type = 0;     // enum mission_type
    int subtype = 0;
    int dungeon = 0, floor = 0;
    int client = 0, target = 0, item = 0;  // monster ids (600+ = female form), item id
};
// The running dungeon.
struct Dungeon {
    int id = -1;           // -1: not in a dungeon
    int floor = 0, floors = 0;
    bool up = false;       // floors are 1F, 2F, ... (else B1F, B2F, ...)
    int objective = 1;     // enum dungeon_objective: 0 story, 1 normal, 2 rescuing another team
    int rescue_floor = 0;  // objective 2: the floor of the team to rescue
    bool cleared = false;  // beaten before (DUNGEON_CONQUEST_LIST): only then is the number of floors shown, and never on a story
                           // visit (user, 2026-11-29: new players keep the thrill of finding the end)
};

// One line of the tracker: a goal and where it is.
struct Line {
    enum class State { Info, Goal, Here, Done };
    std::string goal, where;
    State state = State::Goal;
};
struct View {
    std::string title;  // the dungeon's name
    std::string floor;  // "B1F / B6F"
    std::vector<Line> lines;
};

// Names: monster(id) / item(id) / dungeon(id) as plain text.
struct Names {
    std::function<std::string(int)> monster, item, dungeon;
};

std::string floor_label(int floor, bool up);
View build(const Dungeon& d, const std::vector<Mission>& jobs, const Names& names);

// From the game's memory (EU): the running dungeon (id -1 outside one) and the Job List's eight slots (empty ones left out).
Dungeon read_dungeon(ntr::Runtime& rt);
std::vector<Mission> read_jobs(ntr::Runtime& rt);
// Testing (EOS_FAKE_JOBS): "type,dungeon,floor,client,target,item[,status];..." added to the jobs read.
std::vector<Mission> parse_fake(const char* text);

}  // namespace eos::mission_tracker
