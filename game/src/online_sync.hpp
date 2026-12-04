#pragma once
// What the online service still has to be told about a committed ledger state, and what it has confirmed (kept in
// <save name>.online, so the ledger file itself is the queue). No platform code, no network.
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "item_ledger.hpp"
#include "online.hpp"  // Candidate

namespace online {

struct Acked {
    std::string account;                       // who got them
    std::map<std::string, std::string> items;  // id -> the state the server has; "refused": it will not take the item
};
struct Batch {
    std::string json;                          // the body of POST /v1/records
    std::map<std::string, std::string> items;  // id -> the state in it
};

// The next request: items whose state the server does not have, each with its event; nothing to send: no batch.
std::optional<Batch> next_batch(const ledger::State& s, const Acked& a, size_t max_records = 2000, size_t max_bytes = 1u << 20);
// The server's answer to `b`. False, and `a` untouched, unless the body is the documented {"refused": [...]}.
bool apply_answer(const std::string& body, const Batch& b, Acked& a);
void for_account(Acked& a, const std::string& account);  // forgets what another account got
// A missing file: true, nothing. A damaged one: false, nothing.
bool load(const std::filesystem::path& file, Acked& a);
bool save(const std::filesystem::path& file, const Acked& a);  // a temporary file, then renamed over it
std::string json_string(std::string_view bytes);               // quoted; bytes outside ASCII as Latin-1
// The answers of POST /v1/candidates and /v1/news (server/README.md). Anything not as documented is left out; `run` is
// left empty. News comes back as the lines to show.
std::vector<Candidate> parse_candidates(const std::string& body);
std::vector<std::string> parse_news(const std::string& body);
std::vector<Candidate> parse_bounties(const std::string& body);  // POST /v1/bounties; `chance` stays 0

}  // namespace online
