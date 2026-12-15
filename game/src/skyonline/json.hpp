// A small strict JSON reader and writer for the API bodies of the online client (docs/superpowers/specs/online-wire.md
// section 2). The server's answers are untrusted input, so the reader refuses everything that is not exactly JSON (RFC 8259):
//   * more than kMaxDocBytes (1 MiB) of input, nesting deeper than kMaxDepth (8), more than kMaxNodes values,
//   * duplicate keys in one object, trailing bytes after the document, comments, trailing commas, leading zeros, NaN, Infinity,
//   * strings that are not valid UTF-8 (overlong forms, surrogates, code points above U+10FFFF), raw control characters, lone
//     or reversed \u surrogates and \u0000.
// Numbers: an integer literal that fits int64 is an Int. Anything else (a fraction, an exponent, an integer beyond int64) is a
// Real (a finite double: a literal that overflows a double is refused), which every integer getter refuses: a field the
// protocol defines as an integer never silently becomes a rounded number.
// The writer emits compact JSON; it escapes `"`, `\` and every control character, writes other text as raw UTF-8, and writes any
// byte sequence that is not valid UTF-8 as U+FFFD (so a request body is always valid JSON). Never throws on valid input; parse
// never throws and never recurses deeper than kMaxDepth. Nothing here logs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace skyonline::json {

constexpr std::size_t kMaxDocBytes = 1u << 20;
constexpr int kMaxDepth = 8;
constexpr std::size_t kMaxNodes = 65536;

struct Member;

struct Value {
    enum class Type { Null, Bool, Int, Real, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    std::int64_t i = 0;
    double d = 0;
    std::string s;
    std::vector<Value> arr;
    std::vector<Member> obj;  // in document order; keys are unique

    static Value null();
    static Value boolean(bool v);
    static Value integer(std::int64_t v);
    static Value string(std::string v);
    static Value array();
    static Value object();

    // Builders (a key added twice replaces the value: the writer never makes a duplicate).
    Value& push(Value v);                          // arrays
    Value& set(std::string key, Value v);          // objects

    bool is_object() const { return type == Type::Object; }
    bool is_array() const { return type == Type::Array; }
    const Value* find(std::string_view key) const;  // objects only; nullptr when absent or not an object
};

struct Member {
    std::string key;
    Value value;
};

// nullopt (and a short reason in *error, never containing document text) for anything the reader refuses.
std::optional<Value> parse(std::string_view text, std::string* error = nullptr);
std::string write(const Value& v);

// Strictly typed access to a member of an object: nullopt (nullptr) when `v` is not an object, the key is missing, or the member
// has another type. get_int refuses Real (a fraction, an exponent or an integer beyond int64).
std::optional<std::string> get_string(const Value& v, std::string_view key);
std::optional<std::int64_t> get_int(const Value& v, std::string_view key);
std::optional<bool> get_bool(const Value& v, std::string_view key);
const std::vector<Value>* get_array(const Value& v, std::string_view key);
const Value* get_object(const Value& v, std::string_view key);
bool is_null(const Value& v, std::string_view key);  // the member exists and is null

// UTF-8 as the reader and writer judge it (also used by the API for fields it validates).
bool valid_utf8(std::string_view s);

}  // namespace skyonline::json
