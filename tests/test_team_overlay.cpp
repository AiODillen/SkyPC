// The roster row the dungeon team panel reads names from (issue #2: a special episode's team, not the main story's).
#include <cstdio>

#include "team_overlay.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

int main() {
    const uint32_t table = 0x02300000, first = table + eos::kRosterOffset, row = 4 * eos::kRosterStride;
    CHECK(eos::active_roster_row(table, first) == first);                // the main team
    CHECK(eos::active_roster_row(table, first + row) == first + row);    // the special episode team
    CHECK(eos::active_roster_row(table, first + 2 * row) == first + 2 * row);  // the rescue team
    CHECK(eos::active_roster_row(table, 0) == first);                    // not set: the main team
    CHECK(eos::active_roster_row(table, first + 3 * row) == first);      // past the three rows
    CHECK(eos::active_roster_row(table, first + eos::kRosterStride) == first);  // inside a row: not trusted
    CHECK(eos::active_roster_row(table, first - row) == first);          // before the table
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
