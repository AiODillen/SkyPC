#include "online_sync.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <vector>

namespace online {
namespace {

constexpr const char* kHeader = "skypc-online 1";
constexpr size_t kMaxDetail = 120;

// The event's free text as the server takes it: printable ASCII.
std::string plain(const std::string& s) {
    std::string out = s.substr(0, kMaxDetail);
    for (char& c : out)
        if (c < 0x20 || c > 0x7e) c = '?';
    return out;
}

std::string event_json(const ledger::Event& e) {
    return "{\"id\":" + json_string(e.id) + ",\"type\":" + json_string(e.origin.type) + ",\"detail\":" +
           json_string(plain(e.origin.detail)) + ",\"dungeon\":" + std::to_string(e.origin.dungeon) + ",\"floor\":" +
           std::to_string(e.origin.floor) + ",\"run\":" + json_string(e.origin.run) + ",\"time\":" +
           std::to_string(std::max<int64_t>(e.time, 0)) + "}";
}

std::string item_json(const ledger::Record& r) {
    return "{\"id\":" + json_string(r.id) + ",\"kind\":" + std::to_string(r.kind) + ",\"event\":" + json_string(r.event) +
           ",\"state\":" + json_string(r.state) + "}";
}

// Just enough JSON for the server's answer: an object holding one array of objects of strings.
class Answer {
public:
    explicit Answer(const std::string& s) : s_(s) {}
    bool read(std::vector<std::string>& refused) {
        std::string key;
        if (!take('{') || !string(key) || key != "refused" || !take(':') || !take('[')) return false;
        if (!take(']')) {
            do {
                if (!entry(refused)) return false;
            } while (take(','));
            if (!take(']')) return false;
        }
        if (!take('}')) return false;
        space();
        return at_ == s_.size();
    }

private:
    bool entry(std::vector<std::string>& refused) {
        if (!take('{')) return false;
        std::string id;
        bool has_id = false, has_why = false;
        do {
            std::string key, value;
            if (!string(key) || !take(':') || !string(value)) return false;
            if (key == "id") id = value, has_id = true;
            has_why = has_why || key == "why";
        } while (take(','));
        if (!take('}') || !has_id || !has_why) return false;
        refused.push_back(std::move(id));
        return true;
    }
    void space() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t' || s_[at_] == '\r' || s_[at_] == '\n')) ++at_;
    }
    bool take(char c) {
        space();
        if (at_ >= s_.size() || s_[at_] != c) return false;
        ++at_;
        return true;
    }
    // An escape stands for itself or, as \uXXXX, for '?': the strings compared here (keys, IDs) are plain ASCII.
    bool string(std::string& out) {
        out.clear();
        if (!take('"')) return false;
        while (at_ < s_.size()) {
            const char c = s_[at_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at_ >= s_.size()) return false;
            if (s_[at_] == 'u') {
                if (s_.size() - at_ < 5) return false;
                at_ += 5;
                out += '?';
            } else {
                out += s_[at_++];
            }
        }
        return false;
    }
    const std::string& s_;
    size_t at_ = 0;
};

}  // namespace

std::string json_string(std::string_view bytes) {
    std::string out = "\"";
    for (const char ch : bytes) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += ch;
        } else if (c < 0x20 || c >= 0x7f) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
        } else {
            out += ch;
        }
    }
    return out + '"';
}

std::optional<Batch> next_batch(const ledger::State& s, const Acked& a, size_t max_records, size_t max_bytes) {
    std::string events, items;
    std::set<std::string> with;  // events already in
    Batch batch;
    constexpr size_t kFrame = sizeof "{\"events\":[],\"items\":[]}" - 1;
    for (const auto& [id, record] : s.records) {
        const auto had = a.items.find(id);
        if (had != a.items.end() && (had->second == "refused" || had->second == record.state)) continue;
        const auto event = s.events.find(record.event);
        if (event == s.events.end()) continue;
        const std::string item = item_json(record);
        const std::string extra = with.count(record.event) ? std::string() : event_json(event->second);
        const size_t records = batch.items.size() + with.size() + 1 + !extra.empty();
        const size_t bytes = kFrame + events.size() + items.size() + item.size() + extra.size() + 2;  // (two commas)
        if (records > max_records || bytes > max_bytes) break;
        if (!extra.empty()) {
            if (!events.empty()) events += ',';
            events += extra;
            with.insert(record.event);
        }
        if (!items.empty()) items += ',';
        items += item;
        batch.items[id] = record.state;
    }
    if (batch.items.empty()) return std::nullopt;
    batch.json = "{\"events\":[" + events + "],\"items\":[" + items + "]}";
    return batch;
}

bool apply_answer(const std::string& body, const Batch& b, Acked& a) {
    std::vector<std::string> refused;
    if (!Answer(body).read(refused)) return false;
    for (const auto& [id, state] : b.items) a.items[id] = state;
    for (const std::string& id : refused)
        if (b.items.count(id)) a.items[id] = "refused";
    return true;
}

void for_account(Acked& a, const std::string& account) {
    if (a.account == account) return;
    a.items.clear();
    a.account = account;
}

bool load(const std::filesystem::path& file, Acked& a) {
    a = {};
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    Acked read;
    if (!std::getline(in, line) || line != kHeader) return false;
    while (std::getline(in, line)) {
        if (line == "end") {
            if (std::getline(in, line)) return false;
            a = std::move(read);
            return true;
        }
        std::istringstream l(line);
        std::string tag, first, second;
        l >> tag >> first;
        if (tag == "A" && !first.empty()) read.account = first;
        else if (tag == "I" && (l >> second)) read.items[first] = second;
        else return false;
    }
    return false;  // (cut short)
}

bool save(const std::filesystem::path& file, const Acked& a) {
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << kHeader << '\n';
        if (!a.account.empty()) out << "A " << a.account << '\n';
        for (const auto& [id, state] : a.items) out << "I " << id << ' ' << state << '\n';
        out << "end\n";
        out.close();
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(temporary, file, ec);
    return !ec;
}

}  // namespace online
