#include <cstdio>
#include <string>
#include <vector>

#include "bounty_director.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), ++failures;
}
std::string line(char c) { return std::string(32, c) + " 73 1/41/25.30.150.40.41.42.43.500.000000000000000000.0..53-0-0-0"; }
const auto kAny = [](const std::string&) { return true; };
const auto kNone = [](const std::string&) { return false; };
// calls with nothing allowed, to let a pause after a team pass
void wait(bounty::Director& d) {
    for (int i = 0; i < bounty::Director::kPause; ++i) d.next(false, kNone);
}
}  // namespace

int main() {
    {   // nothing_outside_town
        bounty::Director d;
        d.offer({line('a')});
        check(!d.next(false, kAny) && d.ready().size() == 1, "not outside town");
    }
    {   // nothing_without_eligible_job
        bounty::Director d;
        d.offer({line('a')});
        check(!d.next(true, kNone) && d.ready().size() == 1, "no job, no team");
    }
    {   // one_at_a_time
        bounty::Director d;
        d.offer({line('a'), line('b')});
        const auto got = d.next(true, kAny);
        check(got && *got == line('a') && d.ready() == std::vector<std::string>{line('b')}, "the first, and it is gone");
        check(!d.next(true, kAny), "not again before the game has taken it");
        wait(d);
        check(d.next(true, kAny) == line('b'), "a refused team is followed by the next");
    }
    {   // takes_the_first_team_that_fits
        bounty::Director d;
        const std::string one = std::string(32, 'a') + " 73 one", three = std::string(32, 'b') + " 73 three";
        d.offer({one, three});
        std::vector<std::string> asked;
        check(!d.next(true, kNone) && d.ready().size() == 2, "none fits: both stay");
        const auto got = d.next(true, [&](const std::string& team) {
            asked.push_back(team);
            return team == "three";
        });
        check(got == three && d.ready() == std::vector<std::string>{one}, "the second, and the first stays");
        check(asked == std::vector<std::string>{"one", "three"}, "asked with the team field");
    }
    {   // keeps_at_most_three
        bounty::Director d;
        d.offer({line('a'), line('b'), line('c'), line('d')});
        check(d.ready().size() == 3 && d.ready().back() == line('c'), "three");
    }
    {   // each_team_once
        bounty::Director d;
        d.offer({line('a'), line('a')});
        check(d.ready().size() == 1, "no repeats");
        check(d.next(true, kAny).has_value(), "taken");
        d.offer({line('a')});
        check(d.ready().empty(), "a team used is not taken back");
    }
    {   // asks_only_for_what_is_missing
        bounty::Director d;
        check(d.wanted() == 3, "three when empty");
        d.offer({line('a'), line('b')});
        check(d.wanted() == 1, "one");
        d.offer({line('c')});
        check(d.wanted() == 0, "none when full");
    }
    if (failures) return 1;
    std::puts("ok");
}
