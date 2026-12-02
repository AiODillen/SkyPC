#include "ledger_origins.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace ledger {

namespace {
constexpr std::string_view kStarts[] = {"floor_pickup", "enemy_drop", "mission_reward", "box", "shop", "swap",
                                        "recycle", "gift", "wonder_mail", "invader_reward", "unknown"};
constexpr std::string_view kEnds[] = {"sold", "given", "used"};
template <class T> bool one_of(const T& list, std::string_view v) { return std::find(std::begin(list), std::end(list), v) != std::end(list); }
}  // namespace

bool is_end_type(std::string_view type) { return one_of(kEnds, type); }

std::vector<CallSite> parse_origins(std::string_view text) {
    std::vector<CallSite> out;
    std::istringstream in{std::string(text)};
    std::string line;
    for (int n = 1; std::getline(in, line); ++n) {
        line = line.substr(0, line.find('#'));
        std::istringstream l(line);
        std::string module, address, type;
        if (!(l >> module)) continue;
        CallSite s{module, 0, {}, {}};
        l >> address >> type;
        const auto [end, error] = std::from_chars(address.data(), address.data() + address.size(), s.lr, 16);
        const bool module_ok = module == "main" || (module.size() == 5 && module.compare(0, 2, "ov") == 0);
        if (!module_ok || address.empty() || error != std::errc{} || end != address.data() + address.size() ||
            (!one_of(kStarts, type) && !one_of(kEnds, type)))
            throw std::runtime_error("ledger_origins: bad line " + std::to_string(n));
        s.type = type;
        l >> std::ws;
        std::getline(l, s.detail);
        s.detail.erase(s.detail.find_last_not_of(" \t\r") + 1);
        out.push_back(std::move(s));
    }
    return out;
}

const CallSite* origin_for(const std::vector<CallSite>& sites, uint32_t lr, int overlay) {
    char module[8] = "main";
    if (overlay >= 0) std::snprintf(module, sizeof module, "ov%03d", overlay % 1000);
    for (const CallSite& s : sites)
        if (s.lr == lr && s.module == module) return &s;
    return nullptr;
}

}  // namespace ledger
