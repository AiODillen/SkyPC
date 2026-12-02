#pragma once
// Where items come from and go to: a table of the game's calls that add or remove items (ledger_origins.txt), by the address
// the call returns to.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ledger {

struct CallSite {
    std::string module;  // "main" or "ovNNN"
    uint32_t lr;         // the return address
    std::string type, detail;
};
// Lines: MODULE LR TYPE [detail], # comments. Throws std::runtime_error naming the line on a bad one.
std::vector<CallSite> parse_origins(std::string_view text);
// The site returning to `lr` in overlay `overlay` (-1: main), or null.
const CallSite* origin_for(const std::vector<CallSite>& sites, uint32_t lr, int overlay);
// An origin type that ends items instead (sold, given, used).
bool is_end_type(std::string_view type);

}  // namespace ledger
