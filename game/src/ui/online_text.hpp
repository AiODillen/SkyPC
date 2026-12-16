// The plain text of the Online window (online_window.cpp): cleaning what other people and the server wrote before it is
// shown, the preset phrase tables, the report reasons and the build id. No UI code here, so tests can link it alone.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace netui {

// `untrusted` (a tag, a friend's name, a server message) made safe to show: control, format, bidi, zero-width and other
// invisible characters are removed, line breaks and tabs become one space, broken UTF-8 becomes U+FFFD, outer blanks
// go, and more than `max_chars` characters end in an ellipsis. The result is for a text node (never for RML).
std::string clean_text(std::string_view untrusted, std::size_t max_chars = 64);
// Untrusted text as a toast's content or title: a toast takes text that starts with '<' as RML (overlay.cpp), so the
// cleaned text never does.
std::string toast_text(std::string_view untrusted, std::size_t max_chars = 240);
// clean_text with the markup characters escaped: for the rare place that builds RML.
std::string escape_rml(std::string_view untrusted, std::size_t max_chars = 64);

// What the player may type to name someone: "Name#1234" (the server decides who that is).
bool valid_tag_input(std::string_view tag);

// Listing titles and tags, indexed by the server's preset ids (server-rs/src/finder.rs PRESETS and TAGS; the test
// online_ui_text reads that file and fails when the server has an id that is missing here).
inline constexpr std::array<std::string_view, 10> kPresets = {
    "Let's explore together!", "Help me with a rescue!", "Looking for a team", "Taking it easy", "Going deep",
    "Training run", "Treasure hunting", "Story run", "Post-game challenge", "First time here!",
};
inline constexpr std::array<std::string_view, 10> kTags = {
    "Beginners welcome", "Experienced", "Relaxed", "Fast", "Rescue", "Exploring", "Training", "Treasure", "Story",
    "Post-game",
};
// A newer server may send ids this build does not know.
std::string preset_title(int id);
std::string tag_name(int id);

// The reasons of a report (server-rs/src/moderation.rs REASONS).
struct ReportReason {
    int code;
    std::string_view label;
};
inline constexpr std::array<ReportReason, 5> kReasons = {{
    {1, "Harassment"}, {2, "Cheating"}, {3, "Inappropriate name"}, {4, "Spam"}, {5, "Other"},
}};

// The build the party finder compares ("<number>" or "<number>-<hex>"): the version "a.b.c[-r]-alpha" as
// a*1000000 + b*10000 + c*100 + r, plus the git commit of a build that is not exactly a release.
std::string build_id_of(std::string_view version, std::string_view git_rev);

}  // namespace netui
