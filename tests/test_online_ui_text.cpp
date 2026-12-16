// The Online window's plain text (game/src/ui/online_text.cpp): untrusted text (tags, friend names, server messages) is
// cleaned before it is shown, the preset tables cover everything the server can send (read from server-rs/), and the build
// id has the shape the server's compatibility gate reads.
#include "report.hpp"
#include "ui/online_text.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* what, int line) {
    if (!ok) std::fprintf(stderr, "FAIL line %d: %s\n", line, what), ++failures;
}
#define CHECK(x) check((x), #x, __LINE__)

std::string slurp(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

// The quoted strings of `pub const NAME: ... = &[ ... ];` or `[...]; ` in a Rust file.
std::vector<std::string> rust_strings(const std::string& src, const std::string& name) {
    std::vector<std::string> out;
    const std::size_t at = src.find("pub const " + name + ":");
    if (at == std::string::npos) return out;
    const std::size_t open = src.find('=', at), end = src.find("];", open);
    for (std::size_t i = open; i < end;) {
        const std::size_t q = src.find('"', i);
        if (q == std::string::npos || q > end) break;
        const std::size_t e = src.find('"', q + 1);
        out.push_back(src.substr(q + 1, e - q - 1));
        i = e + 1;
    }
    return out;
}
// The `(code, "name")` pairs of the server's REASONS table.
std::vector<std::pair<int, std::string>> rust_reasons(const std::string& src) {
    std::vector<std::pair<int, std::string>> out;
    const std::size_t at = src.find("pub const REASONS:");
    if (at == std::string::npos) return out;
    const std::size_t open = src.find('=', at), end = src.find("];", open);
    for (std::size_t i = src.find('(', open); i != std::string::npos && i < end; i = src.find('(', i + 1)) {
        const std::size_t q = src.find('"', i), e = src.find('"', q + 1);
        out.emplace_back(std::atoi(src.c_str() + i + 1), src.substr(q + 1, e - q - 1));
    }
    return out;
}
}  // namespace

// What another player's program sends must not become markup in a toast (RML when it starts with '<').
void test_toast_text() {
    using netui::toast_text;
    CHECK(toast_text("<img src=x/>") == " <img src=x/>");
    CHECK(toast_text("  \n<p onclick=\"x\">") == " <p onclick=\"x\">");  // (cleaning strips the blanks in front)
    CHECK(toast_text("\xe2\x80\x8b<b>") == " <b>");                    // ... and invisible characters
    CHECK(toast_text("the host ended the session") == "the host ended the session");
    CHECK(toast_text("").empty());
    CHECK(toast_text(std::string(300, 'a')).size() < 260);
}

// A report's settings.ini names no server of the player's.
static void test_report_settings() {
    const std::string kept = report::settings_for_report(
        "video.filter = 1\nnet.enabled = 1\nnet.server = https://play.example.org\nnet.relay = play.example.org:47201\n"
        "net.audience = secret.example\n  net.server = x\nonline.server = https://old.example.org\ngame.coop = 0");
    CHECK(kept == "video.filter = 1\ngame.coop = 0\n");
    CHECK(report::settings_for_report("").empty());
}

int main() {
    test_toast_text();
    test_report_settings();
    using netui::clean_text;
    // control, format and bidi characters are removed
    CHECK(clean_text("Riolu#1234") == "Riolu#1234");
    CHECK(clean_text("Pok\xc3\xa9mon") == "Pok\xc3\xa9mon");
    CHECK(clean_text("a\x01\x07\x7f" "b") == "ab");
    CHECK(clean_text("a\xc2\x85\xc2\x9f" "b") == "ab");                                   // C1
    CHECK(clean_text("ev\xe2\x80\xae" "il\xe2\x80\xac") == "evil");                       // RLO, PDF
    CHECK(clean_text("z\xe2\x80\x8b\xe2\x80\x8d\xe2\x80\x8f" "ero") == "zero");           // zero width, RLM
    CHECK(clean_text("\xe2\x81\xa6" "iso\xe2\x81\xa9\xef\xbb\xbf\xc2\xad\xd8\x9c") == "iso");  // isolates, BOM, soft hyphen, ALM
    CHECK(clean_text("t\xf3\xa0\x81\x81g") == "tg");                                      // tag characters U+E0041
    CHECK(clean_text("one\r\ntwo\tthree\xe2\x80\xa8" "four") == "one two three four");    // line breaks become one space
    CHECK(clean_text("  padded  ") == "padded");
    // broken UTF-8 is replaced, never passed through
    CHECK(clean_text("a\xff" "b") == "a\xef\xbf\xbd" "b");
    CHECK(clean_text("a\xc0\xaf") == "a\xef\xbf\xbd\xef\xbf\xbd");                        // overlong
    CHECK(clean_text("\xed\xa0\x80") == "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd");          // surrogate
    CHECK(clean_text("\xe2\x80") == "\xef\xbf\xbd\xef\xbf\xbd");                          // cut off
    // limits
    CHECK(clean_text("abcdefgh", 4) == "abc\xe2\x80\xa6");
    CHECK(clean_text("abcd", 4) == "abcd");
    CHECK(clean_text("\xe2\x80\xae", 8).empty());
    // markup, where text goes into RML
    CHECK(netui::escape_rml("<img src=\"x\">&amp;") == "&lt;img src=&quot;x&quot;&gt;&amp;amp;");
    CHECK(netui::escape_rml("<b\xe2\x80\xae>") == "&lt;b&gt;");

    // what a player may type as a tag
    CHECK(netui::valid_tag_input("Riolu#1234"));
    CHECK(netui::valid_tag_input("A b#0001"));
    CHECK(!netui::valid_tag_input("Riolu"));
    CHECK(!netui::valid_tag_input("#1234"));
    CHECK(!netui::valid_tag_input("Riolu#12"));
    CHECK(!netui::valid_tag_input("Riolu#12a4"));
    CHECK(!netui::valid_tag_input("Ri#olu#1234"));

    // every id the server's tables have, the client has (same order, same English)
    const std::string finder = slurp(SERVER_SRC "/finder.rs"), moderation = slurp(SERVER_SRC "/moderation.rs");
    const auto presets = rust_strings(finder, "PRESETS"), tags = rust_strings(finder, "TAGS");
    CHECK(presets.size() >= 10 && tags.size() >= 10);
    CHECK(presets.size() <= netui::kPresets.size());
    CHECK(tags.size() <= netui::kTags.size());
    for (std::size_t i = 0; i < presets.size() && i < netui::kPresets.size(); i++) CHECK(presets[i] == netui::kPresets[i]);
    for (std::size_t i = 0; i < tags.size() && i < netui::kTags.size(); i++) CHECK(tags[i] == netui::kTags[i]);
    const auto reasons = rust_reasons(moderation);
    CHECK(reasons.size() == netui::kReasons.size());
    for (std::size_t i = 0; i < reasons.size() && i < netui::kReasons.size(); i++) {
        CHECK(netui::kReasons[i].code == reasons[i].first);
        std::string name(netui::kReasons[i].label);  // "Inappropriate name" is the server's inappropriate_name
        for (char& c : name) c = c == ' ' ? '_' : char(std::tolower(static_cast<unsigned char>(c)));
        CHECK(name == reasons[i].second);
    }
    CHECK(netui::preset_title(0) == netui::kPresets[0]);
    CHECK(netui::preset_title(200) == "Unknown title (#200)");
    CHECK(netui::preset_title(-1) == "Unknown title (#-1)");
    CHECK(netui::tag_name(1) == netui::kTags[1]);
    CHECK(netui::tag_name(99) == "Tag #99");

    // the build id: "<number>" or "<number>-<hex>" (server finder.rs), from the program's version
    CHECK(netui::build_id_of("0.6.9-3-alpha", "") == "60903");
    CHECK(netui::build_id_of("0.6.9-alpha", "") == "60900");
    CHECK(netui::build_id_of("1.2.3-alpha", "v1.2.3-alpha-12-g1a2b3c4-dirty") == "1020300-1a2b3c4");
    CHECK(netui::build_id_of("0.7.0-alpha", "1a2b3c4") == "70000-1a2b3c4");
    CHECK(netui::build_id_of("0.7.0-alpha", "v0.7.0") == "70000");
    CHECK(netui::build_id_of("junk", "") == "0");

    if (failures) return std::fprintf(stderr, "%d failures\n", failures), 1;
    std::puts("online_ui_text: ok");
    return 0;
}
