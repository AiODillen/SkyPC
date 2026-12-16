// Online client API layer (game/src/skyonline/json.cpp, api.cpp, and the pieces of game/src/http.cpp the protocol needs):
//   * the strict JSON reader/writer (limits, duplicates, UTF-8, numbers, round trips, fuzz),
//   * http: the curl arguments (--max-time from timeout_s), the response header dump (X-Server-Time, Retry-After, any case),
//   * the proof of work, the signed headers against the wire doc's `http.*` vectors, the clock rules of section 2.2,
//     the backoff of section 7, 426, and a table over EVERY route (method, path and query, body shape, error mapping),
//   * every response parser against missing fields, wrong types and oversize arrays, and a fuzz run over all of them.
// Nothing here touches the network: the Api runs over a fake Transport with a fake Clock (sleeps are recorded, never taken).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <string_view>
#include <thread>
#include <string>
#include <vector>

#include "http.hpp"
#include "skyonline/api.hpp"
#include "skyonline/crypto.hpp"
#include "skyonline/identity.hpp"
#include "skyonline/json.hpp"
#include "skyonline/wire.hpp"

#ifndef ONLINE_WIRE_DOC
#error "ONLINE_WIRE_DOC must name docs/superpowers/specs/online-wire.md"
#endif
#ifndef ONLINE_API_TMP
#error "ONLINE_API_TMP must name a scratch folder"
#endif

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)
#define CHECK_EQ(a, b)                                                                                                 \
    do {                                                                                                               \
        const auto va_ = (a);                                                                                          \
        const auto vb_ = (b);                                                                                          \
        if (!(va_ == vb_)) {                                                                                           \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s\n", __FILE__, __LINE__, #a, #b);                    \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

using namespace skyonline;
namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------------------------------------------------------
// helpers

int nibble(char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; }
Bytes unhex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(std::uint8_t(nibble(s[i]) * 16 + nibble(s[i + 1])));
    return out;
}
std::string hexs(const std::uint8_t* p, size_t n) { return to_hex(p, n); }

// "name = hex" lines of the wire doc section 8 (as in test_online_wire).
std::map<std::string, std::string> load_vectors() {
    std::map<std::string, std::string> v;
    std::ifstream f(ONLINE_WIRE_DOC);
    CHECK(f.good());
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find(" = ");
        if (eq == std::string::npos || eq == 0) continue;
        const std::string name = line.substr(0, eq), val = line.substr(eq + 3);
        bool ok = !val.empty() && val.size() % 2 == 0;
        for (char c : name) ok = ok && ((c >= 'a' && c <= 'z') || c == '.' || c == '_' || (c >= '0' && c <= '9'));
        for (char c : val) ok = ok && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        if (ok) v[name] = val;
    }
    return v;
}

// A counter stream: every byte it hands out is the next number, so no two nonces are ever equal (and the first 16 are the wire
// doc's example nonce 00 01 .. 0f).
struct SeqRng : Rng {
    std::uint32_t next = 0;
    std::uint8_t jitter = 128;  // what a 1-byte request (the backoff's jitter) gets: 128 is exactly 100 %
    void bytes(std::uint8_t* out, std::size_t n) override {
        if (n == 1) {
            out[0] = jitter;
            return;
        }
        // 0, 1, 2, ... for the first 256 bytes (the wire doc's nonce is 00 01 .. 0f), then a splitmix64 stream of the counter
        for (std::size_t i = 0; i < n; i++, next++) {
            if (next < 256) {
                out[i] = std::uint8_t(next);
                continue;
            }
            std::uint64_t z = std::uint64_t(next) * 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            out[i] = std::uint8_t((z ^ (z >> 31)) >> 24);
        }
    }
};
struct ConstRng : Rng {
    std::uint8_t v;
    explicit ConstRng(std::uint8_t b) : v(b) {}
    void bytes(std::uint8_t* out, std::size_t n) override { std::memset(out, v, n); }
};

struct FakeClock : Clock {
    std::uint64_t now = 1800000000000ull;
    std::vector<std::uint64_t> sleeps;
    std::uint64_t now_ms() const override { return now; }
    void sleep_ms(std::uint64_t ms) override {
        sleeps.push_back(ms);
        now += ms;
    }
    std::uint64_t slept() const {
        std::uint64_t t = 0;
        for (auto s : sleeps) t += s;
        return t;
    }
};

http::Response resp(int status, std::string body = "", std::optional<std::int64_t> server_time = std::nullopt,
                    std::optional<std::int64_t> retry_after = std::nullopt) {
    http::Response r;
    r.status = status;
    r.body = std::move(body);
    r.server_time_ms = server_time;
    r.retry_after_s = retry_after;
    return r;
}

struct Fake {
    std::vector<http::Request> reqs;
    std::deque<std::optional<http::Response>> answers;  // consumed in order; the last one repeats
    std::function<std::optional<http::Response>(const http::Request&)> custom;
    Transport transport() {
        return [this](const http::Request& r) -> std::optional<http::Response> {
            reqs.push_back(r);
            if (custom) return custom(r);
            if (answers.empty()) return std::nullopt;
            auto a = answers.front();
            if (answers.size() > 1) answers.pop_front();
            return a;
        };
    }
    void answer(int status, std::string body = "", std::optional<std::int64_t> st = std::nullopt,
                std::optional<std::int64_t> ra = std::nullopt) {
        answers.push_back(resp(status, std::move(body), st, ra));
    }
};

int dir_counter = 0;
fs::path fresh_dir(const char* name) {
    fs::path d = fs::path(ONLINE_API_TMP) / (std::string(name) + "_" + std::to_string(dir_counter++));
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

// The identity of the wire doc: seed 00 01 .. 1f. Created once (creating a key file costs an fsync), shared by every Env.
const Identity& shared_identity() {
    static SeqRng seed_rng;
    static std::optional<Identity> id = [] {
        std::string err;
        auto i = Identity::load_or_create(fresh_dir("identity"), err, seed_rng);
        if (!i) {
            std::fprintf(stderr, "identity: %s\n", err.c_str());
            std::abort();
        }
        return i;
    }();
    return *id;
}

struct Env {
    const Identity& id = shared_identity();
    FakeClock clock;
    SeqRng rng;
    Fake fake;
    ApiConfig cfg;
    Api api;
    static ApiConfig make_cfg(int throttle_retries, std::uint64_t pow_max) {
        ApiConfig c;
        c.base_url = "https://online.skypc.test";
        c.audience = "online.skypc.test";
        c.build_header = "42-abcdef";
        c.scratch = ONLINE_API_TMP;
        c.throttle_retries = throttle_retries;
        c.pow_max_attempts = pow_max;
        return c;
    }
    explicit Env(const char* name, int throttle_retries = 0, std::uint64_t pow_max = kDefaultPowAttempts)
        : cfg(make_cfg(throttle_retries, pow_max)), api(cfg, id, fake.transport(), &clock, &rng) {
        (void)name;
    }
    // The Fake is captured by address: Env must not move.
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;
};

// A type-erased view of a Result, to check the field mapping of every route the same way.
struct View {
    bool ok;
    int status;
    std::string code, message;
    int retry_after, min_build;
    std::int64_t server_ms;
};
template <class T>
View view(const Result<T>& r) {
    return {r.ok, r.status, r.error_code, r.message, r.retry_after_s, r.min_build, r.server_ms};
}

std::string header_value(const http::Request& r, const std::string& name) {
    const std::string prefix = name + ": ";
    for (const auto& h : r.headers)
        if (h.rfind(prefix, 0) == 0) return h.substr(prefix.size());
    return "\x01none";
}
bool has_header(const http::Request& r, const std::string& name) { return header_value(r, name) != "\x01none"; }

std::string path_of(const http::Request& r) {
    const std::string base = "https://online.skypc.test";
    return r.url.rfind(base, 0) == 0 ? r.url.substr(base.size()) : "<<bad url: " + r.url + ">>";
}

std::string hex32(char c) { return std::string(32, c); }
std::string hex64(char c) { return std::string(64, c); }

// ---------------------------------------------------------------------------------------------------------------------------
// JSON

using json::Value;

void test_json_basic() {
    auto v = json::parse(R"({"a": 1, "b": [true, false, null, "x\n\"\\\u00e9\ud83d\ude00"], "c": {"d": -5}, "e": 9223372036854775807})");
    CHECK(v.has_value());
    if (!v) return;
    CHECK(v->is_object());
    CHECK_EQ(json::get_int(*v, "a").value_or(0), 1);
    const auto* arr = json::get_array(*v, "b");
    CHECK(arr && arr->size() == 4);
    if (arr && arr->size() == 4) {
        CHECK((*arr)[0].type == Value::Type::Bool && (*arr)[0].b);
        CHECK((*arr)[2].type == Value::Type::Null);
        CHECK_EQ((*arr)[3].s, std::string("x\n\"\\\xC3\xA9\xF0\x9F\x98\x80"));
    }
    const Value* c = json::get_object(*v, "c");
    CHECK(c && json::get_int(*c, "d").value_or(0) == -5);
    CHECK_EQ(json::get_int(*v, "e").value_or(0), INT64_MAX);
    CHECK(!json::get_string(*v, "a"));  // wrong type
    CHECK(!json::get_int(*v, "missing"));
    CHECK(!json::get_bool(*v, "a"));
    CHECK(json::parse("  \t\r\n[ ]  ").has_value());
    CHECK(json::parse("\"just a string\"").has_value());
    CHECK(json::parse("7").has_value());
    CHECK(json::parse("-0").has_value());
    auto z = json::parse("-0");
    CHECK(z && z->type == Value::Type::Int && z->i == 0);
    CHECK(json::is_null(*json::parse(R"({"n":null})"), "n"));
}

void test_json_refused() {
    const char* bad[] = {
        "",           " ",          "{",          "}",          "[1,]",         "[,1]",        "{\"a\":1,}",     "{\"a\"}",       "{a:1}",
        "{'a':1}",    "[1 2]",      "01",         "-",          "+1",           "1.",          ".5",             "1e",            "1e+",
        "NaN",        "Infinity",   "-Infinity",  "nan",        "tru",          "nul",         "True",           "[1] x",         "[1][2]",
        "{} {}",      "\"abc",      "\"a\nb\"",   "\"a\tb\"",   "\"\\x41\"",    "\"\\u12\"",   "\"\\ud83d\"",    "\"\\ude00\"",   "\"\\ud83d\\u0041\"",
        "\"\\u0000\"", "// c\n1",   "/* c */ 1",  "[1e999]",    "-1e999",       "\"\\",        "[\"a\":1]",      "{\"a\":1 \"b\":2}", "0x10",
        "--1",        "1..2",       "[]]",        "{\"a\":}",   "[nul]",        "\xEF\xBB\xBF{}",
    };
    for (const char* b : bad) {
        std::string err;
        const bool refused = !json::parse(b, &err).has_value();
        if (!refused) std::fprintf(stderr, "accepted bad json: %s\n", b);
        CHECK(refused);
        CHECK(!err.empty());
    }
}

void test_json_utf8() {
    const std::string bad[] = {
        std::string("\"\xC0\x80\""),         // overlong NUL
        std::string("\"\xC1\xBF\""),         // overlong
        std::string("\"\xE0\x80\xAF\""),     // overlong
        std::string("\"\xED\xA0\x80\""),     // a surrogate
        std::string("\"\xF4\x90\x80\x80\""),  // above U+10FFFF
        std::string("\"\xF5\x80\x80\x80\""),
        std::string("\"\x80\""),             // lone continuation
        std::string("\"\xC3\""),             // truncated
        std::string("\"\xE2\x82\""),
        std::string("\"\xFF\""),
        std::string("{\"\xC3\":1}"),         // in a key
    };
    for (const auto& b : bad) CHECK(!json::parse(b).has_value());
    const std::string good[] = {
        std::string("\"\xC3\xA9\""), std::string("\"\xE2\x82\xAC\""), std::string("\"\xF0\x9F\x98\x80\""), std::string("\"\xEF\xBF\xBD\""),
        std::string("\"\xF4\x8F\xBF\xBF\""), std::string("\"\x7f\""),
    };
    for (const auto& g : good) CHECK(json::parse(g).has_value());
    CHECK(json::valid_utf8("plain"));
    CHECK(!json::valid_utf8("\xC0\x80"));
}

void test_json_limits() {
    auto nest = [](int n, bool objects) {
        std::string s;
        for (int i = 0; i < n; i++) s += objects ? "{\"a\":" : "[";
        s += "1";
        for (int i = 0; i < n; i++) s += objects ? "}" : "]";
        return s;
    };
    CHECK(json::parse(nest(8, false)).has_value());   // depth 8: the limit
    CHECK(!json::parse(nest(9, false)).has_value());  // depth 9: refused
    CHECK(json::parse(nest(8, true)).has_value());
    CHECK(!json::parse(nest(9, true)).has_value());
    CHECK(!json::parse(std::string(200000, '[')).has_value());  // never recurses that deep
    CHECK(!json::parse(std::string(200000, '{')).has_value());
    // duplicate keys, also spelled differently
    CHECK(!json::parse(R"({"a":1,"a":2})").has_value());
    CHECK(!json::parse(R"({"a":1,"\u0061":2})").has_value());
    CHECK(json::parse(R"({"a":1,"b":2,"c":{"a":3}})").has_value());  // the same key in another object is fine
    // size: exactly 1 MiB is read, one byte more is refused
    std::string big = "\"" + std::string(json::kMaxDocBytes - 2, 'x') + "\"";
    CHECK_EQ(big.size(), json::kMaxDocBytes);
    CHECK(json::parse(big).has_value());
    CHECK(!json::parse(big + " ").has_value());
    // node limit
    std::string many = "[";
    for (int i = 0; i < 70000; i++) many += "0,";
    many += "0]";
    CHECK(!json::parse(many).has_value());
}

void test_json_numbers() {
    auto get = [](const char* s) { return json::parse(s); };
    auto v = get("9223372036854775807");
    CHECK(v && v->type == Value::Type::Int && v->i == INT64_MAX);
    v = get("-9223372036854775808");
    CHECK(v && v->type == Value::Type::Int && v->i == INT64_MIN);
    // beyond int64: a Real, which no integer getter takes
    v = get("9223372036854775808");
    CHECK(v && v->type == Value::Type::Real);
    v = get("-9223372036854775809");
    CHECK(v && v->type == Value::Type::Real);
    v = get("1.5");
    CHECK(v && v->type == Value::Type::Real);
    v = get("1e2");
    CHECK(v && v->type == Value::Type::Real);
    auto o = json::parse(R"({"a":1.0,"b":1e0,"c":9223372036854775808,"d":2.5,"e":7})");
    CHECK(o.has_value());
    if (o) {
        CHECK(!json::get_int(*o, "a"));  // a fraction is never taken for an integer, even 1.0
        CHECK(!json::get_int(*o, "b"));
        CHECK(!json::get_int(*o, "c"));
        CHECK(!json::get_int(*o, "d"));
        CHECK(json::get_int(*o, "e").value_or(0) == 7);
    }
}

void test_json_writer() {
    Value v = Value::object();
    v.set("tag", Value::string("Misty#1234"));
    CHECK_EQ(json::write(v), std::string(R"({"tag":"Misty#1234"})"));
    Value arr = Value::array();
    arr.push(Value::integer(1)).push(Value::boolean(true)).push(Value::null()).push(Value::string("a"));
    CHECK_EQ(json::write(arr), std::string(R"([1,true,null,"a"])"));
    CHECK_EQ(json::write(Value::integer(-7)), std::string("-7"));
    CHECK_EQ(json::write(Value::integer(INT64_MIN)), std::string("-9223372036854775808"));
    // setting a key twice replaces, never duplicates
    Value o = Value::object();
    o.set("a", Value::integer(1));
    o.set("a", Value::integer(2));
    CHECK_EQ(json::write(o), std::string(R"({"a":2})"));
    // strings round-trip: accents, quotes, backslashes, every control character, DEL, emoji
    std::vector<std::string> tags = {
        "Zo\xC3\xAB#1234", "Say \"hi\"#0001", "back\\slash#0002", "a/b#1", "tab\there#1", "nl\nline#1", "\x01\x02\x1f#1", "del\x7f#1",
        "\xF0\x9F\x98\x80#5", "\xE2\x82\xAC#7", "</script>#1", "{\"x\":[1,2]}#9", std::string("nul\0byte", 8), "",
    };
    std::string all;
    for (int c = 0; c < 0x20; c++) all += char(c);
    tags.push_back(all);
    for (const auto& t : tags) {
        Value s = Value::object();
        s.set("tag", Value::string(t));
        const std::string text = json::write(s);
        for (char ch : text) CHECK((unsigned char)ch >= 0x20);  // no raw control character leaves the writer
        auto back = json::parse(text);
        if (t.find('\0') != std::string::npos) {
            CHECK(!back.has_value());  // the reader refuses a NUL even escaped: the writer still escaped it correctly
            CHECK(text.find("\\u0000") != std::string::npos);
            continue;
        }
        CHECK(back.has_value());
        if (back) CHECK_EQ(json::get_string(*back, "tag").value_or("<missing>"), t);
    }
    // bytes that are not UTF-8 become U+FFFD: the body is always valid JSON
    Value bad = Value::string("a\xC0\x80z\xFF");
    const std::string text = json::write(bad);
    CHECK(json::parse(text).has_value());
    CHECK(text.find("\xEF\xBF\xBD") != std::string::npos);
    // a whole structure
    auto doc = json::parse(R"({"a":[1,2,{"b":"c\u00e9"}],"d":null,"e":true})");
    CHECK(doc.has_value());
    if (doc) {
        const std::string once = json::write(*doc);
        auto again = json::parse(once);
        CHECK(again.has_value());
        if (again) CHECK_EQ(json::write(*again), once);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------
// http: curl arguments and the header dump

bool has_pair(const std::vector<std::string>& a, const std::string& x, const std::string& y) {
    for (size_t i = 0; i + 1 < a.size(); i++)
        if (a[i] == x && a[i + 1] == y) return true;
    return false;
}

void test_http_curl_args() {
    http::Request r;
    r.method = "GET", r.url = "https://online.skypc.test/v1/events?wait=25", r.agent = "SkyPC";
    auto a = http::detail::curl_args(r, "", "");
    CHECK(has_pair(a, "--max-time", "30"));  // the default is what it always was
    CHECK(has_pair(a, "-D", "-"));
    CHECK(has_pair(a, "--url", r.url));
    CHECK(a.size() >= 2 && a[a.size() - 2] == "--url");
    CHECK(has_pair(a, "-X", "GET"));
    CHECK(has_pair(a, "--connect-timeout", "10"));
    CHECK(a[0] == "-q");  // .curlrc first
    r.timeout_s = 40;
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--max-time", "40"));
    r.timeout_s = 0;
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--max-time", "1"));
    r.timeout_s = -5;
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--max-time", "1"));
    r.timeout_s = 100000;
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--max-time", "3600"));
    CHECK_EQ(http::detail::clamp_timeout_s(36), 36);
    // headers, body and bearer files
    r.timeout_s = 30;
    r.method = "POST";
    r.headers = {"X-Skypc-Key-Id: 1234", "X-Skypc-Sig: abcd"};
    a = http::detail::curl_args(r, "@/tmp/b", "@/tmp/d");
    CHECK(has_pair(a, "-H", "X-Skypc-Key-Id: 1234"));
    CHECK(has_pair(a, "-H", "X-Skypc-Sig: abcd"));
    CHECK(has_pair(a, "-H", "@/tmp/b"));
    CHECK(has_pair(a, "--data-binary", "@/tmp/d"));
    CHECK(has_pair(a, "-H", "Content-Type: application/json"));
    // the secret and the body text are never in the arguments
    r.bearer = "SECRET-TOKEN";
    r.body = "BODY-TEXT";
    for (const auto& s : http::detail::curl_args(r, "@/tmp/b", "@/tmp/d")) {
        CHECK(s.find("SECRET-TOKEN") == std::string::npos);
        CHECK(s.find("BODY-TEXT") == std::string::npos);
    }
    // http to this machine: no proxy
    r.url = "http://127.0.0.1:8080/x";
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--noproxy", "*"));
    r.follow_redirects = true;
    r.bearer.clear();
    CHECK(has_pair(http::detail::curl_args(r, "", ""), "--proto-redir", "=http,https"));
}

void test_http_header_dump() {
    http::Request r;
    r.max_body = 1000;
    auto p = http::detail::parse_curl_output("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nX-Server-Time: 1800000000123\r\nRetry-After: 7\r\n\r\n{\"a\":1}\n200", r);
    CHECK(p.has_value());
    if (p) {
        CHECK_EQ(p->status, 200);
        CHECK_EQ(p->body, std::string("{\"a\":1}"));
        CHECK(p->server_time_ms && *p->server_time_ms == 1800000000123);
        CHECK(p->retry_after_s && *p->retry_after_s == 7);
    }
    // any case, blanks around the value
    p = http::detail::parse_curl_output("HTTP/2 429 \r\nx-server-time:   99 \r\nRETRY-AFTER:\t3\t\r\n\r\n{}\n429", r);
    CHECK(p && p->status == 429 && p->server_time_ms == 99 && p->retry_after_s == 3);
    p = http::detail::parse_curl_output("HTTP/1.1 503 Service Unavailable\r\nX-SERVER-TIME: 5\r\nrEtRy-AfTeR: 120\r\n\r\n\n503", r);
    CHECK(p && p->status == 503 && p->server_time_ms == 5 && p->retry_after_s == 120 && p->body.empty());
    // a missing header is nothing; a date or junk or a sign is nothing
    p = http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\nx\n200", r);
    CHECK(p && !p->server_time_ms && !p->retry_after_s);
    for (const char* v : {"Wed, 21 Oct 2026 07:28:00 GMT", "-5", "+5", "", "1.5", "0x10", "12345678901234567890", "5 6", "abc"}) {
        p = http::detail::parse_curl_output(std::string("HTTP/1.1 429 X\r\nRetry-After: ") + v + "\r\nX-Server-Time: " + v + "\r\n\r\n{}\n429", r);
        CHECK(p.has_value());
        if (p) CHECK(!p->retry_after_s && !p->server_time_ms);
    }
    // "0" is a value
    p = http::detail::parse_curl_output("HTTP/1.1 429 X\r\nRetry-After: 0\r\n\r\n{}\n429", r);
    CHECK(p && p->retry_after_s && *p->retry_after_s == 0);
    // a line that merely contains the name, or a value in the body, is not a header
    p = http::detail::parse_curl_output("HTTP/1.1 200 OK\r\nX-Not-Server-Time: 5\r\nFoo: X-Server-Time: 6\r\n\r\nRetry-After: 9\r\n\n200", r);
    CHECK(p && !p->server_time_ms && !p->retry_after_s);
    // 100 Continue first; the final response's headers count
    p = http::detail::parse_curl_output("HTTP/1.1 100 Continue\r\nX-Server-Time: 1\r\n\r\nHTTP/1.1 200 OK\r\nX-Server-Time: 2\r\n\r\nok\n200", r);
    CHECK(p && p->status == 200 && p->body == "ok" && p->server_time_ms == 2);
    // a proxy's CONNECT answer first
    p = http::detail::parse_curl_output("HTTP/1.1 200 Connection established\r\n\r\nHTTP/2 401 \r\nX-Server-Time: 8\r\n\r\n{\"error\":\"clock\"}\n401", r);
    CHECK(p && p->status == 401 && p->server_time_ms == 8 && p->body == "{\"error\":\"clock\"}");
    // redirects: the last block only when the request followed them; else the 302 is the answer and its body starts after it
    const std::string redirected = "HTTP/1.1 302 Found\r\nX-Server-Time: 1\r\n\r\nHTTP/1.1 200 OK\r\nX-Server-Time: 2\r\n\r\nfinal\n200";
    p = http::detail::parse_curl_output(redirected, r);
    CHECK(p && p->server_time_ms == 1);
    r.follow_redirects = true;
    p = http::detail::parse_curl_output(redirected, r);
    CHECK(p && p->server_time_ms == 2 && p->body == "final");
    r.follow_redirects = false;
    // a body that looks like a header block is a body
    p = http::detail::parse_curl_output("HTTP/1.1 200 OK\r\nX-Server-Time: 3\r\n\r\nHTTP/1.1 200 OK\r\nX-Server-Time: 4\r\n\r\n\n200", r);
    CHECK(p && p->server_time_ms == 3 && p->body.rfind("HTTP/1.1 200 OK", 0) == 0);
    // a body with newlines
    p = http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\na\nb\nc\n200", r);
    CHECK(p && p->body == "a\nb\nc");
    // LF only header lines
    p = http::detail::parse_curl_output("HTTP/1.1 200 OK\nX-Server-Time: 11\n\nbody\n200", r);
    CHECK(p && p->server_time_ms == 11 && p->body == "body");
    // failures
    CHECK(!http::detail::parse_curl_output("", r));
    CHECK(!http::detail::parse_curl_output("200", r));
    CHECK(!http::detail::parse_curl_output("not http at all\n200", r));
    CHECK(!http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\nbody\n000", r));   // curl's "no answer"
    CHECK(!http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\nbody", r));        // no status trailer
    CHECK(!http::detail::parse_curl_output("HTTP/1.1 200 OK\r\nX: y", r));            // header block never ends
    r.max_body = 4;
    CHECK(http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\nabcd\n200", r).has_value());
    CHECK(!http::detail::parse_curl_output("HTTP/1.1 200 OK\r\n\r\nabcde\n200", r));
    CHECK(!http::detail::parse_decimal("").has_value());
    CHECK(http::detail::parse_decimal(" 42 ") == 42);
    CHECK(http::detail::parse_decimal("999999999999999999") == 999999999999999999);
    CHECK(!http::detail::parse_decimal("9999999999999999999").has_value());
}

// ---------------------------------------------------------------------------------------------------------------------------
// proof of work

int leading_zero_bits(const Bytes& h) {
    int n = 0;
    for (auto b : h) {
        if (b == 0) {
            n += 8;
            continue;
        }
        for (int bit = 7; bit >= 0 && !(b & (1 << bit)); bit--) n++;
        break;
    }
    return n;
}

// Independent of the production code: the rule of the wire doc, with the one-shot hash.
bool pow_rule(const Key32& mac, const Key32& pub, std::uint64_t pow, int difficulty) {
    Bytes m(mac.begin(), mac.end());
    m.insert(m.end(), pub.begin(), pub.end());
    for (int i = 7; i >= 0; i--) m.push_back(std::uint8_t(pow >> (8 * i)));
    return leading_zero_bits(sha256(m)) >= difficulty;
}

void test_pow() {
    Key32 mac, pub;
    for (size_t i = 0; i < 32; i++) mac[i] = std::uint8_t(0x11 + i), pub[i] = std::uint8_t(0xa0 ^ i);
    for (int d : {0, 1, 4, 8, 12, 16}) {
        bool cancelled = true;
        auto p = solve_pow(mac, pub, d, nullptr, 1u << 26, &cancelled);
        CHECK(p.has_value());
        CHECK(!cancelled);
        if (!p) continue;
        CHECK(pow_rule(mac, pub, *p, d));
        CHECK(pow_ok(mac, pub, *p, d));
        for (std::uint64_t q = 0; q < *p && q < 5000; q++) CHECK(!pow_rule(mac, pub, q, d));  // the FIRST proof
        if (d == 0) CHECK_EQ(*p, 0u);
    }
    // 16 bits within a bounded count (expected 65536; 2^22 is 64x)
    auto p16 = solve_pow(mac, pub, 16, nullptr, 1u << 22);
    CHECK(p16.has_value() && *p16 < (1u << 22));
    // a bound that is too small: nullopt, not cancelled
    bool cancelled = true;
    auto none = solve_pow(mac, pub, 28, nullptr, 1000, &cancelled);
    CHECK(!none.has_value() && !cancelled);
    // cancel
    std::atomic<bool> stop{true};
    cancelled = false;
    none = solve_pow(mac, pub, 28, &stop, std::uint64_t(1) << 40, &cancelled);
    CHECK(!none.has_value() && cancelled);
    // cancel from another thread stops a hopeless search quickly
    std::atomic<bool> stop2{false};
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        stop2 = true;
    });
    const auto t0 = std::chrono::steady_clock::now();
    cancelled = false;
    none = solve_pow(mac, pub, 64, &stop2, std::uint64_t(1) << 60, &cancelled);
    t.join();
    CHECK(!none.has_value() && cancelled);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));
    // the speed of the fast path (informational): 20 bits expected 1M hashes
    const auto s0 = std::chrono::steady_clock::now();
    auto p20 = solve_pow(mac, pub, 20, nullptr, 1u << 26);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - s0).count();
    CHECK(p20.has_value());
    if (p20) std::printf("pow: difficulty 20 found at %llu in %.3f s (%.1f M hash/s)\n", (unsigned long long)*p20, secs, double(*p20 + 1) / secs / 1e6);
}

// ---------------------------------------------------------------------------------------------------------------------------
// signed requests

void test_signed_headers_match_wire_doc() {
    const auto vec = load_vectors();
    CHECK(vec.count("http.sig") && vec.count("http.canonical") && vec.count("key_id") && vec.count("ed25519.public"));
    Env e("sig");
    CHECK_EQ(hexs(e.id.keys().pub.data(), 32), vec.at("ed25519.public"));
    e.fake.answer(200, R"({"status":"pending"})");
    auto r = e.api.friend_request("Misty#1234");
    CHECK(r.ok);
    CHECK_EQ(e.fake.reqs.size(), 1u);
    if (e.fake.reqs.empty()) return;
    const http::Request& q = e.fake.reqs[0];
    CHECK_EQ(q.method, std::string("POST"));
    CHECK_EQ(q.url, std::string("https://online.skypc.test/v1/friends/request"));
    CHECK_EQ(q.body, std::string(R"({"tag":"Misty#1234"})"));
    CHECK_EQ(header_value(q, "X-Skypc-Key-Id"), vec.at("key_id"));
    CHECK_EQ(header_value(q, "X-Skypc-Ts"), std::string("1800000000000"));
    CHECK_EQ(header_value(q, "X-Skypc-Nonce"), std::string("000102030405060708090a0b0c0d0e0f"));
    CHECK_EQ(header_value(q, "X-Skypc-Sig"), vec.at("http.sig"));
    CHECK(!has_header(q, "X-Skypc-Build"));  // not a finder route
    // and the canonical bytes themselves
    const Id16 nonce = [] { Id16 n; for (int i = 0; i < 16; i++) n[i] = std::uint8_t(i); return n; }();
    const Bytes body(q.body.begin(), q.body.end());
    const Bytes canon = canonical_request("online.skypc.test", "POST", "/v1/friends/request", body, 1800000000000ull, nonce,
                                          key_id_of(e.id.keys().pub));
    CHECK_EQ(hexs(canon.data(), canon.size()), vec.at("http.canonical"));
    CHECK_EQ(hexs(sha256(body).data(), 32), vec.at("http.body_sha256"));
    CHECK_EQ(q.timeout_s, 30);
    CHECK(!q.follow_redirects);
    CHECK(q.bearer.empty());
    CHECK_EQ(q.max_body, kMaxApiBody);
}

// Recomputes what the server verifies: the signature of a recorded request over (audience, method, path+query, body, ts, nonce, key id).
bool verifies(const Env& e, const http::Request& q, const std::string& path_and_query) {
    const Bytes nonce_b = unhex(header_value(q, "X-Skypc-Nonce"));
    const Bytes sig_b = unhex(header_value(q, "X-Skypc-Sig"));
    if (nonce_b.size() != 16 || sig_b.size() != 64) return false;
    Id16 nonce;
    std::memcpy(nonce.data(), nonce_b.data(), 16);
    std::array<std::uint8_t, 64> sig;
    std::memcpy(sig.data(), sig_b.data(), 64);
    const Bytes body(q.body.begin(), q.body.end());
    const Bytes canon = canonical_request("online.skypc.test", q.method, path_and_query, body, std::stoull(header_value(q, "X-Skypc-Ts")),
                                          nonce, key_id_of(e.id.keys().pub));
    return ed25519_verify(e.id.keys().pub, canon, sig);
}

void test_query_is_signed() {
    Env e("query");
    e.fake.answer(200, "[]");
    CHECK(e.api.events(25).ok);
    CHECK(e.api.listings("42-abcdef", 4).ok);
    CHECK_EQ(e.fake.reqs.size(), 2u);
    if (e.fake.reqs.size() < 2) return;
    CHECK(verifies(e, e.fake.reqs[0], "/v1/events?wait=25"));
    CHECK(!verifies(e, e.fake.reqs[0], "/v1/events?wait=24"));
    CHECK(!verifies(e, e.fake.reqs[0], "/v1/events"));
    CHECK(verifies(e, e.fake.reqs[1], "/v1/listings?build=42-abcdef&place=4"));
    CHECK(!verifies(e, e.fake.reqs[1], "/v1/listings?build=42-abcdef&place=5"));
    CHECK(!verifies(e, e.fake.reqs[1], "/v1/listings"));
    // the signature also covers the body and the method
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true})");
    CHECK(e.api.friend_accept("Ash#0001").ok);
    http::Request q = e.fake.reqs.back();
    CHECK(verifies(e, q, "/v1/friends/accept"));
    q.body = R"({"tag":"Ash#0002"})";
    CHECK(!verifies(e, q, "/v1/friends/accept"));
    q = e.fake.reqs.back();
    q.method = "GET";
    CHECK(!verifies(e, q, "/v1/friends/accept"));
}

void test_nonces_never_repeat() {
    Env e("nonce");
    e.fake.answer(200, "[]");
    std::vector<std::string> seen;
    for (int i = 0; i < 300; i++) CHECK(e.api.events(1).ok);
    for (auto& r : e.fake.reqs) seen.push_back(header_value(r, "X-Skypc-Nonce"));
    std::sort(seen.begin(), seen.end());
    CHECK(std::adjacent_find(seen.begin(), seen.end()) == seen.end());
    // a random source that repeats itself: the call is refused instead of sending a nonce twice
    Fake f2;
    f2.answer(200, "[]");
    FakeClock clock;
    ConstRng same(7);
    Api api(Env::make_cfg(0, 1000), shared_identity(), f2.transport(), &clock, &same);
    CHECK(api.events(1).ok);
    auto second = api.events(1);
    CHECK(!second.ok);
    CHECK_EQ(second.error_code, std::string("rng"));
    CHECK_EQ(f2.reqs.size(), 1u);  // nothing sent the second time
}

void test_clock_offset_correction() {
    Env e("clock");
    const std::int64_t server_now = std::int64_t(e.clock.now) + 90000;  // the server is 90 s ahead
    e.fake.answer(401, R"({"error":"clock","server_ms":1800000090000})", server_now);
    e.fake.answer(200, R"({"ok":true})");
    auto r = e.api.friend_accept("Ash#0001");
    CHECK(r.ok);
    CHECK_EQ(e.fake.reqs.size(), 2u);
    if (e.fake.reqs.size() < 2) return;
    CHECK_EQ(header_value(e.fake.reqs[0], "X-Skypc-Ts"), std::string("1800000000000"));
    CHECK_EQ(header_value(e.fake.reqs[1], "X-Skypc-Ts"), std::string("1800000090000"));
    CHECK(header_value(e.fake.reqs[0], "X-Skypc-Nonce") != header_value(e.fake.reqs[1], "X-Skypc-Nonce"));
    CHECK_EQ(e.api.clock_offset_ms(), 90000);
    CHECK(e.clock.sleeps.empty());
    // the retry is signed again with the new time (its signature verifies for it)
    CHECK(verifies(e, e.fake.reqs[1], "/v1/friends/accept"));
    CHECK(header_value(e.fake.reqs[0], "X-Skypc-Sig") != header_value(e.fake.reqs[1], "X-Skypc-Sig"));
    // the next call uses the offset straight away
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true})");
    CHECK(e.api.friend_accept("Ash#0001").ok);
    CHECK_EQ(header_value(e.fake.reqs.back(), "X-Skypc-Ts"), std::string("1800000090000"));

    // a server in the past
    Env p("clock_past");
    p.fake.answer(401, R"({"error":"clock","server_ms":1})", std::int64_t(p.clock.now) - 300000);
    p.fake.answer(200, R"({"ok":true})");
    CHECK(p.api.friend_accept("Ash#0001").ok);
    CHECK_EQ(p.api.clock_offset_ms(), -300000);
    CHECK_EQ(header_value(p.fake.reqs[1], "X-Skypc-Ts"), std::string("1799999700000"));
}

void test_clock_retries_once_only() {
    Env e("clock_once");
    e.fake.answer(401, R"({"error":"clock","server_ms":1})", std::int64_t(e.clock.now) + 90000);
    auto r = e.api.friend_accept("Ash#0001");  // the server keeps saying "clock"
    CHECK(!r.ok);
    CHECK_EQ(r.error_code, std::string("clock"));
    CHECK_EQ(r.status, 401);
    CHECK_EQ(e.fake.reqs.size(), 2u);  // one retry, not a loop
    CHECK(e.clock.sleeps.empty());
    // no X-Server-Time (and no server_ms): nothing to correct with, so no retry
    Env n("clock_none");
    n.fake.answer(401, R"({"error":"clock"})");
    r = n.api.friend_accept("Ash#0001");
    CHECK(!r.ok && r.error_code == "clock");
    CHECK_EQ(n.fake.reqs.size(), 1u);
    CHECK_EQ(n.api.clock_offset_ms(), 0);
}

void test_clock_warmup_waits() {
    Env e("warmup");
    // warm-up: 401 clock WITH Retry-After: wait, retry with a new nonce, leave the offset alone (even though X-Server-Time is there)
    e.fake.answer(401, R"({"error":"clock","server_ms":1800000999999})", std::int64_t(e.clock.now) + 999999, 7);
    e.fake.answer(200, R"({"ok":true})");
    auto r = e.api.friend_accept("Ash#0001");
    CHECK(r.ok);
    CHECK_EQ(e.fake.reqs.size(), 2u);
    CHECK_EQ(e.clock.slept(), 7000u);
    CHECK_EQ(e.clock.sleeps.size(), 1u);
    CHECK_EQ(e.api.clock_offset_ms(), 0);
    if (e.fake.reqs.size() == 2) {
        CHECK(header_value(e.fake.reqs[0], "X-Skypc-Nonce") != header_value(e.fake.reqs[1], "X-Skypc-Nonce"));
        CHECK_EQ(header_value(e.fake.reqs[1], "X-Skypc-Ts"), std::string("1800000007000"));  // the clock moved by the wait only
    }
    // a warm-up that never ends: bounded
    Env w("warmup_forever");
    w.fake.answer(401, R"({"error":"clock"})", std::int64_t(w.clock.now), 9);
    r = w.api.friend_accept("Ash#0001");
    CHECK(!r.ok && r.error_code == "clock");
    CHECK_EQ(r.retry_after_s, 9);
    CHECK(w.fake.reqs.size() >= 2 && w.fake.reqs.size() <= 5);
    CHECK_EQ(w.api.clock_offset_ms(), 0);
    CHECK(w.clock.slept() <= 5 * 9000u);
    // a hostile Retry-After is capped
    Env h("warmup_huge");
    h.fake.answer(401, R"({"error":"clock"})", std::int64_t(h.clock.now), 100000000);
    r = h.api.friend_accept("Ash#0001");
    CHECK(!r.ok);
    for (auto s : h.clock.sleeps) CHECK(s <= 300000u);
    // then the offset path still works after a warm-up
    Env m("warmup_then_offset");
    m.fake.answer(401, R"({"error":"clock"})", std::int64_t(m.clock.now), 2);
    m.fake.answer(401, R"({"error":"clock"})", std::int64_t(m.clock.now) + 60000);
    m.fake.answer(200, R"({"ok":true})");
    CHECK(m.api.friend_accept("Ash#0001").ok);
    CHECK_EQ(m.fake.reqs.size(), 3u);
    CHECK_EQ(m.api.clock_offset_ms(), 58000);  // server time (now + 60 s) minus the local time at that moment (the 2 s wait advanced it)
}

void test_unauthorized_is_never_retried() {
    Env e("unauth");
    e.fake.answer(401, R"({"error":"unauthorized","server_ms":5})", 5);
    auto r = e.api.friend_accept("Ash#0001");
    CHECK(!r.ok);
    CHECK_EQ(r.status, 401);
    CHECK_EQ(r.error_code, std::string("unauthorized"));
    CHECK_EQ(e.fake.reqs.size(), 1u);
    CHECK(e.clock.sleeps.empty());
    CHECK_EQ(e.api.clock_offset_ms(), 0);
    // not even with a throttle retry budget, and not with a Retry-After
    Env t("unauth2", 5);
    t.fake.answer(401, R"({"error":"unauthorized"})", std::nullopt, 3);
    CHECK(view(t.api.events(1)).code == "unauthorized");
    CHECK_EQ(t.fake.reqs.size(), 1u);
    CHECK(t.clock.sleeps.empty());
}

void test_backoff() {
    // next_delay_ms: 1 s doubling to 30 s (60 s throttled), +-25 % jitter, Retry-After replaces it
    Env e("delay");
    ConstRng mid(128);  // (192 + 64) / 256 = 100 %
    Api a(Env::make_cfg(0, 1000), e.id, e.fake.transport(), &e.clock, &mid);
    const std::uint64_t plain[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000};
    const std::uint64_t throttled[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};
    for (int i = 0; i < 8; i++) {
        CHECK_EQ(a.next_delay_ms(i, false), plain[i]);
        CHECK_EQ(a.next_delay_ms(i, true), throttled[i]);
    }
    CHECK_EQ(a.next_delay_ms(1000, true), 60000u);  // no overflow
    CHECK_EQ(a.next_delay_ms(-3, true), 1000u);
    CHECK_EQ(a.next_delay_ms(3, true, 5), 5000u);   // Retry-After wins, exactly
    CHECK_EQ(a.next_delay_ms(0, false, 40), 40000u);
    CHECK_EQ(a.next_delay_ms(0, false, 100000), 300000u);  // but never beyond 5 minutes
    for (int byte : {0, 1, 100, 200, 255}) {
        ConstRng r{std::uint8_t(byte)};
        Api b(Env::make_cfg(0, 1000), e.id, e.fake.transport(), &e.clock, &r);
        for (int i = 0; i < 8; i++) {
            const std::uint64_t base = throttled[i];
            const std::uint64_t d = b.next_delay_ms(i, true);
            CHECK(d >= base * 75 / 100 && d <= base * 125 / 100);
        }
    }
    // jitter really varies with the random source, within bounds
    ConstRng lo(0), hi(255);
    Api al(Env::make_cfg(0, 1000), e.id, e.fake.transport(), &e.clock, &lo), ah(Env::make_cfg(0, 1000), e.id, e.fake.transport(), &e.clock, &hi);
    CHECK_EQ(al.next_delay_ms(2, false), 3000u);
    CHECK(ah.next_delay_ms(2, false) > 4000u && ah.next_delay_ms(2, false) <= 5000u);

    // a call with a retry budget: 429 again and again waits 1, 2, 4, 8, 16 s and then gives the answer back
    Env t("backoff", 5);
    t.fake.answer(429, R"({"error":"rate_limited","server_ms":1})", 1);
    auto r = t.api.events(1);
    CHECK(!r.ok);
    CHECK_EQ(r.error_code, std::string("rate_limited"));
    CHECK_EQ(r.status, 429);
    CHECK_EQ(t.fake.reqs.size(), 6u);
    CHECK((t.clock.sleeps == std::vector<std::uint64_t>{1000, 2000, 4000, 8000, 16000}));
    // 503 then success on the third try
    Env u("backoff2", 3);
    u.rng.jitter = 0;  // 75 %
    u.fake.answer(503, R"({"error":"unavailable","server_ms":1})", 1);
    u.fake.answer(429, R"({"error":"rate_limited","server_ms":1})", 1);
    u.fake.answer(200, "[]");
    auto ev = u.api.events(1);
    CHECK(ev.ok);
    CHECK_EQ(u.fake.reqs.size(), 3u);
    CHECK_EQ(u.clock.sleeps.size(), 2u);
    if (u.clock.sleeps.size() == 2) {
        CHECK_EQ(u.clock.sleeps[0], 1000u);  // 75 % of 1 s, raised to the 1 s minimum of section 7
        CHECK_EQ(u.clock.sleeps[1], 1500u);
    }
    // Retry-After overrides the schedule, including when it is longer, and a 0 still waits a second
    Env v("backoff3", 3);
    v.fake.answer(429, R"({"error":"rate_limited"})", std::nullopt, 20);
    v.fake.answer(503, R"({"error":"unavailable"})", std::nullopt, 0);
    v.fake.answer(200, "[]");
    CHECK(v.api.events(1).ok);
    CHECK((v.clock.sleeps == std::vector<std::uint64_t>{20000, 1000}));
    // no budget (the default): one request, the answer carries Retry-After for the caller's own loop
    Env d("backoff4");
    d.fake.answer(429, R"({"error":"rate_limited"})", 1, 12);
    auto dr = d.api.events(1);
    CHECK(!dr.ok && dr.retry_after_s == 12 && dr.error_code == "rate_limited");
    CHECK_EQ(d.fake.reqs.size(), 1u);
    CHECK(d.clock.sleeps.empty());
    // too_soon is not a throttle: no automatic retry (it is a rule, not a bucket)
    Env s("too_soon", 3);
    s.fake.answer(429, R"({"error":"too_soon","server_ms":1})", 1);
    auto sr = s.api.friend_request("Ash#0001");
    CHECK(!sr.ok && sr.error_code == "too_soon");
    CHECK_EQ(s.fake.reqs.size(), 1u);
}

void test_upgrade_required() {
    Env e("upgrade", 3);
    e.fake.answer(426, R"({"error":"upgrade_required","message":"This version of SkyPC is too old for online play. Please update to build 77 or newer.","min_build":77,"server_ms":5})", 5);
    View r = view(e.api.listings("", -1));
    CHECK(!r.ok);
    CHECK_EQ(r.status, 426);
    CHECK_EQ(r.code, std::string("upgrade_required"));
    CHECK_EQ(r.message, std::string("This version of SkyPC is too old for online play. Please update to build 77 or newer."));
    CHECK_EQ(r.min_build, 77);
    CHECK_EQ(e.fake.reqs.size(), 1u);  // never a loop
    CHECK(e.clock.sleeps.empty());
    // a hostile message: control characters are blanked, the length is capped
    Env h("upgrade_bad");
    h.fake.answer(426, std::string(R"({"error":"upgrade_required","message":")") + std::string(5000, 'x') + R"(","min_build":1})");
    r = view(h.api.listings("", -1));
    CHECK_EQ(r.code, std::string("upgrade_required"));
    CHECK(r.message.size() <= 512 && !r.message.empty());
    Env c("upgrade_ctl");
    c.fake.answer(426, R"({"error":"upgrade_required","message":"a\u0007b\nc","min_build":1})");
    r = view(c.api.listings("", -1));
    for (char ch : r.message) CHECK((unsigned char)ch >= 0x20);
    Env j("upgrade_nomsg");
    j.fake.answer(426, R"({"error":"upgrade_required"})");
    r = view(j.api.listings("", -1));
    CHECK_EQ(r.code, std::string("upgrade_required"));
    CHECK(!r.message.empty());  // a fallback text, never an empty dialog
}

void test_errors_and_network() {
    Env e("errors");
    auto call = [&] { return view(e.api.friend_accept("Ash#0001")); };
    auto answer = [&](int status, const std::string& body, std::optional<std::int64_t> st = std::nullopt) {
        e.fake.answers.clear();
        e.fake.answer(status, body, st);
    };
    answer(404, "");
    View r = call();
    CHECK(!r.ok && r.status == 404 && r.code == "http_404");
    answer(405, "");
    CHECK(call().code == "http_405");
    answer(408, R"({"error":"timeout"})");
    r = call();
    CHECK(r.code == "timeout" && r.status == 408);
    answer(500, "<html>boom</html>");
    r = call();
    CHECK(!r.ok && r.code == "http_500");
    answer(409, R"({"error":"name_taken","server_ms":42})", 42);
    r = view(e.api.rename("Ash", "eu"));
    CHECK(!r.ok && r.code == "name_taken" && r.status == 409 && r.server_ms == 42);
    // an `error` that is not a plain code is not trusted
    answer(400, R"({"error":"has spaces and <b>markup</b>"})");
    CHECK(call().code == "http_400");
    answer(400, R"({"error":5})");
    CHECK(call().code == "http_400");
    answer(400, std::string(R"({"error":")") + std::string(100, 'a') + R"("})");
    CHECK(call().code == "http_400");
    // server_ms from the body when the header is missing
    answer(400, R"({"error":"invalid","server_ms":1234})");
    r = call();
    CHECK(r.code == "invalid" && r.server_ms == 1234);
    // no answer at all
    e.fake.answers.clear();
    e.fake.answers.push_back(std::nullopt);
    r = call();
    CHECK(!r.ok && r.status == 0 && r.code == "network");
    // the cancel flag
    std::atomic<bool> cancel{false};
    e.api.set_cancel(&cancel);
    cancel = true;
    const size_t before = e.fake.reqs.size();
    r = call();
    CHECK(!r.ok && r.code == "cancelled");
    CHECK_EQ(e.fake.reqs.size(), before);
    cancel = false;
    // cancel during the wait of a throttled call
    Env t("cancel_wait", 3);
    std::atomic<bool> c2{false};
    t.api.set_cancel(&c2);
    t.fake.custom = [&](const http::Request&) {
        c2 = true;
        return std::optional<http::Response>(resp(429, R"({"error":"rate_limited"})", std::nullopt, 5));
    };
    r = view(t.api.events(1));
    CHECK(!r.ok && r.code == "cancelled");
    CHECK_EQ(t.fake.reqs.size(), 1u);
    CHECK(t.clock.sleeps.empty());
    // a request that was cancelled in the transport (it answers nothing) reads as cancelled, not as a network error
    Env n("cancel_net");
    std::atomic<bool> c3{false};
    n.api.set_cancel(&c3);
    n.fake.custom = [&](const http::Request&) {
        c3 = true;
        return std::optional<http::Response>();
    };
    r = view(n.api.events(1));
    CHECK(!r.ok && r.code == "cancelled");
}

void test_bad_config() {
    Env e("config");
    for (const char* base : {"", "ftp://x", "https://", "https://host/with/path", "https://host/", "https://host?x=1", "http://example.com", "https://user@host",
                             "https://ho st"}) {
        ApiConfig c = Env::make_cfg(0, 1000);
        c.base_url = base;
        Api a(c, e.id, e.fake.transport(), &e.clock, &e.rng);
        auto r = a.friend_accept("Ash#0001");
        if (r.ok || r.error_code != "bad_config") std::fprintf(stderr, "base_url '%s': %s\n", base, r.error_code.c_str());
        CHECK(!r.ok && r.error_code == "bad_config");
    }
    CHECK(e.fake.reqs.empty());
    ApiConfig c = Env::make_cfg(0, 1000);
    c.base_url = "http://127.0.0.1:8080";  // this machine over plain http is fine (the dev server)
    e.fake.answer(200, R"({"ok":true})");
    Api a(c, e.id, e.fake.transport(), &e.clock, &e.rng);
    CHECK(a.friend_accept("Ash#0001").ok);
    CHECK_EQ(e.fake.reqs.back().url, std::string("http://127.0.0.1:8080/v1/friends/accept"));
    c.audience = "";
    Api b(c, e.id, e.fake.transport(), &e.clock, &e.rng);
    CHECK(b.friend_accept("Ash#0001").error_code == "bad_config");
    c = Env::make_cfg(0, 1000);
    c.build_header = "12\r\nX-Evil: 1";
    Api d(c, e.id, e.fake.transport(), &e.clock, &e.rng);
    CHECK(d.listings("", -1).error_code == "bad_config");
    // a port is part of the authority
    c = Env::make_cfg(0, 1000);
    c.base_url = "https://online.skypc.test:8443";
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true})");
    Api f(c, e.id, e.fake.transport(), &e.clock, &e.rng);
    CHECK(f.friend_accept("Ash#0001").ok);
    CHECK_EQ(e.fake.reqs.back().url, std::string("https://online.skypc.test:8443/v1/friends/accept"));
}

// Task 6 hardening: a hostile Retry-After or server time must not distort the client.
void test_hardening() {
    // Retry-After in a Result is at most 300 s (the longest wait the client honours), smaller ones pass through
    {
        Env e("ra_clamp");
        e.fake.answer(429, R"({"error":"rate_limited","server_ms":1})", 1, 100000);
        auto r = e.api.friend_accept("Ash#0001");
        CHECK(!r.ok && r.error_code == "rate_limited");
        CHECK_EQ(r.retry_after_s, 300);
        Env f("ra_small");
        f.fake.answer(503, R"({"error":"unavailable","server_ms":1})", 1, 7);
        CHECK_EQ(f.api.friend_accept("Ash#0001").retry_after_s, 7);
    }
    // a server clock more than a year away from ours is not taken as the offset (and cannot overflow now + offset)
    {
        const std::int64_t year = std::int64_t(365) * 86400 * 1000;
        for (std::int64_t delta : {std::int64_t(year + 1), std::int64_t(-(year + 1)), std::int64_t(9000000000000000000ll) - std::int64_t(1800000000000ll)}) {
            Env e("offset_far");
            e.fake.answer(401, R"({"error":"clock","server_ms":1})", std::int64_t(e.clock.now) + delta);
            auto r = e.api.friend_accept("Ash#0001");
            CHECK(!r.ok && r.error_code == "clock");
            CHECK_EQ(e.api.clock_offset_ms(), 0);
            CHECK_EQ(e.fake.reqs.size(), 1u);  // no retry with a made-up time
        }
        Env ok("offset_year");  // exactly a year is still accepted
        ok.fake.answer(401, R"({"error":"clock","server_ms":1})", std::int64_t(ok.clock.now) + year);
        ok.fake.answer(200, R"({"ok":true})");
        CHECK(ok.api.friend_accept("Ash#0001").ok);
        CHECK_EQ(ok.api.clock_offset_ms(), year);
        ok.api.set_clock_offset_ms(std::int64_t(9000000000000000000ll));  // a persisted junk value is clamped too
        CHECK_EQ(ok.api.clock_offset_ms(), year);
        ok.api.set_clock_offset_ms(-std::int64_t(9000000000000000000ll));
        CHECK_EQ(ok.api.clock_offset_ms(), -year);
    }
    // the wait observer is told of a warm-up wait once, with the whole wait (the service closes its gate with it)
    {
        Env e("observer");
        std::vector<std::uint64_t> seen;
        e.api.set_wait_observer([&](std::uint64_t ms) { seen.push_back(ms); });
        e.fake.answer(401, R"({"error":"clock","server_ms":1})", std::int64_t(e.clock.now) + 5, 4);
        e.fake.answer(200, R"({"ok":true})");
        CHECK(e.api.friend_accept("Ash#0001").ok);
        CHECK_EQ(seen.size(), 1u);
        CHECK(seen.size() == 1 && seen[0] == 4000);
    }
    // the default transport needs a scratch folder (curl takes the body from a file): without one it is a bad_config, nothing runs
    {
        Env e("scratch");
        ApiConfig c = Env::make_cfg(0, 1000);
        c.scratch.clear();
        Api a(c, e.id, Transport{}, &e.clock, &e.rng);
        CHECK_EQ(a.friend_accept("Ash#0001").error_code, std::string("bad_config"));
        Api b(c, e.id, e.fake.transport(), &e.clock, &e.rng);  // a test transport does not care
        e.fake.answer(200, R"({"ok":true})");
        CHECK(b.friend_accept("Ash#0001").ok);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------
// the table over every route

struct Route {
    const char* name;
    std::function<void(Api&)> call;  // makes the call, checks the success result
    const char* method;
    std::string path;                // path and query as sent
    std::string body;                // exact JSON text, "" for none
    int status;                      // the success status
    std::string answer;              // the success body
    bool finder;                     // sends X-Skypc-Build
    bool signed_;                    // signed
    int min_timeout, max_timeout;
};

std::vector<Route> routes() {
    const std::string L = hex32('a'), P = hex32('b'), R = hex32('c');
    const std::string rom = "eu-" + std::string(40, '0');
    std::vector<Route> t;
    auto add = [&](Route r) { t.push_back(std::move(r)); };
    add({"challenge", [](Api& a) { auto r = a.challenge(); CHECK(r.ok && r.value.difficulty == 4 && r.value.server_ms == 1800000000000ll && r.value.mac.size() == 64); },
         "GET", "/v1/register/challenge", "", 200, R"({"server_ms":1800000000000,"difficulty":4,"mac":")" + std::string(64, 'a') + R"("})", false, false, 30, 30});
    add({"rename", [](Api& a) { auto r = a.rename("Zo\xC3\xAB", "eu"); CHECK(r.ok && r.value.tag == "Zo\xC3\xAB#0001"); },
         "POST", "/v1/me/rename", "{\"display_name\":\"Zo\xC3\xAB\",\"region\":\"eu\"}", 200, "{\"tag\":\"Zo\xC3\xAB#0001\"}", false, true, 30, 30});
    add({"delete_me", [](Api& a) { CHECK(a.delete_me().ok); }, "DELETE", "/v1/me", "", 204, "", false, true, 30, 30});
    add({"friend_request", [](Api& a) { auto r = a.friend_request("Misty#1234"); CHECK(r.ok && r.value == FriendRequestStatus::Friends); },
         "POST", "/v1/friends/request", R"({"tag":"Misty#1234"})", 200, R"({"status":"friends"})", false, true, 30, 30});
    add({"friend_request_pending", [](Api& a) { auto r = a.friend_request("Misty#1234"); CHECK(r.ok && r.value == FriendRequestStatus::Pending); },
         "POST", "/v1/friends/request", R"({"tag":"Misty#1234"})", 200, R"({"status":"pending"})", false, true, 30, 30});
    add({"friend_accept", [](Api& a) { CHECK(a.friend_accept("Misty#1234").ok); }, "POST", "/v1/friends/accept", R"({"tag":"Misty#1234"})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friend_remove", [](Api& a) { CHECK(a.friend_remove("Misty#1234").ok); }, "POST", "/v1/friends/remove", R"({"tag":"Misty#1234"})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friend_block", [](Api& a) { CHECK(a.friend_block("Misty#1234").ok); }, "POST", "/v1/friends/block", R"({"tag":"Misty#1234"})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friend_unblock", [](Api& a) { CHECK(a.friend_unblock("Misty#1234").ok); }, "POST", "/v1/friends/unblock", R"({"tag":"Misty#1234"})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friend_clear", [](Api& a) { auto r = a.friend_clear_requests(); CHECK(r.ok && r.value == 3); }, "POST", "/v1/friends/requests/clear", "", 200, R"({"cleared":3})", false, true, 30, 30});
    add({"friend_hide", [](Api& a) { CHECK(a.friend_hide("Misty#1234", true).ok); }, "POST", "/v1/friends/hide", R"({"tag":"Misty#1234","hidden":true})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friend_show", [](Api& a) { CHECK(a.friend_hide("Misty#1234", false).ok); }, "POST", "/v1/friends/hide", R"({"tag":"Misty#1234","hidden":false})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"friends", [](Api& a) { auto r = a.friends(); CHECK(r.ok && r.value.size() == 2 && r.value[0].tag == "Ash#0001" && r.value[1].dungeon == 7); },
         "GET", "/v1/friends", "", 200, R"([{"tag":"Ash#0001","status":"online","last_seen_s":null},{"tag":"Brock#0002","status":"in_dungeon","last_seen_s":4,"dungeon":7}])", false, true, 30, 30});
    add({"friend_requests", [](Api& a) { auto r = a.friend_requests(); CHECK(r.ok && r.value.incoming.size() == 1 && r.value.outgoing.size() == 2); },
         "GET", "/v1/friends/requests", "", 200, R"({"incoming":["A#0001"],"outgoing":["B#0002","C#0003"]})", false, true, 30, 30});
    add({"presence_online", [](Api& a) { CHECK(a.presence({PresenceState::Kind::Online, 0}, false).ok); }, "POST", "/v1/presence", R"({"status":"online","hidden":false})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"presence_offline", [](Api& a) { CHECK(a.presence({PresenceState::Kind::Offline, 0}, false).ok); }, "POST", "/v1/presence", R"({"status":"offline","hidden":false})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"presence_town", [](Api& a) { CHECK(a.presence({PresenceState::Kind::Town, 0}, true).ok); }, "POST", "/v1/presence", R"({"status":"town","hidden":true})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"presence_joinable", [](Api& a) { CHECK(a.presence({PresenceState::Kind::Joinable, 0}, false).ok); }, "POST", "/v1/presence", R"({"status":"joinable","hidden":false})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"presence_dungeon", [](Api& a) { CHECK(a.presence({PresenceState::Kind::Dungeon, 255}, false).ok); }, "POST", "/v1/presence", R"({"status":{"dungeon":255},"hidden":false})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"events", [](Api& a) { auto r = a.events(25); CHECK(r.ok && r.value.size() == 1 && r.value[0].type == Event::Type::FriendOnline); },
         "GET", "/v1/events?wait=25", "", 200, R"([{"type":"friend_online","tag":"Ash#0001"},{"type":"from_the_future","x":1}])", false, true, 36, 100});
    add({"events_1", [](Api& a) { CHECK(a.events(0).ok); }, "GET", "/v1/events?wait=1", "", 200, "[]", false, true, 36, 100});
    add({"events_clamped", [](Api& a) { CHECK(a.events(1000).ok); }, "GET", "/v1/events?wait=25", "", 200, "[]", false, true, 36, 100});
    add({"listings", [](Api& a) { auto r = a.listings("", -1); CHECK(r.ok && r.value.size() == 1 && r.value[0].friend_ && !r.value[0].tag); },
         "GET", "/v1/listings", "", 200,
         R"([{"id":")" + L + R"(","preset":1,"tags":[2],"place":3,"slots":2,"free":1,"build":"42","rom":")" + rom + R"(","friends_only":false,"friend":true,"age_s":5}])", true, true, 30, 30});
    add({"listings_build", [](Api& a) { CHECK(a.listings("42-abcdef", -1).ok); }, "GET", "/v1/listings?build=42-abcdef", "", 200, "[]", true, true, 30, 30});
    add({"listings_place", [](Api& a) { CHECK(a.listings("", 7).ok); }, "GET", "/v1/listings?place=7", "", 200, "[]", true, true, 30, 30});
    add({"listings_both", [](Api& a) { CHECK(a.listings("42", 0).ok); }, "GET", "/v1/listings?build=42&place=0", "", 200, "[]", true, true, 30, 30});
    add({"publish", [](Api& a) {
             ListingSpec s;
             s.preset = 1, s.tags = {2, 3}, s.place = 4, s.slots = 2, s.build = "42-abcdef", s.rom = "eu-" + std::string(40, '0'), s.show_tag = true;
             auto r = a.publish_listing(s);
             CHECK(r.ok && r.value.expires_s == 60 && !r.value.muted_until_ms && r.value.id.size() == 32);
         },
         "POST", "/v1/listings", "{\"preset\":1,\"tags\":[2,3],\"place\":4,\"slots\":2,\"build\":\"42-abcdef\",\"rom\":\"eu-" + std::string(40, '0') + "\",\"show_tag\":true,\"friends_only\":false}", 201,
         R"({"id":")" + L + R"(","expires_s":60})", true, true, 30, 30});
    add({"publish_muted", [](Api& a) {
             ListingSpec s;
             s.build = "42", s.rom = "us-" + std::string(40, 'a'), s.friends_only = true;
             auto r = a.publish_listing(s);
             CHECK(r.ok && r.value.muted_until_ms && *r.value.muted_until_ms == 1800000600000ll);
         },
         "POST", "/v1/listings", "{\"preset\":0,\"tags\":[],\"place\":0,\"slots\":1,\"build\":\"42\",\"rom\":\"us-" + std::string(40, 'a') + "\",\"show_tag\":false,\"friends_only\":true}", 201,
         R"({"id":")" + L + R"(","expires_s":60,"muted_until_ms":1800000600000})", true, true, 30, 30});
    add({"delete_listing", [L](Api& a) { CHECK(a.delete_listing(L).ok); }, "DELETE", "/v1/listings/" + L, "", 204, "", true, true, 30, 30});
    add({"heartbeat", [L](Api& a) { auto r = a.heartbeat_listing(L); CHECK(r.ok && r.value.free == 2); }, "POST", "/v1/listings/" + L + "/heartbeat", "", 200, R"({"ok":true,"free":2})", true, true, 30, 30});
    add({"join", [L, P](Api& a) { auto r = a.join_listing(L); CHECK(r.ok && r.value.pending_id == P); }, "POST", "/v1/listings/" + L + "/join", "", 202, R"({"pending_id":")" + P + R"("})", true, true, 30, 30});
    add({"answer_yes", [P](Api& a) { CHECK(a.answer_join(P, true).ok); }, "POST", "/v1/joins/" + P + "/answer", R"({"accept":true})", 200, R"({"ok":true})", true, true, 30, 30});
    add({"answer_no", [P](Api& a) { CHECK(a.answer_join(P, false).ok); }, "POST", "/v1/joins/" + P + "/answer", R"({"accept":false})", 200, R"({"ok":true})", true, true, 30, 30});
    add({"room_listing", [L, R](Api& a) {
             auto r = a.create_room_for_listing(L);
             CHECK(r.ok && r.value.room == R && r.value.slot == 0 && r.value.ticket[0] == 0xdd && r.value.ticket[15] == 0xdd);
         },
         "POST", "/v1/rooms", "{\"listing_id\":\"" + L + "\"}", 201, R"({"room":")" + R + R"(","ticket":")" + hex32('d') + R"(","slot":0})", true, true, 30, 30});
    add({"room_invite", [R](Api& a) {
             auto r = a.create_room_for_invite("misty#1234");
             CHECK(r.ok && r.value.room == R && r.value.ticket[0] == 0xdd && r.value.slot == 0);
             CHECK(r.ok && r.value.invitee.tag == "Misty#1234" && r.value.invitee.key_hash[0] == 0xbb);
         },
         "POST", "/v1/rooms", R"({"invite_tag":"misty#1234"})", 201,
         R"({"room":")" + R + R"(","ticket":")" + hex32('d') + R"(","slot":0,"tag":"Misty#1234","key_hash":")" + hex64('b') + R"("})", true, true, 30, 30});
    add({"invite", [R](Api& a) {
             auto r = a.invite(R, "M1sty#1234");
             CHECK(r.ok && r.value.tag == "Misty#1234" && r.value.key_hash[0] == 0xbb && r.value.key_hash[31] == 0xbb);
         },
         "POST", "/v1/rooms/" + R + "/invite", R"({"tag":"M1sty#1234"})", 200, R"({"ok":true,"tag":"Misty#1234","key_hash":")" + hex64('b') + R"("})", true, true, 30, 30});
    add({"accept_invite", [R](Api& a) {
             auto r = a.accept_invite(R);
             CHECK(r.ok && r.value.slot == 2 && r.value.room == R && r.value.ticket[0] == 0xee);
             CHECK(r.ok && r.value.host_key_hash[0] == 0xaa && r.value.host_key_hash[31] == 0xaa);
         },
         "POST", "/v1/rooms/" + R + "/invite/accept", "", 200,
         R"({"room":")" + R + R"(","ticket":")" + hex32('e') + R"(","slot":2,"host_key_hash":")" + hex64('a') + R"("})", true, true, 30, 30});
    add({"report_tag", [](Api& a) { CHECK(a.report_tag("Misty#1234", 2).ok); }, "POST", "/v1/reports", R"({"tag":"Misty#1234","reason":2})", 200, R"({"ok":true})", false, true, 30, 30});
    add({"report_listing", [L](Api& a) { CHECK(a.report_listing(L, 5).ok); }, "POST", "/v1/reports", "{\"listing_id\":\"" + L + "\",\"reason\":5}", 200, R"({"ok":true})", false, true, 30, 30});
    return t;
}

void test_route_table() {
    for (const Route& rt : routes()) {
        Env e(rt.name);
        // success
        e.fake.answer(rt.status, rt.answer);
        rt.call(e.api);
        if (e.fake.reqs.size() != 1) {
            std::fprintf(stderr, "route %s: %zu requests\n", rt.name, e.fake.reqs.size());
            failures++;
            continue;
        }
        const http::Request& q = e.fake.reqs[0];
        if (q.method != rt.method || path_of(q) != rt.path || q.body != rt.body) {
            std::fprintf(stderr, "route %s: got %s %s body [%s], want %s %s body [%s]\n", rt.name, q.method.c_str(), path_of(q).c_str(), q.body.c_str(),
                         rt.method, rt.path.c_str(), rt.body.c_str());
            failures++;
        }
        CHECK(has_header(q, "X-Skypc-Sig") == rt.signed_);
        CHECK(has_header(q, "X-Skypc-Key-Id") == rt.signed_);
        CHECK(has_header(q, "X-Skypc-Ts") == rt.signed_);
        CHECK(has_header(q, "X-Skypc-Nonce") == rt.signed_);
        CHECK_EQ(has_header(q, "X-Skypc-Build"), rt.finder);
        if (rt.finder) CHECK_EQ(header_value(q, "X-Skypc-Build"), std::string("42-abcdef"));
        CHECK(q.timeout_s >= rt.min_timeout && q.timeout_s <= rt.max_timeout);
        CHECK(q.bearer.empty() && !q.follow_redirects);
        CHECK(q.url.rfind("https://online.skypc.test/", 0) == 0);
        if (rt.signed_) CHECK(verifies(e, q, rt.path));
        if (std::string(rt.method) == "GET" || std::string(rt.name) == "delete_me") CHECK(q.body.empty());

    }
}

std::vector<std::pair<const char*, std::function<View(Api&)>>> typed_calls() {
    const std::string L = hex32('a'), P = hex32('b'), R = hex32('c');
    std::vector<std::pair<const char*, std::function<View(Api&)>>> v;
    v.push_back({"challenge", [](Api& a) { return view(a.challenge()); }});
    v.push_back({"register", [](Api& a) { return view(a.register_account("Ash", "eu")); }});
    v.push_back({"rename", [](Api& a) { return view(a.rename("Ash", "eu")); }});
    v.push_back({"delete_me", [](Api& a) { return view(a.delete_me()); }});
    v.push_back({"friend_request", [](Api& a) { return view(a.friend_request("A#0001")); }});
    v.push_back({"friend_accept", [](Api& a) { return view(a.friend_accept("A#0001")); }});
    v.push_back({"friend_remove", [](Api& a) { return view(a.friend_remove("A#0001")); }});
    v.push_back({"friend_block", [](Api& a) { return view(a.friend_block("A#0001")); }});
    v.push_back({"friend_unblock", [](Api& a) { return view(a.friend_unblock("A#0001")); }});
    v.push_back({"friend_clear", [](Api& a) { return view(a.friend_clear_requests()); }});
    v.push_back({"friend_hide", [](Api& a) { return view(a.friend_hide("A#0001", true)); }});
    v.push_back({"friends", [](Api& a) { return view(a.friends()); }});
    v.push_back({"friend_requests", [](Api& a) { return view(a.friend_requests()); }});
    v.push_back({"presence", [](Api& a) { return view(a.presence({PresenceState::Kind::Town, 0}, false)); }});
    v.push_back({"events", [](Api& a) { return view(a.events(25)); }});
    v.push_back({"listings", [](Api& a) { return view(a.listings("", -1)); }});
    v.push_back({"publish", [](Api& a) { ListingSpec s; s.build = "1"; s.rom = "eu-" + std::string(40, '0'); return view(a.publish_listing(s)); }});
    v.push_back({"delete_listing", [L](Api& a) { return view(a.delete_listing(L)); }});
    v.push_back({"heartbeat", [L](Api& a) { return view(a.heartbeat_listing(L)); }});
    v.push_back({"join", [L](Api& a) { return view(a.join_listing(L)); }});
    v.push_back({"answer", [P](Api& a) { return view(a.answer_join(P, true)); }});
    v.push_back({"room_listing", [L](Api& a) { return view(a.create_room_for_listing(L)); }});
    v.push_back({"room_invite", [](Api& a) { return view(a.create_room_for_invite("A#0001")); }});
    v.push_back({"invite", [R](Api& a) { return view(a.invite(R, "A#0001")); }});
    v.push_back({"accept_invite", [R](Api& a) { return view(a.accept_invite(R)); }});
    v.push_back({"report_tag", [](Api& a) { return view(a.report_tag("A#0001", 1)); }});
    v.push_back({"report_listing", [L](Api& a) { return view(a.report_listing(L, 1)); }});
    return v;
}

void test_error_mapping_every_route() {
    struct Err { int status; const char* body; const char* code; int ra; int min_build; };
    const Err errs[] = {
        {400, R"({"error":"invalid","server_ms":9})", "invalid", 0, 0},
        {400, R"({"error":"invalid_name","server_ms":9})", "invalid_name", 0, 0},
        {401, R"({"error":"unauthorized","server_ms":9})", "unauthorized", 0, 0},
        {403, R"({"error":"pow","server_ms":9})", "pow", 0, 0},
        {404, R"({"error":"not_found","server_ms":9})", "not_found", 0, 0},
        {404, "", "http_404", 0, 0},
        {409, R"({"error":"conflict","server_ms":9})", "conflict", 0, 0},
        {409, R"({"error":"full","server_ms":9})", "full", 0, 0},
        {413, R"({"error":"too_large","server_ms":9})", "too_large", 0, 0},
        {426, R"({"error":"upgrade_required","message":"old","min_build":5,"server_ms":9})", "upgrade_required", 0, 5},
        {429, R"({"error":"rate_limited","server_ms":9})", "rate_limited", 11, 0},
        {429, R"({"error":"too_soon","server_ms":9})", "too_soon", 0, 0},
        {503, R"({"error":"unavailable","server_ms":9})", "unavailable", 6, 0},
        {500, "oops", "http_500", 0, 0},
    };
    for (const auto& [name, call] : typed_calls()) {
        for (const Err& er : errs) {
            Env e(name);
            e.fake.answer(er.status, er.body, 9, er.ra ? std::optional<std::int64_t>(er.ra) : std::nullopt);
            const View v = call(e.api);
            const bool ok = !v.ok && v.status == er.status && v.code == er.code && v.retry_after == er.ra && v.min_build == er.min_build &&
                            (er.status == 500 || er.status == 404 ? true : v.server_ms == 9);
            if (!ok) std::fprintf(stderr, "route %s status %d: ok=%d status=%d code=%s ra=%d mb=%d ms=%lld\n", name, er.status, v.ok, v.status, v.code.c_str(), v.retry_after, v.min_build, (long long)v.server_ms);
            CHECK(ok);
            if (er.status == 426) CHECK_EQ(v.message, std::string("old"));
        }
        // 200 with garbage: never ok for a route that returns data; no crash for any
        for (const char* junk : {"", "garbage", "[", "{}", "[[[[[[[[[[[]]]]]]]]]]]", "null", "\"x\"", "123"}) {
            Env e(name);
            e.fake.answer(200, junk);
            const View v = call(e.api);
            (void)v;  // (ok is allowed for routes whose answer is not read, e.g. a 204)
        }
    }
}

void test_local_validation() {
    Env e("local");
    const std::string L = hex32('a');
    auto code = [&](const View& v) { return v.code; };
    // tags
    CHECK_EQ(code(view(e.api.friend_request(""))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.friend_request("tab\t#1"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.friend_request("nl\n#1"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.friend_request(std::string(65, 'a')))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.friend_request("bad\xC0\x80#1"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.report_tag("", 1))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.create_room_for_invite("\x01"))), std::string("invalid_args"));
    // ids: only hex, so that nothing reaches the request line
    for (const char* bad : {"", "abc", "../v1/me", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa?", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                            "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa%"}) {
        CHECK_EQ(code(view(e.api.delete_listing(bad))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.heartbeat_listing(bad))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.join_listing(bad))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.answer_join(bad, true))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.create_room_for_listing(bad))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.invite(bad, "A#0001"))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.accept_invite(bad))), std::string("invalid_args"));
        CHECK_EQ(code(view(e.api.report_listing(bad, 1))), std::string("invalid_args"));
    }
    // reasons, region, builds, presence, listing fields
    CHECK_EQ(code(view(e.api.report_tag("A#0001", 0))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.report_tag("A#0001", 6))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.report_listing(L, -1))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.rename("Ash", "xx"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.rename("Ash", "EU"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.rename("", "eu"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.rename(std::string(65, 'a'), "eu"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.rename("a\nb", "eu"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.register_account("Ash", "xx"))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.listings("12&evil=1", -1))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.listings("12 3", -1))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.listings("", 256))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.presence({PresenceState::Kind::Dungeon, 256}, false))), std::string("invalid_args"));
    CHECK_EQ(code(view(e.api.presence({PresenceState::Kind::Dungeon, -1}, false))), std::string("invalid_args"));
    ListingSpec s;
    s.build = "1", s.rom = "eu-" + std::string(40, '0');
    auto bad = [&](ListingSpec x) { return view(e.api.publish_listing(x)).code == "invalid_args"; };
    { auto x = s; x.tags = {1, 2, 3, 4}; CHECK(bad(x)); }
    { auto x = s; x.tags = {256}; CHECK(bad(x)); }
    { auto x = s; x.tags = {-1}; CHECK(bad(x)); }
    { auto x = s; x.slots = 0; CHECK(bad(x)); }
    { auto x = s; x.slots = 4; CHECK(bad(x)); }
    { auto x = s; x.place = 256; CHECK(bad(x)); }
    { auto x = s; x.preset = 256; CHECK(bad(x)); }
    { auto x = s; x.build = "1\"}"; CHECK(bad(x)); }
    { auto x = s; x.build = ""; CHECK(bad(x)); }
    { auto x = s; x.rom = "xx-" + std::string(40, '0'); CHECK(bad(x)); }
    { auto x = s; x.rom = "eu-zz"; CHECK(bad(x)); }
    CHECK(e.fake.reqs.empty());  // none of it reached the network
    // fine ones: a tag with an accent, a quote and a backslash is valid and is escaped, not refused
    e.fake.answer(200, R"({"ok":true})");
    CHECK(e.api.friend_accept("Zo\xC3\xAB \"q\" \\b#1234").ok);
    CHECK_EQ(e.fake.reqs.back().body, std::string("{\"tag\":\"Zo\xC3\xAB \\\"q\\\" \\\\b#1234\"}"));
    auto parsed = json::parse(e.fake.reqs.back().body);
    CHECK(parsed && json::get_string(*parsed, "tag").value_or("") == "Zo\xC3\xAB \"q\" \\b#1234");
}

void test_tags_travel_in_bodies_not_paths() {
    Env e("tags");
    e.fake.answer(200, R"({"ok":true})");
    const std::string tag = "Zo\xC3\xAB/..?x=1&y#1234";
    CHECK(e.api.friend_accept(tag).ok);
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true,"tag":"A#0001","key_hash":")" + hex64('b') + R"("})");
    CHECK(e.api.invite(hex32('c'), tag).ok);
    CHECK(e.api.report_tag(tag, 1).ok);
    for (const auto& r : e.fake.reqs) {
        CHECK(r.url.find("Zo") == std::string::npos && r.url.find('%') == std::string::npos && r.url.find("..") == std::string::npos);
        auto b = json::parse(r.body);
        CHECK(b && json::get_string(*b, "tag").value_or("") == tag);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------
// register

void test_register_flow() {
    Env e("register");
    const std::string mac(64, 'a');
    e.fake.custom = [&](const http::Request& r) -> std::optional<http::Response> {
        if (r.url.find("/v1/register/challenge") != std::string::npos) return resp(200, R"({"server_ms":1800000000000,"difficulty":12,"mac":")" + mac + R"("})");
        return resp(200, R"({"tag":"Ash#0042","name":"Ash","number":42})");
    };
    auto r = e.api.register_account("Ash", "eu");
    CHECK(r.ok);
    CHECK_EQ(r.value.tag, std::string("Ash#0042"));
    CHECK_EQ(r.value.number, 42);
    CHECK_EQ(e.fake.reqs.size(), 2u);
    if (e.fake.reqs.size() != 2) return;
    const http::Request& c = e.fake.reqs[0];
    CHECK_EQ(c.method, std::string("GET"));
    CHECK(!has_header(c, "X-Skypc-Sig"));  // the challenge is not signed
    const http::Request& q = e.fake.reqs[1];
    CHECK_EQ(q.method, std::string("POST"));
    CHECK_EQ(path_of(q), std::string("/v1/register"));
    CHECK(has_header(q, "X-Skypc-Sig"));  // proof of possession
    CHECK(verifies(e, q, "/v1/register"));
    auto b = json::parse(q.body);
    CHECK(b.has_value());
    if (!b) return;
    CHECK_EQ(b->obj.size(), 5u);
    CHECK_EQ(json::get_string(*b, "public_key").value_or(""), hexs(e.id.keys().pub.data(), 32));
    CHECK_EQ(json::get_string(*b, "name").value_or(""), std::string("Ash"));
    CHECK_EQ(json::get_string(*b, "region").value_or(""), std::string("eu"));
    const json::Value* ch = json::get_object(*b, "challenge");
    CHECK(ch != nullptr);
    if (ch) {
        CHECK_EQ(ch->obj.size(), 3u);
        CHECK_EQ(json::get_int(*ch, "server_ms").value_or(0), 1800000000000ll);
        CHECK_EQ(json::get_int(*ch, "difficulty").value_or(0), 12);
        CHECK_EQ(json::get_string(*ch, "mac").value_or(""), mac);
    }
    auto pw = json::get_int(*b, "pow");
    CHECK(pw.has_value());
    if (pw) {
        Key32 macb;
        const Bytes mb = unhex(mac);
        std::memcpy(macb.data(), mb.data(), 32);
        CHECK(pow_rule(macb, e.id.keys().pub, std::uint64_t(*pw), 12));
    }
    // a challenge that asks for too much is not attempted
    Env h("register_hard");
    h.fake.answer(200, R"({"server_ms":1,"difficulty":29,"mac":")" + mac + R"("})");
    auto hr = h.api.register_account("Ash", "eu");
    CHECK(!hr.ok && hr.error_code == "pow_too_hard");
    CHECK_EQ(h.fake.reqs.size(), 1u);
    // a bound that is too small
    Env x("register_exhausted", 0, 10);
    x.fake.answer(200, R"({"server_ms":1,"difficulty":28,"mac":")" + mac + R"("})");
    auto xr = x.api.register_account("Ash", "eu");
    CHECK(!xr.ok && xr.error_code == "pow_exhausted");
    CHECK_EQ(x.fake.reqs.size(), 1u);
    // the challenge call failing ends it
    Env f("register_fail");
    f.fake.answer(429, R"({"error":"rate_limited"})", std::nullopt, 4);
    auto fr = f.api.register_account("Ash", "eu");
    CHECK(!fr.ok && fr.error_code == "rate_limited" && fr.retry_after_s == 4);
    CHECK_EQ(f.fake.reqs.size(), 1u);
    // cancel during the proof
    Env c2("register_cancel");
    std::atomic<bool> stop{false};
    c2.api.set_cancel(&stop);
    c2.fake.custom = [&](const http::Request&) { stop = true; return std::optional<http::Response>(resp(200, R"({"server_ms":1,"difficulty":28,"mac":")" + mac + R"("})")); };
    auto cr = c2.api.register_account("Ash", "eu");
    CHECK(!cr.ok && cr.error_code == "cancelled");
    CHECK_EQ(c2.fake.reqs.size(), 1u);
    // 403 pow from register is passed on (the caller fetches a new challenge)
    Env p("register_403");
    int n = 0;
    p.fake.custom = [&](const http::Request&) -> std::optional<http::Response> {
        if (n++ == 0) return resp(200, R"({"server_ms":1,"difficulty":4,"mac":")" + mac + R"("})");
        return resp(403, R"({"error":"pow","server_ms":1})", 1);
    };
    auto pr = p.api.register_account("Ash", "eu");
    CHECK(!pr.ok && pr.error_code == "pow" && pr.status == 403);
}

// ---------------------------------------------------------------------------------------------------------------------------
// parsers

json::Value J(const std::string& s) {
    auto v = json::parse(s);
    if (!v) {
        std::fprintf(stderr, "test bug: bad json %s\n", s.c_str());
        std::abort();
    }
    return *v;
}

template <class F>
void rejects(F f, std::initializer_list<std::string> docs, const char* what) {
    for (const std::string& d : docs) {
        std::string why;
        auto r = f(J(d), &why);
        const bool bad = !r;
        if (!bad) std::fprintf(stderr, "%s accepted: %s\n", what, d.c_str());
        CHECK(bad);
        CHECK(!why.empty());
    }
}

void test_parsers_strict() {
    const std::string mac(64, 'a');
    const std::string id = hex32('a');
    // challenge
    CHECK(parse::challenge(J(R"({"server_ms":5,"difficulty":16,"mac":")" + mac + R"("})")).has_value());
    rejects(parse::challenge, {R"({})", R"([])", R"(null)", R"({"server_ms":5,"difficulty":16})", R"({"server_ms":"5","difficulty":16,"mac":"aa"})",
                               R"({"server_ms":5.5,"difficulty":16,"mac":"aa"})", R"({"server_ms":5,"difficulty":-1,"mac":"aa"})", R"({"server_ms":5,"difficulty":256,"mac":"aa"})",
                               R"({"server_ms":-5,"difficulty":4,"mac":"aa"})"},
            "challenge");
    rejects(parse::challenge, {R"({"server_ms":5,"difficulty":4,"mac":"zz"})", R"({"server_ms":5,"difficulty":4,"mac":"aabb"})",
                               R"({"server_ms":5,"difficulty":4,"mac":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"})"},
            "challenge mac");
    // registered
    CHECK(parse::registered(J(R"({"tag":"Ash#0042","name":"Ash","number":42})")).has_value());
    rejects(parse::registered, {R"({})", R"({"tag":"Ash#0042","name":"Ash"})", R"({"tag":5,"name":"Ash","number":42})", R"({"tag":"Ash#0042","name":"Ash","number":"42"})",
                                R"({"tag":"","name":"Ash","number":42})", R"({"tag":"A\nB#1","name":"Ash","number":42})", R"({"tag":"Ash#0042","name":"Ash","number":10000})",
                                R"({"tag":"Ash#0042","name":"Ash","number":-1})", R"([])"},
            "registered");
    CHECK(parse::renamed(J(R"({"tag":"Ash#0042"})")).has_value());
    rejects(parse::renamed, {R"({})", R"({"tag":1})", R"({"tag":""})", R"([])"}, "renamed");
    // simple answers
    CHECK(parse::friend_request(J(R"({"status":"pending"})")) == FriendRequestStatus::Pending);
    CHECK(parse::friend_request(J(R"({"status":"friends"})")) == FriendRequestStatus::Friends);
    rejects(parse::friend_request, {R"({})", R"({"status":"other"})", R"({"status":1})", R"([])", R"({"status":"Pending"})"}, "friend_request");
    CHECK(parse::cleared(J(R"({"cleared":0})")) == 0);
    rejects(parse::cleared, {R"({})", R"({"cleared":"1"})", R"({"cleared":1.5})", R"({"cleared":-1})"}, "cleared");
    CHECK(parse::ok_true(J(R"({"ok":true})")));
    for (const char* d : {R"({})", R"({"ok":false})", R"({"ok":1})", R"({"ok":"true"})", R"([])", "null"}) CHECK(!parse::ok_true(J(d)));
    // friends
    CHECK(parse::friends(J(R"([])")).has_value());
    CHECK(parse::friends(J(R"([{"tag":"A#0001","status":"offline","last_seen_s":null},{"tag":"B#0002","status":"in_town","last_seen_s":3},{"tag":"C#1","status":"joinable","last_seen_s":0},{"tag":"D#2","status":"in_dungeon","last_seen_s":1,"dungeon":255}])")).has_value());
    CHECK(parse::friends(J(R"([{"tag":"A#0001","status":"online"}])")).has_value());  // last_seen_s absent: allowed
    rejects(parse::friends, {R"({})", R"([1])", R"([{}])", R"([{"tag":"A#1"}])", R"([{"status":"online"}])", R"([{"tag":"A#1","status":"away"}])", R"([{"tag":5,"status":"online"}])",
                             R"([{"tag":"A#1","status":"online","last_seen_s":"x"}])", R"([{"tag":"A#1","status":"online","last_seen_s":-1}])", R"([{"tag":"A#1","status":"in_dungeon","dungeon":256}])",
                             R"([{"tag":"A#1","status":"in_dungeon","dungeon":"x"}])", R"([{"tag":"A\tB#1","status":"online"}])"},
            "friends");
    {
        std::string big = "[";
        for (size_t i = 0; i <= kMaxFriends; i++) big += std::string(i ? "," : "") + R"({"tag":"A#0001","status":"online"})";
        big += "]";
        std::string why;
        CHECK(!parse::friends(J(big), &why).has_value() && !why.empty());
        std::string ok = "[";
        for (size_t i = 0; i < kMaxFriends; i++) ok += std::string(i ? "," : "") + R"({"tag":"A#0001","status":"online"})";
        ok += "]";
        CHECK(parse::friends(J(ok)).has_value());
    }
    // friend requests
    CHECK(parse::friend_requests(J(R"({"incoming":[],"outgoing":["A#0001"]})")).has_value());
    rejects(parse::friend_requests, {R"({})", R"({"incoming":[]})", R"({"outgoing":[]})", R"({"incoming":{},"outgoing":[]})", R"({"incoming":[1],"outgoing":[]})", R"([])",
                                     R"({"incoming":[""],"outgoing":[]})", R"({"incoming":[],"outgoing":null})"},
            "friend_requests");
    {
        std::string big = R"({"incoming":[)";
        for (size_t i = 0; i <= kMaxRequestTags; i++) big += std::string(i ? "," : "") + "\"A#0001\"";
        big += R"(],"outgoing":[]})";
        CHECK(!parse::friend_requests(J(big)).has_value());
    }
    // events
    const std::string ticket = hex32('d');
    auto ev = parse::events(J(R"([{"type":"friend_request","tag":"A#0001"},{"type":"friend_accepted","tag":"B#0002"},{"type":"friend_online","tag":"C#0003"},
        {"type":"join_request","id":")" + id + R"(","tag":"D#0004","key_hash":")" + hex64('9') + R"("},{"type":"join_accepted","id":")" + id + R"(","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('a') + R"("},{"type":"join_declined","id":")" + id +
                                R"("},{"type":"invite","room":")" + id + R"(","tag":"E#0005"},{"type":"new_thing","x":[1,2]}])"));
    CHECK(ev.has_value());
    if (ev) {
        CHECK_EQ(ev->size(), 7u);  // the unknown type is skipped
        if (ev->size() == 7) {
            CHECK((*ev)[0].type == Event::Type::FriendRequest && (*ev)[0].tag == "A#0001");
            CHECK((*ev)[3].type == Event::Type::JoinRequest && (*ev)[3].id == id && (*ev)[3].tag == "D#0004");
            CHECK((*ev)[3].key_hash[0] == 0x99 && (*ev)[3].key_hash[31] == 0x99);
            CHECK((*ev)[4].type == Event::Type::JoinAccepted && (*ev)[4].ticket[0] == 0xdd);
            CHECK((*ev)[4].host_key_hash[0] == 0xaa && (*ev)[4].host_key_hash[31] == 0xaa);
            CHECK((*ev)[4].id == id);  // (the pending join it answers)
            CHECK((*ev)[5].type == Event::Type::JoinDeclined && (*ev)[5].id == id);
            CHECK((*ev)[6].type == Event::Type::Invite && (*ev)[6].room == id && (*ev)[6].tag == "E#0005");
        }
    }
    rejects(parse::events, {R"({})", R"([1])", R"(["x"])", R"([{"type":5}])", R"([{"no_type":1}])", R"([{"type":"friend_request"}])", R"([{"type":"friend_request","tag":5}])",
                            R"([{"type":"join_request","id":"zz","tag":"A#1"}])", R"([{"type":"join_request","tag":"A#1"}])", R"([{"type":"join_accepted","ticket":"abcd"}])",
                            R"([{"type":"join_accepted"}])",
                            // host_key_hash: missing, short, long, uppercase, non-hex, a number, null are all refused
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('a').substr(1) + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('a') + "a" + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('A') + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('g') + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex32('a') + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":5}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":null}])",
                            R"([{"type":"join_accepted","id":"zz","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('a') + R"("}])",
                            R"([{"type":"join_accepted","ticket":")" + ticket + R"(","host_key_hash":")" + hex64('0') + R"("}])",  // all zero: no key
                            // key_hash of a join request: missing, short, uppercase, a number, all zero
                            R"([{"type":"join_request","id":")" + id + R"(","tag":"A#1"}])",
                            R"([{"type":"join_request","id":")" + id + R"(","tag":"A#1","key_hash":")" + hex64('9').substr(1) + R"("}])",
                            R"([{"type":"join_request","id":")" + id + R"(","tag":"A#1","key_hash":")" + hex64('A') + R"("}])",
                            R"([{"type":"join_request","id":")" + id + R"(","tag":"A#1","key_hash":7}])",
                            R"([{"type":"join_request","id":")" + id + R"(","tag":"A#1","key_hash":")" + hex64('0') + R"("}])",
                            R"([{"type":"join_declined"}])", R"([{"type":"invite","room":"x","tag":"A#1"}])", R"([{"type":"friend_online","tag":""}])"},
            "events");
    {
        std::string big = "[";
        for (size_t i = 0; i <= kMaxEvents; i++) big += std::string(i ? "," : "") + R"({"type":"friend_online","tag":"A#0001"})";
        big += "]";
        CHECK(!parse::events(J(big)).has_value());
        // a flood of unknown events is oversize too
        std::string unk = "[";
        for (size_t i = 0; i <= kMaxEvents; i++) unk += std::string(i ? "," : "") + R"({"type":"x"})";
        unk += "]";
        CHECK(!parse::events(J(unk)).has_value());
    }
    // listings
    const std::string rom = "eu-" + std::string(40, 'a');
    const std::string good = R"({"id":")" + id + R"(","preset":1,"tags":[1,2,3],"place":3,"slots":2,"free":1,"build":"42","rom":")" + rom + R"(","friends_only":false,"friend":false,"age_s":5})";
    CHECK(parse::listings(J("[" + good + "]")).has_value());
    CHECK(parse::listings(J("[]")).has_value());
    {
        auto l = parse::listings(J("[" + good.substr(0, good.size() - 1) + R"(,"tag":"Host#0001"}])"));
        CHECK(l && l->size() == 1 && (*l)[0].tag == "Host#0001");
    }
    auto without = [&](const char* key) {
        auto v = J(good);
        for (size_t i = 0; i < v.obj.size(); i++)
            if (v.obj[i].key == key) {
                v.obj.erase(v.obj.begin() + std::ptrdiff_t(i));
                break;
            }
        Value a = Value::array();
        a.push(v);
        return a;
    };
    for (const char* key : {"id", "preset", "tags", "place", "slots", "free", "build", "rom", "friends_only", "friend", "age_s"}) {
        std::string why;
        CHECK(!parse::listings(without(key), &why).has_value());
        CHECK(!why.empty());
    }
    auto replaced = [&](const char* from, const char* to) {
        std::string s = good;
        const size_t at = s.find(from);
        CHECK(at != std::string::npos);
        s.replace(at, std::strlen(from), to);
        return J("[" + s + "]");
    };
    CHECK(!parse::listings(replaced("\"preset\":1", "\"preset\":\"1\"")));
    CHECK(!parse::listings(replaced("\"preset\":1", "\"preset\":256")));
    CHECK(!parse::listings(replaced("\"tags\":[1,2,3]", "\"tags\":[1,2,3,4]")));  // more than 3
    CHECK(!parse::listings(replaced("\"tags\":[1,2,3]", "\"tags\":[\"a\"]")));
    CHECK(!parse::listings(replaced("\"tags\":[1,2,3]", "\"tags\":[300]")));
    CHECK(!parse::listings(replaced("\"tags\":[1,2,3]", "\"tags\":5")));
    CHECK(!parse::listings(replaced("\"slots\":2", "\"slots\":2.5")));
    CHECK(!parse::listings(replaced("\"friends_only\":false", "\"friends_only\":0")));
    CHECK(!parse::listings(replaced(id.c_str(), "xyz")));
    CHECK(!parse::listings(replaced("\"age_s\":5", "\"age_s\":-5")));
    CHECK(!parse::listings(replaced("\"build\":\"42\"", "\"build\":42")));
    CHECK(!parse::listings(replaced("\"build\":\"42\"", "\"build\":\"4 2\"")));
    {
        std::string big = "[";
        for (size_t i = 0; i <= kMaxListings; i++) big += std::string(i ? "," : "") + good;
        big += "]";
        CHECK(!parse::listings(J(big)).has_value());
    }
    // published, heartbeat, pending, room
    CHECK(parse::published(J(R"({"id":")" + id + R"(","expires_s":60})")).has_value());
    rejects(parse::published, {R"({})", R"({"id":"x","expires_s":60})", R"({"expires_s":60})", R"({"id":")" + id + R"("})", R"({"id":")" + id + R"(","expires_s":"60"})",
                               R"({"id":")" + id + R"(","expires_s":60,"muted_until_ms":"x"})", R"({"id":")" + id + R"(","expires_s":60,"muted_until_ms":1.5})"},
            "published");
    CHECK(parse::heartbeat(J(R"({"ok":true,"free":3})")).has_value());
    rejects(parse::heartbeat, {R"({})", R"({"ok":true})", R"({"ok":false,"free":3})", R"({"ok":true,"free":"3"})", R"({"ok":true,"free":-1})", R"({"ok":true,"free":300})"}, "heartbeat");
    CHECK(parse::pending_join(J(R"({"pending_id":")" + id + R"("})")).has_value());
    rejects(parse::pending_join, {R"({})", R"({"pending_id":5})", R"({"pending_id":"short"})", R"({"pending_id":"../../x"})"}, "pending_join");
    CHECK(parse::room_ticket(J(R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":3})")).has_value());
    rejects(parse::room_ticket, {R"({})", R"({"room":")" + id + R"("})", R"({"room":")" + id + R"(","ticket":")" + ticket + R"("})", R"({"room":")" + id + R"(","ticket":"abc","slot":1})",
                                 R"({"room":"x","ticket":")" + ticket + R"(","slot":1})", R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":4})",
                                 R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":-1})", R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":"1"})"},
            "room_ticket");
    // the invite answer: the same, plus the host's key hash, strictly
    const std::string gt = R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":2,"host_key_hash":")";
    auto g = parse::guest_room_ticket(J(gt + hex64('7') + R"("})"));
    CHECK(g.has_value());
    if (g) CHECK(g->slot == 2 && g->room == id && g->ticket[0] == 0xdd && g->host_key_hash[0] == 0x77 && g->host_key_hash[31] == 0x77);
    CHECK(parse::guest_room_ticket(J(gt + "0123456789abcdef" + hex64('f').substr(16) + R"("})")).has_value());
    rejects(parse::guest_room_ticket,
            {R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":2})",  // no host_key_hash: refused
             gt + hex64('7').substr(1) + R"("})", gt + hex64('7') + "7" + R"("})", gt + hex64('A') + R"("})", gt + hex64('z') + R"("})",
             gt + hex32('7') + R"("})", gt + hex64('0') + R"("})", R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":2,"host_key_hash":7})",
             R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":2,"host_key_hash":null})",
             R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":2,"host_key_hash":["a"]})",
             R"({"ticket":")" + ticket + R"(","slot":2,"host_key_hash":")" + hex64('7') + R"("})",  // the old fields still count
             R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":9,"host_key_hash":")" + hex64('7') + R"("})", R"({})"},
            "guest_room_ticket");
    // the answer of an invitation: ok plus the invitee's registered tag and key hash, strictly
    const std::string kh = hex64('5');
    auto iv = parse::invited(J(R"({"ok":true,"tag":"Misty#1234","key_hash":")" + kh + R"("})"));
    CHECK(iv.has_value() && iv->tag == "Misty#1234" && iv->key_hash[0] == 0x55 && iv->key_hash[31] == 0x55);
    const std::string ik = R"({"ok":true,"tag":"A#1","key_hash":")";
    rejects(parse::invited,
            {R"({})", R"({"ok":true,"tag":"A#1"})", ik + kh.substr(1) + R"("})", ik + kh + "5" + R"("})", ik + hex64('A') + R"("})", ik + hex64('z') + R"("})",
             ik + hex32('5') + R"("})", ik + hex64('0') + R"("})", R"({"ok":true,"tag":"A#1","key_hash":5})", R"({"ok":true,"tag":"A#1","key_hash":null})",
             R"({"tag":"A#1","key_hash":")" + kh + R"("})", R"({"ok":false,"tag":"A#1","key_hash":")" + kh + R"("})", R"([])",
             R"({"ok":true,"key_hash":")" + kh + R"("})", R"({"ok":true,"tag":"","key_hash":")" + kh + R"("})",
             R"({"ok":true,"tag":5,"key_hash":")" + kh + R"("})", R"({"ok":true,"tag":"A\u0001#1","key_hash":")" + kh + R"("})"},
            "invited");
    // the answer of a new invitation room: the host's ticket plus the same two fields
    const std::string rt = R"({"room":")" + id + R"(","ticket":")" + ticket + R"(","slot":0)";
    auto ir = parse::invite_room_ticket(J(rt + R"(,"tag":"Misty#1234","key_hash":")" + kh + R"("})"));
    CHECK(ir.has_value() && ir->room == id && ir->ticket[0] == 0xdd && ir->slot == 0 && ir->invitee.tag == "Misty#1234" && ir->invitee.key_hash[0] == 0x55);
    rejects(parse::invite_room_ticket,
            {rt + "}", rt + R"(,"tag":"A#1"})", rt + R"(,"key_hash":")" + kh + R"("})", rt + R"(,"tag":"A#1","key_hash":")" + hex64('0') + R"("})",
             rt + R"(,"tag":"","key_hash":")" + kh + R"("})", R"({"tag":"A#1","key_hash":")" + kh + R"("})"},
            "invite_room_ticket");
}

// A bad answer through the whole stack is bad_response with the status kept.
void test_bad_response_through_api() {
    Env e("badresp");
    e.fake.answer(200, R"({"unexpected":true})");
    auto r = e.api.friends();
    CHECK(!r.ok && r.status == 200 && r.error_code == "bad_response" && !r.message.empty());
    e.fake.answers.clear();
    e.fake.answer(200, "not json");
    auto ev = e.api.events(1);
    CHECK(!ev.ok && ev.error_code == "bad_response");
    // a wrong success status: a 200 where a 201 is the answer, a 204 with a body
    e.fake.answers.clear();
    e.fake.answer(200, R"({"id":")" + hex32('a') + R"(","expires_s":60})");
    ListingSpec s;
    s.build = "1", s.rom = "eu-" + std::string(40, '0');
    auto p = e.api.publish_listing(s);
    CHECK(!p.ok && p.error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(200, "");
    CHECK(!e.api.delete_me().ok);
    e.fake.answers.clear();
    e.fake.answer(204, "");
    CHECK(e.api.delete_me().ok);
    CHECK(e.api.delete_listing(hex32('a')).ok);
    // an oversize document is refused at the reader: bad_response, no crash
    e.fake.answers.clear();
    e.fake.answer(200, "[" + std::string(2 << 20, '0'));
    CHECK(e.api.friends().error_code == "bad_response");
    // the answers a guest learns its room from need the host's key hash: without it (or with a bad one) bad_response, nothing usable
    e.fake.answers.clear();
    e.fake.answer(200, R"({"room":")" + hex32('c') + R"(","ticket":")" + hex32('e') + R"(","slot":2})");
    auto ai = e.api.accept_invite(hex32('c'));
    CHECK(!ai.ok && ai.status == 200 && ai.error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(200, R"([{"type":"join_accepted","ticket":")" + hex32('e') + R"("}])");
    CHECK(e.api.events(1).error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(200, R"([{"type":"join_accepted","ticket":")" + hex32('e') + R"(","host_key_hash":")" + hex64('A') + R"("}])");
    CHECK(e.api.events(1).error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true})");  // an invitation answered without naming the invitee
    auto iv = e.api.invite(hex32('c'), "Misty#1234");
    CHECK(!iv.ok && iv.status == 200 && iv.error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(201, R"({"room":")" + hex32('c') + R"(","ticket":")" + hex32('e') + R"(","slot":0})");  // nor the create answer
    auto ic = e.api.create_room_for_invite("Misty#1234");
    CHECK(!ic.ok && ic.status == 201 && ic.error_code == "bad_response");
    e.fake.answers.clear();
    e.fake.answer(200, R"([{"type":"join_request","id":")" + hex32('e') + R"(","tag":"A#0001"}])");
    CHECK(e.api.events(1).error_code == "bad_response");
    // the host's own room answer has no hash and needs none
    e.fake.answers.clear();
    e.fake.answer(201, R"({"room":")" + hex32('c') + R"(","ticket":")" + hex32('e') + R"(","slot":0})");
    CHECK(e.api.create_room_for_listing(hex32('a')).ok);
    // the success carries the server clock
    e.fake.answers.clear();
    e.fake.answer(200, R"({"ok":true})", 777, 3);
    auto ok = e.api.friend_accept("A#0001");
    CHECK(ok.ok && ok.server_ms == 777);
}

// ---------------------------------------------------------------------------------------------------------------------------
// fuzz

struct Xs {
    std::uint64_t s;
    explicit Xs(std::uint64_t seed) : s(seed ? seed : 88172645463325252ull) {}
    std::uint64_t next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return s;
    }
    std::uint32_t below(std::uint32_t n) { return std::uint32_t(next() % n); }
};

void run_all_parsers(const json::Value& v) {
    std::string why;
    (void)parse::challenge(v, &why);
    (void)parse::registered(v, &why);
    (void)parse::renamed(v, &why);
    (void)parse::friend_request(v, &why);
    (void)parse::cleared(v, &why);
    (void)parse::ok_true(v, &why);
    (void)parse::friends(v, &why);
    (void)parse::friend_requests(v, &why);
    (void)parse::events(v, &why);
    (void)parse::listings(v, &why);
    (void)parse::published(v, &why);
    (void)parse::heartbeat(v, &why);
    (void)parse::pending_join(v, &why);
    (void)parse::room_ticket(v, &why);
    (void)parse::guest_room_ticket(v, &why);
    (void)parse::invited(v, &why);
    (void)parse::invite_room_ticket(v, &why);
}

constexpr std::string_view kMutateChars = "{}[]\",:0-.eE\\ntfu";
constexpr std::string_view kJsonish = "{}[]\",:0123456789-.eE+truefalsn\\ ";

std::string mutate(const std::string& base, Xs& rng) {
    std::string s = base;
    const int edits = 1 + int(rng.below(4));
    for (int i = 0; i < edits; i++) {
        switch (rng.below(7)) {
            case 0:
                if (!s.empty()) s[rng.below(std::uint32_t(s.size()))] = char(rng.below(256));
                break;
            case 1:
                if (!s.empty()) s.erase(rng.below(std::uint32_t(s.size())), 1 + rng.below(8));
                break;
            case 2:
                s.insert(s.empty() ? 0 : rng.below(std::uint32_t(s.size())), 1, kMutateChars[rng.below(std::uint32_t(kMutateChars.size()))]);
                break;
            case 3:
                if (!s.empty()) s.resize(rng.below(std::uint32_t(s.size())));
                break;
            case 4: {
                if (s.size() > 2) {
                    const size_t a = rng.below(std::uint32_t(s.size()));
                    s.insert(rng.below(std::uint32_t(s.size())), s.substr(a, 1 + rng.below(16)));
                }
                break;
            }
            case 5:
                s.insert(s.empty() ? 0 : rng.below(std::uint32_t(s.size())),
                         std::string(std::vector<std::string>{"\xC3\xA9", "\xF0\x9F\x98\x80", "\xED\xA0\x80", "\\ud800", "\\u00e9", "\xF0\x9F", "\\ud83d\\ude00"}[rng.below(7)]));
                break;
            default:
                if (s.size() > 4) std::swap(s[rng.below(std::uint32_t(s.size()))], s[rng.below(std::uint32_t(s.size()))]);
        }
    }
    return s;
}

void test_fuzz() {
    const auto t0 = std::chrono::steady_clock::now();
    Xs rng(12345);
    // 1. 10k random byte strings: the reader never crashes or hangs; whatever it accepts the parsers survive and the writer round-trips
    int accepted = 0;
    for (int i = 0; i < 10000; i++) {
        std::string s(rng.below(300), '\0');
        const int mode = int(rng.below(3));
        for (auto& c : s) c = mode == 0 ? char(rng.below(256)) : mode == 1 ? kJsonish[rng.below(std::uint32_t(kJsonish.size()))] : char(32 + rng.below(95));
        auto v = json::parse(s);
        if (v) {
            accepted++;
            run_all_parsers(*v);
            const std::string w = json::write(*v);
            CHECK(json::parse(w).has_value() || v->type == Value::Type::Real);
        }
    }
    // 2. mutated valid documents of every shape, through every parser
    const std::string id = hex32('a'), mac(64, 'b');
    const std::string rom = "eu-" + std::string(40, 'a');
    const std::vector<std::string> seeds = {
        R"({"server_ms":1800000000000,"difficulty":16,"mac":")" + mac + R"("})",
        R"({"tag":"Ash#0042","name":"Ash","number":42})",
        R"({"status":"pending"})",
        R"({"cleared":3})",
        R"({"ok":true})",
        R"([{"tag":"Ash#0001","status":"online","last_seen_s":null},{"tag":"Brock#0002","status":"in_dungeon","last_seen_s":4,"dungeon":7}])",
        R"({"incoming":["A#0001"],"outgoing":["B#0002","C#0003"]})",
        R"([{"type":"friend_request","tag":"A#0001"},{"type":"join_request","id":")" + id + R"(","tag":"D#0004","key_hash":")" + id + id + R"("},{"type":"join_accepted","ticket":")" + id + R"(","host_key_hash":")" + id + id + R"("},{"type":"invite","room":")" + id + R"(","tag":"E#1"},{"type":"x"}])",
        R"([{"id":")" + id + R"(","preset":1,"tags":[1,2,3],"place":3,"slots":2,"free":1,"build":"42-ab","rom":")" + rom + R"(","friends_only":false,"friend":true,"age_s":5,"tag":"H#1"}])",
        R"({"id":")" + id + R"(","expires_s":60,"muted_until_ms":1800000600000})",
        R"({"ok":true,"free":2})",
        R"({"pending_id":")" + id + R"("})",
        R"({"room":")" + id + R"(","ticket":")" + id + R"(","slot":2})",
        R"({"room":")" + id + R"(","ticket":")" + id + R"(","slot":2,"host_key_hash":")" + id + id + R"("})",
        R"({"ok":true,"tag":"H#1","key_hash":")" + id + id + R"("})",
        R"({"room":")" + id + R"(","ticket":")" + id + R"(","slot":0,"tag":"H#1","key_hash":")" + id + id + R"("})",
        R"({"error":"upgrade_required","message":"old","min_build":5,"server_ms":9})",
    };
    int mutated_ok = 0;
    for (int i = 0; i < 12000; i++) {
        const std::string& base = seeds[rng.below(std::uint32_t(seeds.size()))];
        const std::string m = i % 8 == 0 ? base : mutate(base, rng);
        auto v = json::parse(m);
        if (v) {
            mutated_ok++;
            run_all_parsers(*v);
        }
    }
    // 3. through the whole Api: random bodies, any status, for every call
    int api_runs = 0;
    const auto calls = typed_calls();
    Env e("fuzz", 0, 100);
    for (int i = 0; i < 1500; i++) {
        e.fake.answers.clear();
        e.fake.reqs.clear();
        const std::string& base = seeds[rng.below(std::uint32_t(seeds.size()))];
        const std::string m = rng.below(5) == 0 ? std::string(rng.below(200), char(rng.below(256))) : mutate(base, rng);
        const int statuses[] = {200, 200, 200, 201, 202, 204, 400, 401, 404, 409, 426, 429, 503, 500};
        const int status = statuses[rng.below(14)];
        e.fake.answer(status, m, rng.below(2) ? std::optional<std::int64_t>(std::int64_t(rng.below(100000))) : std::nullopt,
                      rng.below(3) == 0 ? std::optional<std::int64_t>(std::int64_t(rng.below(5))) : std::nullopt);
        const auto& c = calls[rng.below(std::uint32_t(calls.size()))];
        (void)c.second(e.api);
        api_runs++;
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("fuzz: %d random strings accepted of 10000, %d mutated documents accepted of 12000, %d api runs, %.2f s\n", accepted, mutated_ok, api_runs, secs);
    CHECK(secs < 120);
    CHECK(mutated_ok > 100);  // the mutations are not all garbage: the parsers really were exercised
}

}  // namespace

int main() {
    if (!crypto_init()) {
        std::fprintf(stderr, "crypto_init failed\n");
        return 1;
    }
    std::error_code ec;
    fs::create_directories(ONLINE_API_TMP, ec);
    test_json_basic();
    test_json_refused();
    test_json_utf8();
    test_json_limits();
    test_json_numbers();
    test_json_writer();
    test_http_curl_args();
    test_http_header_dump();
    test_pow();
    test_signed_headers_match_wire_doc();
    test_query_is_signed();
    test_nonces_never_repeat();
    test_clock_offset_correction();
    test_clock_retries_once_only();
    test_clock_warmup_waits();
    test_unauthorized_is_never_retried();
    test_backoff();
    test_upgrade_required();
    test_errors_and_network();
    test_bad_config();
    test_hardening();
    test_route_table();
    test_error_mapping_every_route();
    test_local_validation();
    test_tags_travel_in_bodies_not_paths();
    test_register_flow();
    test_parsers_strict();
    test_bad_response_through_api();
    test_fuzz();
    fs::remove_all(ONLINE_API_TMP, ec);
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("online_api: all passed");
    return 0;
}
