#include "skyonline/json.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <unordered_set>

namespace skyonline::json {

Value Value::null() { return Value{}; }
Value Value::boolean(bool v) {
    Value x;
    x.type = Type::Bool;
    x.b = v;
    return x;
}
Value Value::integer(std::int64_t v) {
    Value x;
    x.type = Type::Int;
    x.i = v;
    return x;
}
Value Value::string(std::string v) {
    Value x;
    x.type = Type::String;
    x.s = std::move(v);
    return x;
}
Value Value::array() {
    Value x;
    x.type = Type::Array;
    return x;
}
Value Value::object() {
    Value x;
    x.type = Type::Object;
    return x;
}

Value& Value::push(Value v) {
    if (type != Type::Array) {
        *this = array();
    }
    arr.push_back(std::move(v));
    return *this;
}

Value& Value::set(std::string key, Value v) {
    if (type != Type::Object) {
        *this = object();
    }
    for (Member& m : obj)
        if (m.key == key) {
            m.value = std::move(v);
            return *this;
        }
    obj.push_back(Member{std::move(key), std::move(v)});
    return *this;
}

const Value* Value::find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    for (const Member& m : obj)
        if (m.key == key) return &m.value;
    return nullptr;
}

// ---- UTF-8 ----

namespace {

// Length of the well-formed UTF-8 sequence at s[i] (1..4), or 0 when it is not well formed (RFC 3629: no overlong forms, no
// surrogates, nothing above U+10FFFF). `cp` gets the code point.
int utf8_at(std::string_view s, std::size_t i, std::uint32_t* cp) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    auto cont = [&](std::size_t k) { return i + k < s.size() && (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80; };
    auto cb = [&](std::size_t k) { return std::uint32_t(static_cast<unsigned char>(s[i + k]) & 0x3F); };
    if (c < 0x80) {
        if (cp) *cp = c;
        return 1;
    }
    if (c >= 0xC2 && c <= 0xDF) {
        if (!cont(1)) return 0;
        if (cp) *cp = (std::uint32_t(c & 0x1F) << 6) | cb(1);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (!cont(1) || !cont(2)) return 0;
        const std::uint32_t v = (std::uint32_t(c & 0x0F) << 12) | (cb(1) << 6) | cb(2);
        if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF)) return 0;
        if (cp) *cp = v;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (!cont(1) || !cont(2) || !cont(3)) return 0;
        const std::uint32_t v = (std::uint32_t(c & 0x07) << 18) | (cb(1) << 12) | (cb(2) << 6) | cb(3);
        if (v < 0x10000 || v > 0x10FFFF) return 0;
        if (cp) *cp = v;
        return 4;
    }
    return 0;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

}  // namespace

bool valid_utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const int n = utf8_at(s, i, nullptr);
        if (n == 0) return false;
        i += std::size_t(n);
    }
    return true;
}

// ---- reader ----

namespace {

class Reader {
public:
    explicit Reader(std::string_view t) : t_(t) {}

    bool run(Value& out, std::string* error) {
        if (t_.size() > kMaxDocBytes) return fail(error, "document too large");
        skip_ws();
        if (!value(out, 0)) return fail(error, err_ ? err_ : "syntax error");
        skip_ws();
        if (p_ != t_.size()) return fail(error, "bytes after the document");
        return true;
    }

private:
    static bool fail(std::string* error, const char* what) {
        if (error) *error = what;
        return false;
    }
    bool bad(const char* what) {
        if (!err_) err_ = what;
        return false;
    }

    void skip_ws() {
        while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\t' || t_[p_] == '\n' || t_[p_] == '\r')) p_++;
    }
    bool eat(char c) {
        if (p_ < t_.size() && t_[p_] == c) {
            p_++;
            return true;
        }
        return false;
    }
    bool literal(std::string_view w) {
        if (t_.compare(p_, w.size(), w) != 0) return false;
        p_ += w.size();
        return true;
    }

    // `depth` is the number of containers around this value.
    bool value(Value& out, int depth) {
        if (p_ >= t_.size()) return bad("unexpected end");
        if (++nodes_ > kMaxNodes) return bad("too many values");
        const char c = t_[p_];
        switch (c) {
            case '{':
                return object(out, depth + 1);
            case '[':
                return array(out, depth + 1);
            case '"':
                out = Value::string({});
                return string(out.s);
            case 't':
                if (!literal("true")) return bad("bad literal");
                out = Value::boolean(true);
                return true;
            case 'f':
                if (!literal("false")) return bad("bad literal");
                out = Value::boolean(false);
                return true;
            case 'n':
                if (!literal("null")) return bad("bad literal");
                out = Value::null();
                return true;
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return number(out);
                return bad("unexpected character");
        }
    }

    bool array(Value& out, int depth) {
        if (depth > kMaxDepth) return bad("nesting too deep");
        p_++;  // [
        out = Value::array();
        skip_ws();
        if (eat(']')) return true;
        for (;;) {
            skip_ws();
            Value v;
            if (!value(v, depth)) return false;
            out.arr.push_back(std::move(v));
            skip_ws();
            if (eat(',')) continue;
            if (eat(']')) return true;
            return bad("expected , or ]");
        }
    }

    bool object(Value& out, int depth) {
        if (depth > kMaxDepth) return bad("nesting too deep");
        p_++;  // {
        out = Value::object();
        std::unordered_set<std::string> seen;  // used from the 17th key on (a linear scan is quicker for small objects)
        skip_ws();
        if (eat('}')) return true;
        for (;;) {
            skip_ws();
            if (p_ >= t_.size() || t_[p_] != '"') return bad("expected a key");
            std::string key;
            if (!string(key)) return false;
            if (out.obj.size() < 16) {
                for (const Member& m : out.obj)
                    if (m.key == key) return bad("duplicate key");
            } else {
                if (seen.empty())
                    for (const Member& m : out.obj) seen.insert(m.key);
                if (!seen.insert(key).second) return bad("duplicate key");
            }
            skip_ws();
            if (!eat(':')) return bad("expected :");
            skip_ws();
            Value v;
            if (!value(v, depth)) return false;
            out.obj.push_back(Member{std::move(key), std::move(v)});
            skip_ws();
            if (eat(',')) continue;
            if (eat('}')) return true;
            return bad("expected , or }");
        }
    }

    bool hex4(std::uint32_t& v) {
        if (p_ + 4 > t_.size()) return bad("bad \\u escape");
        v = 0;
        for (int k = 0; k < 4; k++) {
            const char c = t_[p_ + std::size_t(k)];
            std::uint32_t d;
            if (c >= '0' && c <= '9') d = std::uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') d = std::uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = std::uint32_t(c - 'A' + 10);
            else return bad("bad \\u escape");
            v = v * 16 + d;
        }
        p_ += 4;
        return true;
    }

    bool string(std::string& out) {
        p_++;  // "
        for (;;) {
            if (p_ >= t_.size()) return bad("unterminated string");
            const unsigned char c = static_cast<unsigned char>(t_[p_]);
            if (c == '"') {
                p_++;
                return true;
            }
            if (c < 0x20) return bad("control character in a string");
            if (c == '\\') {
                p_++;
                if (p_ >= t_.size()) return bad("unterminated string");
                const char e = t_[p_++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        std::uint32_t cp;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            std::uint32_t lo;
                            if (!(eat('\\') && eat('u') && hex4(lo)) || lo < 0xDC00 || lo > 0xDFFF) return bad("bad surrogate pair");
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            return bad("lone surrogate");
                        }
                        if (cp == 0) return bad("NUL in a string");
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        return bad("bad escape");
                }
                continue;
            }
            if (c < 0x80) {
                out += char(c);
                p_++;
                continue;
            }
            const int n = utf8_at(t_, p_, nullptr);
            if (n == 0) return bad("invalid UTF-8");
            out.append(t_.data() + p_, std::size_t(n));
            p_ += std::size_t(n);
        }
    }

    bool number(Value& out) {
        const std::size_t start = p_;
        bool real = false;
        eat('-');
        if (p_ >= t_.size()) return bad("bad number");
        if (t_[p_] == '0') {
            p_++;
        } else if (t_[p_] >= '1' && t_[p_] <= '9') {
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') p_++;
        } else {
            return bad("bad number");
        }
        if (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') return bad("leading zero");
        if (eat('.')) {
            real = true;
            if (p_ >= t_.size() || t_[p_] < '0' || t_[p_] > '9') return bad("bad number");
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') p_++;
        }
        if (p_ < t_.size() && (t_[p_] == 'e' || t_[p_] == 'E')) {
            real = true;
            p_++;
            if (p_ < t_.size() && (t_[p_] == '+' || t_[p_] == '-')) p_++;
            if (p_ >= t_.size() || t_[p_] < '0' || t_[p_] > '9') return bad("bad number");
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') p_++;
        }
        const std::string text(t_.substr(start, p_ - start));
        if (!real) {
            // an integer literal: int64 if it fits, else a Real (which no integer getter accepts)
            errno = 0;
            char* end = nullptr;
            const long long v = std::strtoll(text.c_str(), &end, 10);
            if (errno == 0 && end == text.c_str() + text.size()) {
                out = Value::integer(std::int64_t(v));
                return true;
            }
        }
        errno = 0;
        const double d = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(d)) return bad("number out of range");
        out = Value{};
        out.type = Value::Type::Real;
        out.d = d;
        return true;
    }

    std::string_view t_;
    std::size_t p_ = 0;
    std::size_t nodes_ = 0;
    const char* err_ = nullptr;
};

}  // namespace

std::optional<Value> parse(std::string_view text, std::string* error) {
    Value v;
    Reader r(text);
    if (!r.run(v, error)) return std::nullopt;
    return v;
}

// ---- writer ----

namespace {

void write_string(std::string& out, const std::string& s) {
    static const char* const kHex = "0123456789abcdef";
    out += '"';
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"') {
            out += "\\\"";
            i++;
        } else if (c == '\\') {
            out += "\\\\";
            i++;
        } else if (c < 0x20) {
            switch (c) {
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    out += "\\u00";
                    out += kHex[c >> 4];
                    out += kHex[c & 15];
            }
            i++;
        } else if (c < 0x80) {
            out += char(c);
            i++;
        } else {
            const int n = utf8_at(s, i, nullptr);
            if (n == 0) {
                out += "\xEF\xBF\xBD";  // U+FFFD for a byte that is not UTF-8
                i++;
            } else {
                out.append(s, i, std::size_t(n));
                i += std::size_t(n);
            }
        }
    }
    out += '"';
}

void write_value(std::string& out, const Value& v) {
    switch (v.type) {
        case Value::Type::Null:
            out += "null";
            break;
        case Value::Type::Bool:
            out += v.b ? "true" : "false";
            break;
        case Value::Type::Int:
            out += std::to_string(v.i);
            break;
        case Value::Type::Real: {
            if (!std::isfinite(v.d)) {
                out += "null";
                break;
            }
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.17g", v.d);
            out += buf;
            break;
        }
        case Value::Type::String:
            write_string(out, v.s);
            break;
        case Value::Type::Array: {
            out += '[';
            bool first = true;
            for (const Value& e : v.arr) {
                if (!first) out += ',';
                first = false;
                write_value(out, e);
            }
            out += ']';
            break;
        }
        case Value::Type::Object: {
            out += '{';
            bool first = true;
            for (const Member& m : v.obj) {
                if (!first) out += ',';
                first = false;
                write_string(out, m.key);
                out += ':';
                write_value(out, m.value);
            }
            out += '}';
            break;
        }
    }
}

}  // namespace

std::string write(const Value& v) {
    std::string out;
    write_value(out, v);
    return out;
}

// ---- getters ----

std::optional<std::string> get_string(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    if (!m || m->type != Value::Type::String) return std::nullopt;
    return m->s;
}
std::optional<std::int64_t> get_int(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    if (!m || m->type != Value::Type::Int) return std::nullopt;
    return m->i;
}
std::optional<bool> get_bool(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    if (!m || m->type != Value::Type::Bool) return std::nullopt;
    return m->b;
}
const std::vector<Value>* get_array(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    return m && m->type == Value::Type::Array ? &m->arr : nullptr;
}
const Value* get_object(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    return m && m->type == Value::Type::Object ? m : nullptr;
}
bool is_null(const Value& v, std::string_view key) {
    const Value* m = v.find(key);
    return m && m->type == Value::Type::Null;
}

}  // namespace skyonline::json
