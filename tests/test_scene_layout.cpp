// The scene layout table (game/src/scene_layout.cpp): row parsing, bad lines reported and skipped, first match wins,
// and the built-in table parses without errors.
#include <cstdio>
#include <string>
#include <vector>

#include "scene_layout.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}
}  // namespace

int main() {
    using namespace eos::scene;
    Table t;
    std::vector<std::string> errors;
    const bool ok = t.parse(
        "# comment\n"
        "\n"
        "chapter=2.1 map=328 show=top   # beach\n"
        "chapter=2 show=bottom other=hide\n"
        "map=7 show=sideways\n"            // bad value
        "show=top\n"                       // no match field
        "ovl=13 show=auto\n"
        "map=x show=top\n",                // bad number
        &errors);
    check(!ok, "bad lines make parse() false");
    check(errors.size() == 3, "three bad lines reported");
    check(t.size() == 3, "three good rows kept");
    check(t.rows()[0].note == "beach" && t.rows()[0].line == 3, "note and line");
    Key k;
    k.chapter = 2; k.step = 1; k.map = 328;
    const Row* r = t.find(k);
    check(r && r->show == Show::Top && r->other == Other::Overlay, "first match wins, overlay is the default");
    k.map = 11;
    r = t.find(k);
    check(r && r->show == Show::Bottom && r->other == Other::Hide, "chapter without step matches any step");
    k.chapter = 1; k.overlays = uint64_t(1) << 13;
    r = t.find(k);
    check(r && r->show == Show::Auto, "ovl matches a loaded overlay");
    k.overlays = 0;
    check(t.find(k) == nullptr, "no row: automatic");
    check(describe(k).find("chapter=1.1 map=11") == 0, "describe");
    Table st;
    check(st.parse("script=M01A0103 show=top\nscript=request/3/211 show=bottom\n"), "script rows");
    Key s1; s1.script = "request/6/11/M01A0103";
    check(st.find(s1) && st.find(s1)->show == Show::Top, "script matches the last part");
    s1.script = "request/6/11/XM01A0103";
    check(!st.find(s1), "script matches whole parts only");
    s1.script = "request/3/211";
    check(st.find(s1) && st.find(s1)->show == Show::Bottom, "script matches the whole request");
    Table wt;
    check(wt.parse("script=request/3/* show=bottom\n"), "wildcard row");
    s1.script = "request/3/203";
    check(wt.find(s1) != nullptr, "trailing * matches a prefix");
    s1.script = "request/31/203";
    check(wt.find(s1) == nullptr, "prefix includes the slash");

    Table builtin;
    errors.clear();
    check(builtin.parse(builtin_table(), &errors) && errors.empty() && builtin.size() > 0, "built-in table parses");
    for (const auto& e : errors) std::fprintf(stderr, "built-in: %s\n", e.c_str());
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
