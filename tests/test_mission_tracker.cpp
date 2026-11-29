// The mission tracker's lines (game/src/mission_tracker.cpp): story goal, jobs of this dungeon with their floor, done jobs,
// jobs elsewhere counted; floor labels for dungeons that go up.
#include <cstdio>
#include <string>

#include "mission_tracker.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); failures++; }
}
}  // namespace

int main() {
    using namespace eos::mission_tracker;
    Names n;
    n.monster = [](int id) { return id == 1 ? std::string("Bulbasaur") : id == 428 ? std::string("Piplup") : std::string(); };
    n.item = [](int id) { return id == 70 ? std::string("Oran Berry") : std::string(); };
    n.dungeon = [](int id) { return id == 3 ? std::string("Drenched Bluff") : std::string("Elsewhere"); };

    Dungeon story{3, 1, 6, false, 0, 0, true};
    View v = build(story, {}, n);
    check(v.title == "Drenched Bluff", "title");
    check(v.floor == "B1F", "story visit: no last floor, even when beaten before");
    check(v.lines.size() == 1 && v.lines[0].goal == "Story: reach the end" && v.lines[0].where.empty(), "story goal without its floor");

    Dungeon first{3, 2, 6, false, 1, 0, false};
    check(build(first, {}, n).floor == "B2F", "not beaten yet: no last floor");

    Dungeon normal{3, 3, 6, false, 1, 0, true};
    check(build(normal, {}, n).floor == "B3F of B6F", "beaten before: floor of floors");
    const std::vector<Mission> jobs = {
        {5, 0, 0, 3, 5, 1, 0, 0},     // rescue Bulbasaur on B5F
        {5, 7, 0, 3, 3, 428, 0, 70},  // deliver an Oran Berry to Piplup here
        {6, 10, 0, 3, 2, 0, 1028, 0}, // done; 1028 = the female form of 428
        {5, 6, 0, 9, 4, 0, 0, 70},    // elsewhere
        {4, 6, 0, 3, 4, 0, 0, 70},    // suspended: not shown
    };
    v = build(normal, jobs, n);
    check(v.lines.size() == 4, "three jobs here + one elsewhere line");
    if (v.lines.size() == 4) {
        check(v.lines[0].goal == "Rescue Bulbasaur" && v.lines[0].where == "B5F - 2 floors ahead", "rescue job");
        check(v.lines[1].goal == "Deliver Oran Berry to Piplup" && v.lines[1].state == Line::State::Here, "deliver job here");
        check(v.lines[2].goal == "Arrest Piplup" && v.lines[2].state == Line::State::Done && v.lines[2].where == "B2F - done", "done job, female form name");
        check(v.lines[3].goal == "1 job in other dungeons" && v.lines[3].state == Line::State::Info, "elsewhere count");
    }
    v = build(normal, {}, n);
    check(v.lines.size() == 1 && v.lines[0].state == Line::State::Info, "no jobs here");

    Dungeon up{3, 2, 10, true, 1, 0, true};
    check(build(up, {{5, 0, 0, 3, 1, 1, 0, 0}}, n).lines[0].where == "1F - passed", "dungeon going up, passed floor");

    const auto f = parse_fake("0,3,5,1;7,3,3,428,0,70,6");
    check(f.size() == 2 && f[0].type == 0 && f[0].floor == 5 && f[0].status == 5 && f[1].item == 70 && f[1].status == 6, "parse_fake");

    if (failures == 0) std::printf("mission_tracker: ok\n");
    return failures == 0 ? 0 : 1;
}
