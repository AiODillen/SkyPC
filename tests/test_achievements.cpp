// Achievements (game/src/achievements.cpp): the table, the rules, the tracker's unlocks and file, RecompLauncher's events
// list (tools/recomp-achievements.json must match the table), and the launcher channel (game/src/rl_channel.cpp) against a
// fake launcher on a local socket (not on Windows).
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "achievements.hpp"
#include "rl_channel.hpp"

#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

eos::ach::State game() {
    eos::ach::State s;
    s.valid = true;
    s.guildmaster_open = true;
    const uint32_t thresholds[13] = {100, 300, 1600, 3200, 5000, 7500, 10500, 13500, 17000, 21000, 25000, 100000, 100000000};  // (EU ROM)
    for (int i = 0; i < 13; ++i) s.rank_thresholds[size_t(i)] = thresholds[i];
    return s;
}
void clear(eos::ach::State& s, int id) { s.conquest[size_t(id) / 8] |= uint8_t(1 << (id % 8)); }

#ifndef _WIN32
// Lines the fake launcher got, after it sent "quiet" on connect.
struct FakeLauncher {
    int listener = -1;
    std::string path, got;
    std::thread thread;
    explicit FakeLauncher(const std::string& p) : path(p) {
        ::unlink(p.c_str());
        listener = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un sa{};
        sa.sun_family = AF_UNIX;
        std::snprintf(sa.sun_path, sizeof sa.sun_path, "%s", p.c_str());
        bind(listener, reinterpret_cast<sockaddr*>(&sa), sizeof sa);
        listen(listener, 1);
        thread = std::thread([this] {
            const int fd = accept(listener, nullptr, nullptr);
            if (fd < 0) return;
            const char quiet[] = "{\"t\":\"quiet\"}\n";
            (void)!write(fd, quiet, sizeof quiet - 1);
            char buf[4096];
            for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) got.append(buf, size_t(n));
            ::close(fd);
        });
    }
    ~FakeLauncher() {
        if (thread.joinable()) thread.join();
        ::close(listener);
        ::unlink(path.c_str());
    }
};
#endif
}  // namespace

int main(int argc, char** argv) {
    using namespace eos::ach;
    std::vector<std::string> errors;
    const std::vector<Def>& defs = builtin();
    parse(builtin_table(), &errors);
    for (const auto& e : errors) std::fprintf(stderr, "achievements.txt %s\n", e.c_str());
    check(errors.empty() && defs.size() >= 20, "the built-in table parses");

    errors.clear();
    const auto t = parse("1 a 5 progression story cleared 1,3 | A | a\n2 b 7 - story rank 1 | B | b\n3 a 5 - story rank 1 | C | c\n"
                         "4 d 5 - team log nothing 1 | D | d\n5 e 5 - team log eggs 2 | E | e\n6 f 5 - team rank 2\n", &errors);
    check(t.size() == 2 && errors.size() == 4, "two good rows; bad points, a key twice, unknown log field, no title");
    check(t.size() == 2 && t[0].goal == 2 && t[0].counter() && t[1].field == LogField::Eggs && t[1].goal == 2, "parsed rules");

    // Rules.
    State s = game();
    check(progress(t[0], s) == 0, "nothing cleared");
    clear(s, 1);
    check(progress(t[0], s) == 1, "one of two cleared");
    clear(s, 3);
    check(progress(t[0], s) == 2, "both cleared");
    s.log[size_t(LogField::Eggs)] = 5;
    check(progress(t[1], s) == 2, "log counts are capped at the goal");
    s.rank_points = 3200;
    check(rank_of(s) == 4, "3200 points = Diamond");
    s.rank_points = 3199;
    check(rank_of(s) == 3, "3199 points = Gold");
    s.rank_points = 99;
    check(rank_of(s) == 0, "99 points = Normal");
    s.rank_points = 100000;
    check(rank_of(s) == 12, "100000 points = Guildmaster");
    State invalid = s;
    invalid.valid = false;
    check(progress(t[0], invalid) == 0, "no game, no progress");

    s.guildmaster_open = false;
    check(rank_of(s) == 8, "without the Guildmaster flag the rank stops at Master (as GetRank)");
    s.guildmaster_open = true;

    // Every built-in achievement: one short of its goal it does not hold, at its goal it does, and no other rule
    // than its own decides it.
    for (const Def& d : defs) {
        State below = game(), at = game();
        switch (d.rule) {
        case Rule::Cleared:
            for (size_t i = 0; i < d.dungeons.size(); ++i) {
                clear(at, d.dungeons[i]);
                if (i + 1 < d.dungeons.size()) clear(below, d.dungeons[i]);
            }
            break;
        case Rule::ClearedCount:
            for (int i = 0; i < d.goal; ++i) {
                clear(at, 255 - i);
                if (i + 1 < d.goal) clear(below, 255 - i);
            }
            break;
        case Rule::Log:
            below.log[size_t(d.field)] = uint32_t(d.goal - 1);
            at.log[size_t(d.field)] = uint32_t(d.goal);
            break;
        case Rule::Rank:
            below.guildmaster_open = at.guildmaster_open = true;
            below.rank_points = below.rank_thresholds[size_t(d.goal) - 1] - 1;
            at.rank_points = at.rank_thresholds[size_t(d.goal) - 1];
            break;
        case Rule::Episodes:
            below.episodes = uint8_t((1u << (d.goal - 1)) - 1);
            at.episodes = uint8_t((1u << d.goal) - 1);
            break;
        case Rule::Feat:
            for (size_t i = 0; i < d.dungeons.size(); ++i) {
                const int f = d.dungeons[i];
                at.feats[size_t(f) / 32] |= 1u << (f % 32);
                if (i + 1 < d.dungeons.size()) below.feats[size_t(f) / 32] |= 1u << (f % 32);
            }
            break;
        case Rule::ItemKinds: below.item_kinds = d.goal - 1, at.item_kinds = d.goal; break;
        case Rule::Money: below.money = uint32_t(d.goal) - 1, at.money = uint32_t(d.goal); break;
        case Rule::Bank: below.bank = uint32_t(d.goal) - 1, at.bank = uint32_t(d.goal); break;
        case Rule::SameNames: at.same_names = true; break;
        case Rule::MovesBehind:
            below.moves_flagged = 5, below.log[size_t(LogField::Moves)] = 5;
            at.moves_flagged = 6, at.log[size_t(LogField::Moves)] = 5;
            break;
        }
        const bool ok = progress(d, below) < d.goal && progress(d, at) == d.goal;
        if (!ok) std::fprintf(stderr, "achievement %s: below %d, at %d, goal %d\n", d.key.c_str(), progress(d, below), progress(d, at), d.goal);
        check(ok, "every built-in achievement unlocks exactly at its goal");
    }

    // Feats: ids and ranges; bit n of word n / 32.
    {
        errors.clear();
        const auto f = parse("1 f 5 - legends feat 26-28,36 | F | f\n2 g 5 - legends feat 30-29 | G | g\n", &errors);
        check(f.size() == 1 && f[0].goal == 4 && f[0].dungeons.back() == 36 && errors.size() == 1, "feat ids, a range, a backwards range");
        State g = game();
        g.feats[0] = 0x1Cu << 24, g.feats[1] = 1u << 4;
        check(f.size() == 1 && progress(f[0], g) == 4, "feat 26-28 in word 0, 36 in word 1");
    }

    // Wonder Mail: a blocked save unlocks nothing and holds nothing; the block is kept in the file.
    {
        const auto wdir = std::filesystem::temp_directory_path() / "skypc_test_achievements_wm";
        std::filesystem::remove_all(wdir);
        Tracker tr(t);
        tr.load(wdir / "achievements.txt");
        State g = game();
        clear(g, 1), clear(g, 3);
        g.save_id = "aaaa";
        tr.block_save("aaaa");
        tr.update(g, 1);
        check(tr.update(g, 2).empty() && tr.holding().empty() && tr.save_blocked("aaaa"), "a blocked save unlocks nothing");
        g.save_id = "bbbb";
        tr.update(g, 3);
        check(tr.update(g, 4).size() == 1, "another save still unlocks");
        tr.save();
        Tracker again(t);
        again.load(wdir / "achievements.txt");
        check(again.save_blocked("aaaa") && !again.save_blocked("bbbb") && again.entries()[0].unlocked, "the block and the unlock were saved");
        again.clear_all();
        check(again.save_blocked("aaaa"), "clearing achievements keeps the Wonder Mail block");
        std::filesystem::remove_all(wdir);
    }

    // Tracker: steady over two updates, saved and loaded, cleared.
    const auto dir = std::filesystem::temp_directory_path() / "skypc_test_achievements";
    std::filesystem::remove_all(dir);
    {
        Tracker tr(t);
        tr.load(dir / "achievements.txt");
        State g = game();
        clear(g, 1), clear(g, 3);
        check(tr.update(g, 100).empty(), "first sight does not unlock");
        check(tr.holding().empty(), "nothing held yet");
        const auto un = tr.update(g, 101);
        check(un.size() == 1 && un[0]->key == "a", "second sight unlocks");
        check(tr.holding().size() == 1 && tr.holding()[0] == "a", "held");
        check(tr.update(g, 102).empty(), "an unlock happens once");
        check(tr.dirty() && tr.save(), "saved");
        State flicker = game();
        flicker.log[size_t(LogField::Eggs)] = 2;
        tr.update(flicker, 103);
        check(tr.update(game(), 104).empty(), "a value seen once (between two others) does not unlock");
    }
    {
        Tracker tr(t);
        tr.load(dir / "achievements.txt");
        const auto e = tr.entries();
        check(e[0].unlocked && e[0].progress == 2 && e[0].unlocked_at == 101 && !e[1].unlocked, "loaded back");
        tr.clear_one("a");
        check(!tr.entries()[0].unlocked, "cleared one");
        Tracker again(t);
        again.load(dir / "achievements.txt");
        check(!again.entries()[0].unlocked, "the clear was saved");
    }
    std::filesystem::remove_all(dir);

    // The events list.
    const std::string list = events_list_json(defs, "skypc", ">=0.6.5");
    check(list.find("\"source\": \"events\"") != std::string::npos && list.find("\"event\": \"temporal_tower\"") != std::string::npos &&
              list.find("\"type\": \"win\"") != std::string::npos,
          "events list");
    if (argc > 1) {  // tools/recomp-achievements.json
        std::ifstream f(argv[1], std::ios::binary);
        std::stringstream text;
        text << f.rdbuf();
        check(text.str() == list, "tools/recomp-achievements.json is the table's list (skypc --achievement-list > tools/recomp-achievements.json)");
    }

    if (argc > 2) {  // tests/scenarios/achievements_all.txt: every achievement is unlocked in the game there
        std::ifstream f(argv[2]);
        std::stringstream text;
        text << f.rdbuf();
        for (const Def& d : defs)
            if (text.str().find("unlocked " + d.key + " ") == std::string::npos) {
                std::fprintf(stderr, "achievements_all.txt does not unlock %s\n", d.key.c_str());
                check(false, "the scenario achievements_all covers every achievement");
            }
    }

    // The channel.
    check(!rl::connected(), "not connected without RL_SESSION");
    rl::event("x", 1);  // (harmless)
#ifndef _WIN32
    {
        const std::string path = (std::filesystem::temp_directory_path() / "skypc_test_rl.sock").string();
        FakeLauncher launcher(path);
        check(rl::connect_to(path, "skypc", "0.7.0"), "connects");
        for (int i = 0; i < 200 && !rl::quiet(); ++i) {
            rl::poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(rl::quiet(), "quiet from the launcher");
        rl::save_loaded(7);
        rl::event("beach_cave", 9);
        rl::casual("cheats");
        rl::presence("Chapter \"2\"");
        rl::presence("Chapter 3");  // (within 5 seconds: not sent)
        rl::close();
        launcher.thread.join();
        const std::string want =
            "{\"t\":\"hello\",\"sdk\":1,\"console\":\"nds\",\"memory\":false,\"game\":\"skypc\",\"version\":\"0.7.0\"}\n"
            "{\"t\":\"save_loaded\",\"frame\":7}\n{\"t\":\"event\",\"name\":\"beach_cave\",\"frame\":9}\n"
            "{\"t\":\"casual\",\"reason\":\"cheats\"}\n{\"t\":\"presence\",\"text\":\"Chapter \\\"2\\\"\"}\n";
        if (launcher.got != want) std::fprintf(stderr, "got:\n%s", launcher.got.c_str());
        check(launcher.got == want, "the launcher got the messages");
        check(!rl::connected() && !rl::quiet(), "closed");
    }
#endif

    if (failures) return 1;
    std::printf("achievements: ok\n");
    return 0;
}
