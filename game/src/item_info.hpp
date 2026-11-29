// Item details beside the bag list (Settings > Interface > Item details). The game reads the highlighted item's short description
// (text_e.str string 12107 + item id) through GetStringFromFile whenever the bag/shop cursor moves; speed_hooks.cpp records that item
// and its numbers (category, prices, a TM's move) here. main.cpp shows the panel while the list's selected row is that item, with the
// name and long description (string 6776 + id / 10707 + id) read from the ROM's text file for the game's language.
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace eos::item_info {
constexpr uint32_t kNameBase = 6776, kLongBase = 10707, kShortBase = 12107, kItemCount = 1400;  // (1-based string ids, EU)
constexpr uint32_t kIqNameBase = 9959, kIqDescBase = 10028, kIqCount = 69;  // IQ skills: name / description = base + skill id

struct Info {
    int item = -1;
    int category = -1;  // enum item_category (GetItemCategory)
    int buy = 0, sell = 0;
    int move = -1;  // TMs/HMs: the move taught
    int move_type = 0, move_category = 0, power = 0, accuracy = 0, pp = 0;
    uint32_t type_string = 0;  // GetTypeStringId(move_type)
};
void publish(const Info& info);  // game thread (the GetStringFromFile hook)
Info latest();

// The game's message strings (MESSAGE/text_?.str), read once from the ROM.
class Strings {
public:
    bool load(const std::vector<uint8_t>& rom, char language);  // 'e', 'f', 'g', 's', 'i'; English if that file is missing
    std::string raw(uint32_t id) const;                          // 1-based id, Latin-1 with the game's [tags]
    bool loaded() const { return !data_.empty(); }
private:
    std::vector<uint8_t> data_;
};

// Moves (the dungeon moves list, the "forget a move" list): one page with everything the game's Info pages show, and the numbers
// behind its stars. EU string ids: names 8176 + move id, the Info text 10148 + id (its "Basic Information" page is the description),
// range texts 10097 + move_data.range_string_idx, type names 13773 + type.
constexpr uint32_t kMoveNameBase = 8176, kMoveInfoBase = 10148, kRangeBase = 10097, kTypeNameBase = 13773, kMoveCount = 559;
struct Move {
    int id = -1;
    int pp = -1, max_pp = 0, ginseng = 0;    // pp -1: not known (only the table's PP is shown)
    int power = 0, accuracy = 0, type = 0, category = 0, range = 0, strikes = 1, crit = 0;
};
int move_by_name(const std::string& label, const Strings& text);  // the move whose name a list row shows (the longest that fits); -1
std::string move_html(const Move& move, const Strings& text);

std::string plain(const std::string& raw);  // tags dropped, Latin-1 -> UTF-8 (names, labels)
std::string html(const std::string& raw);    // a long description as RML: colours, rules, line breaks; help lines and later pages cut
std::string panel_html(const Info& info, const Strings& text);  // the whole panel
int iq_skill(const std::string& label, const Strings& text);    // the IQ skill whose name a list row shows (its check mark etc. ignored); -1
std::string iq_html(int skill, const Strings& text);            // the panel for an IQ skill
}  // namespace eos::item_info
