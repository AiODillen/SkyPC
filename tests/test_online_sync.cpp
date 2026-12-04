// What the client still has to send to the online service (game/src/online_sync.cpp), and what it remembers as sent.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

#include "online_sync.hpp"

using namespace online;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), failures++;
}
std::string hex(unsigned n) {
    char b[33];
    std::snprintf(b, sizeof b, "%032x", n);
    return b;
}
// Item n of event `ev` (events are numbered from 100000).
void add(ledger::State& s, unsigned n, unsigned ev, const std::string& state = "held") {
    const std::string e = hex(100000 + ev);
    s.events[e] = {e, {"floor_pickup", "", 3, 2, hex(7)}, 1800000000};
    s.records[hex(n)] = {hex(n), 70, e, state};
}
size_t count(const std::string& in, const std::string& what) {
    size_t n = 0;
    for (size_t at = in.find(what); at != std::string::npos; at = in.find(what, at + 1)) ++n;
    return n;
}
const std::string kAll = "{\"refused\": []}";
}  // namespace

int main() {
    {   // candidates_from_the_answer: only well formed ones, only with a team that passes the same checks
        const std::string team = "1/41/25.30.150.40.41.42.43.500.000000000000000000.0..53-0-0-0";
        const std::string a(32, 'a'), b(32, 'b');
        const auto got = parse_candidates("{\"chance\": 15, \"candidates\": \"" + a + " 73 " + team + "\\n" + b + " 1400 " + team + "\\nshort 73 " +
                                          team + "\\n" + b + " 99 1/41/9999.1\\n" + b + " 99 " + team + "\\n\"}");
        check(got.size() == 2 && got[0].token == a && got[0].reward == 73 && got[0].team == team && got[0].chance == 15 && got[1].token == b &&
                  got[1].reward == 99,
              "the two good lines");
        check(parse_candidates("{\"chance\": 15, \"candidates\": \"\"}").empty(), "no candidates");
        for (const char* bad : {"", "nonsense", "{\"candidates\": \"x\"}", "{\"chance\": 101, \"candidates\": \"\"}", "{\"chance\": 15, \"candidates\": \""})
            check(parse_candidates(bad).empty(), "rubbish: nobody");
    }
    {   // news_from_the_answer, in the words shown (the result is the other player's)
        const auto got = parse_news("{\"news\": \"lost 4142\\nwon 43\\ndrawn 41\\n\"}");
        check(got.size() == 2 && got[0] == "Your team beat an explorer!" && got[1] == "Your team was beaten.", "two lines of news");
        check(parse_news("{\"news\": \"\"}").empty() && parse_news("junk").empty(), "none");
    }
    {   // parses_bounties_and_drops_bad_lines
        const std::string team = "1/41/25.30.150.40.41.42.43.500.000000000000000000.0..53-0-0-0";
        const std::string a(32, 'a'), b(32, 'b');
        const auto got = parse_bounties("{\"bounties\": \"" + a + " 73 " + team + "\\n" + b + " 1400 " + team + "\\n" + b + " 0 1/41/9999.1\\n" +
                                        b + " 0 " + team + "\\n\"}");
        check(got.size() == 2 && got[0].token == a && got[0].reward == 73 && got[0].team == team && got[1].reward == 0, "the two good bounties");
        check(parse_bounties("{\"bounties\": \"\"}").empty() && parse_bounties("junk").empty() && parse_bounties("{\"candidates\": \"x\"}").empty(),
              "no bounties");
    }
    {   // bounty_news_wording (the result is the other player's)
        const auto got = parse_news("{\"news\": \"lost 4142 bounty\\nwon 43 bounty\\nwon 43\\n\"}");
        check(got.size() == 3 && got[0] == "Your wanted team got away with it!" && got[1] == "Your wanted team was caught." &&
                  got[2] == "Your team was beaten.",
              "bounty news");
    }
    {   // nothing_to_send
        check(!next_batch({}, {}), "empty ledger: nothing to send");
    }
    {   // new_items_with_their_events
        ledger::State s;
        add(s, 1, 1);
        add(s, 2, 1);
        const auto b = next_batch(s, {});
        check(b && b->items.size() == 2, "two new items");
        check(b && b->json == "{\"events\":[{\"id\":\"" + hex(100001) +
                          "\",\"type\":\"floor_pickup\",\"detail\":\"\",\"dungeon\":3,\"floor\":2,\"run\":\"" + hex(7) +
                          "\",\"time\":1800000000}],\"items\":[{\"id\":\"" + hex(1) + "\",\"kind\":70,\"event\":\"" +
                          hex(100001) + "\",\"state\":\"held\"},{\"id\":\"" + hex(2) + "\",\"kind\":70,\"event\":\"" +
                          hex(100001) + "\",\"state\":\"held\"}]}",
              "the documented request");
    }
    {   // only_changed_states
        ledger::State s;
        add(s, 1, 1);
        add(s, 2, 2);
        Acked a;
        auto b = next_batch(s, a);
        check(b && apply_answer(kAll, *b, a), "answer taken");
        check(!next_batch(s, a), "all sent: nothing left");
        s.records[hex(2)].state = "used";
        b = next_batch(s, a);
        check(b && b->items.size() == 1 && b->items.count(hex(2)) && b->items.at(hex(2)) == "used", "only the changed item");
        check(b && count(b->json, hex(100002)) == 2 && !count(b->json, hex(100001)), "with its event only");
    }
    {   // batches_respect_both_limits
        ledger::State s;
        for (unsigned i = 0; i < 10000; ++i) add(s, i + 1, i / 3);
        for (const auto& [records, bytes] : {std::pair<size_t, size_t>{2000, 1u << 20}, {2000, 20000}, {7, 1u << 20}}) {
            Acked a;
            std::set<std::string> sent;
            size_t items = 0, batches = 0;
            bool within = true;
            while (auto b = next_batch(s, a, records, bytes)) {
                within = within && b->json.size() <= bytes && count(b->json, "{\"id\":") <= records && !b->items.empty();
                for (const auto& [id, state] : b->items) sent.insert(id), ++items;
                for (const auto& [id, state] : b->items)
                    within = within && count(b->json, "{\"id\":\"" + s.records[id].event) == 1;
                if (!apply_answer(kAll, *b, a) || ++batches > 10000) break;
            }
            check(within, "every batch within both limits, each item with its event");
            check(sent.size() == 10000 && items == 10000, "every item sent once");
        }
        check(!next_batch(s, {}, 1), "no room for an item and its event: nothing");
    }
    {   // older_save_resends_state
        ledger::State s;
        add(s, 1, 1);
        Acked a;
        a.items[hex(1)] = "used";
        const auto b = next_batch(s, a);
        check(b && b->items.at(hex(1)) == "held", "an older save: held again");
    }
    {   // rubbish_answer_acks_nothing
        ledger::State s;
        add(s, 1, 1);
        const auto b = next_batch(s, {});
        for (const char* body : {"", "<html>502</html>", "{\"refused\": [", "{\"refused\": [{\"id\": \"", "{\"error\":\"x\"}",
                                 "{\"refused\": 1}", "{\"refused\": []} x", "{\"refused\": [{\"id\": \"a\"}]}",
                                 "{\"refused\": [[[[[[[[[[", "[]", "null"}) {
            Acked a;
            check(!apply_answer(body, *b, a) && a.items.empty(), body);
        }
    }
    {   // refused_not_resent
        ledger::State s;
        add(s, 1, 1);
        add(s, 2, 2);
        Acked a;
        auto b = next_batch(s, a);
        check(apply_answer("{\"refused\": [{\"id\": \"" + hex(1) + "\", \"why\": \"taken\"}, {\"why\":\"bad\",\"id\":\"\"}]}\n", *b, a),
              "an answer with refusals");
        check(a.items[hex(1)] == "refused" && a.items[hex(2)] == "held" && a.items.size() == 2, "refused is remembered");
        s.records[hex(1)].state = "sold";
        check(!next_batch(s, a), "a refused item is not sent again");
    }
    {   // strings_are_escaped
        check(json_string("a\"b\\c\nd\x01") == "\"a\\\"b\\\\c\\u000ad\\u0001\"", "quote, backslash, control bytes");
        check(json_string("Pok\xe9pals\x7f") == "\"Pok\\u00e9pals\\u007f\"", "a game byte as its Latin-1 character");
        ledger::State s;
        add(s, 1, 1);
        s.events[hex(100001)].origin.detail = "Kec\"leon\n\xe9" + std::string(200, 'x');
        const auto b = next_batch(s, {});
        check(b && count(b->json, "\"detail\":\"Kec\\\"leon??" + std::string(110, 'x') + "\",") == 1,
              "a detail is plain text of at most 120");
    }
    const auto dir = std::filesystem::temp_directory_path() / "skypc_test_online_sync";
    std::filesystem::create_directories(dir);
    const auto file = dir / "game.sav.online";
    std::filesystem::remove(file);
    {   // ack_file_round_trip
        Acked a;
        check(load(file, a) && a.items.empty() && a.account.empty(), "no file: nothing sent yet");
        a.account = hex(5);
        a.items = {{hex(1), "held"}, {hex(2), "refused"}};
        check(save(file, a), "written");
        Acked back;
        check(load(file, back) && back.account == a.account && back.items == a.items, "read back");
    }
    {   // damaged_ack_file_means_nothing_acked
        std::ifstream in(file, std::ios::binary);
        const std::string whole((std::istreambuf_iterator<char>(in)), {});
        for (const std::string& text : {std::string("junk\n"), whole.substr(0, whole.size() / 2), whole.substr(0, whole.size() - 4),
                                        std::string("skypc-online 2\nend\n"), std::string("skypc-online 1\nX y\nend\n")}) {
            std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
            Acked a;
            a.items["old"] = "held";
            check(!load(file, a) && a.items.empty() && a.account.empty(), "damaged: nothing acked");
        }
    }
    {   // other_account_means_nothing_acked
        Acked a{hex(5), {{hex(1), "held"}}};
        for_account(a, hex(5));
        check(a.items.size() == 1, "same account keeps");
        for_account(a, hex(6));
        check(a.items.empty() && a.account == hex(6), "another account starts over");
    }
    std::filesystem::remove_all(dir);
    return failures ? 1 : 0;
}
