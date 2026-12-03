// The file beside the save that keeps an invasion across a quicksave (game/src/invasion_store.cpp).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "invasion_store.hpp"

using namespace invasion;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), failures++;
}
RunState run(int n) {
    RunState s;
    s.dungeon = 3, s.floor_key = 0x0302, s.token = std::string(32, 'a'), s.name = "Spike", s.reward = 73;
    s.up = {{1033, 20}, {1034, 0}, {uint32_t(2000 + n), 1399}};
    return s;
}
std::string hash(int n) { return std::string(14, '0') + (n < 10 ? "0" : "") + std::to_string(n); }
}  // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "skypc_test_invasion_store";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto file = dir / "game.sav.invasion";
    {   // a missing file
        Store s;
        check(s.load(file) && !s.find(hash(1)), "no file: empty");
    }
    {   // round trip, an empty state, a team name with every byte a name may hold
        Store s;
        RunState a = run(1);
        a.name = "Pok\xe9 s";
        s.commit(hash(1), a);
        s.commit(hash(2), RunState{});
        RunState spent = run(3);
        spent.up.clear(), spent.name.clear();
        s.commit(hash(3), spent);
        check(s.write(file), "written");
        Store back;
        check(back.load(file), "read");
        check(back.find(hash(1)) == a, "the run comes back");
        check(back.find(hash(2)) == RunState{}, "and the empty one");
        check(back.find(hash(3)) == spent, "and a run whose invaders are all gone");
        check(!back.find(hash(9)), "another save has none");
    }
    {   // the last 16 saves; a save written again is newest
        Store s;
        for (int i = 0; i < 20; ++i) s.commit(hash(i), run(i));
        s.commit(hash(4), run(40));
        s.commit(hash(20), run(20));
        check(!s.find(hash(3)) && !s.find(hash(5)), "the oldest are gone");
        check(s.find(hash(4)) == run(40), "the rewritten one stayed, with its new state");
        check(s.find(hash(6)) == run(6) && s.find(hash(20)) == run(20), "the newest 16");
    }
    {   // damaged: kept as .bad, a new one started
        for (const char* text : {"rubbish\n", "skypc-invasion 1\nS 00 3\nend\n", "skypc-invasion 1\n",
                                 "skypc-invasion 1\nS 0000000000000001 3 770 - - 0 1:2,x\nend\n",
                                 "skypc-invasion 1\nS 0000000000000001 3 770 - - 0 1\nend\n",
                                 "skypc-invasion 1\nS 0000000000000001 3 770 - - 0 1:1400\nend\n",
                                 "skypc-invasion 1\nS 0000000000000001 3 770 - - 1400 -\nend\n",
                                 "skypc-invasion 1\nS 0000000000000001 999 770 - - 0 -\nend\n"}) {
            std::ofstream(file) << text;
            Store s;
            check(!s.load(file), "damaged: refused");
            check(!s.find(hash(1)) && !std::filesystem::exists(file) && std::filesystem::exists(dir / "game.sav.invasion.bad"),
                  "damaged: set aside");
            std::filesystem::remove(dir / "game.sav.invasion.bad");
        }
    }
    std::filesystem::remove_all(dir);
    if (failures) return 1;
    std::puts("invasion_store: ok");
    return 0;
}
