// The story jump table (game/src/story_jump.cpp): parsing, spec resolution, labels, and the built-in table.
#include <cstdio>
#include <string>
#include <vector>

#include "story_jump.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}
const char* kBuiltin =
#include "story_points.inc"
    ;
}  // namespace

int main() {
    using namespace eos::story;
    Table t;
    std::vector<std::string> errors;
    t.parse("# c\nstart 3 0 - EVENT_A\nstart 3 5 - EVENT_B\nreturn 4 - -1 EVENT_C\nreturn 4 - 9 EVENT_D\nroutine 3 - - EVENT_M02_01\nscene 3 - V05P01A M02A0101\nbogus line\n", &errors);
    check(t.points().size() == 6 && errors.size() == 1, "six rows, one error");
    check(t.find("3") && t.find("3")->routine == "EVENT_A", "chapter alone = step 0");
    check(t.find("3.5") && t.find("3.5")->routine == "EVENT_B", "chapter.step");
    check(t.find("3.2") && t.find("3.2")->routine == "EVENT_A", "unknown step falls back to the start row");
    check(t.find("r4") && t.find("r4")->routine == "EVENT_C", "return default");
    check(t.find("r4:9") && t.find("r4:9")->routine == "EVENT_D", "return from a dungeon");
    check(t.find("r4:7") && t.find("r4:7")->routine == "EVENT_C", "unknown dungeon falls back to the default");
    check(t.find("x:EVENT_M02_01") && t.find("x:EVENT_M02_01")->kind == Kind::Routine, "routine by spec");
    check(t.find("s:V05P01A/M02A0101") && t.find("s:V05P01A/M02A0101")->level == "V05P01A", "scene by spec");
    check(!t.find("x:EVENT_NOPE"), "unknown routine");
    check(t.chapters() == std::vector<int>({3, 4}) && t.of_chapter(3).size() == 4 && t.of_chapter(4).size() == 2, "chapters");
    check(!t.find("9") && !t.find("x") && !t.find(""), "no match");
    for (const Point& p : t.points()) check(t.find(Table::spec(p)) == &p && t.find(Table::label(p)) == &p, "spec and label round-trip");
    Table b;
    errors.clear();
    b.parse(kBuiltin, &errors);
    check(errors.empty() && b.points().size() > 40, "built-in table parses");
    for (const Point& p : b.points()) check(b.find(Table::spec(p)) == &p, "built-in specs resolve to their row");
    return failures ? 1 : 0;
}
