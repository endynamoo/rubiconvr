#pragma once

// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/launcher/Json.h at
// commit b6a942f47 (only the namespace and this head are changed).
//
// A small, strict JSON reader for the GitHub releases API (the launcher's update check). It
// keeps objects, arrays, strings, numbers (as text), true, false and null; it refuses input
// over its size or nesting limits, and anything that is not JSON. No Windows code here
// (update_selftest).

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rv::json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    std::string text;  // a string's value (UTF-8), or a number as written
    std::vector<Value> items;
    std::vector<std::pair<std::string, Value>> members;

    // The member's value, or null when there is none (or this is not an object).
    const Value& operator[](const std::string& key) const {
        static const Value kNull;
        for (const auto& [k, v] : members) {
            if (k == key) return v;
        }
        return kNull;
    }
    bool IsString() const { return type == Type::String; }
    bool IsTrue() const { return type == Type::Bool && boolean; }
    bool IsArray() const { return type == Type::Array; }
    bool IsObject() const { return type == Type::Object; }
    // A whole number, or -1.
    long long Integer() const {
        if (type != Type::Number || text.empty() || text.size() > 18) return -1;
        long long n = 0;
        for (char c : text) {
            if (c < '0' || c > '9') return -1;
            n = n * 10 + (c - '0');
        }
        return n;
    }
};

class Parser {
public:
    static constexpr size_t kMaxInput = 8u << 20;
    static constexpr int kMaxDepth = 32;

    // False (with `error`) if the text is not one JSON value.
    bool Parse(const std::string& text, Value* out, std::string* error) {
        s_ = &text;
        at_ = 0;
        error_.clear();
        if (text.size() > kMaxInput) {
            *error = "the answer is too large";
            return false;
        }
        Skip();
        if (!ParseValue(out, 0)) {
            *error = error_.empty() ? "not JSON" : error_;
            return false;
        }
        Skip();
        if (at_ != text.size()) {
            *error = "text after the JSON";
            return false;
        }
        return true;
    }

private:
    bool Fail(const char* why) {
        if (error_.empty()) error_ = why;
        return false;
    }
    bool More() const { return at_ < s_->size(); }
    char Peek() const { return More() ? (*s_)[at_] : '\0'; }
    void Skip() {
        while (More() && (Peek() == ' ' || Peek() == '\t' || Peek() == '\n' || Peek() == '\r')) ++at_;
    }
    bool Literal(const char* word) {
        const size_t n = std::char_traits<char>::length(word);
        if (s_->compare(at_, n, word) != 0) return Fail("not JSON");
        at_ += n;
        return true;
    }

    bool ParseValue(Value* v, int depth) {
        if (depth > kMaxDepth) return Fail("JSON nested too deeply");
        if (!More()) return Fail("JSON ends early");
        const char c = Peek();
        if (c == '{') return ParseObject(v, depth);
        if (c == '[') return ParseArray(v, depth);
        if (c == '"') {
            v->type = Value::Type::String;
            return ParseString(&v->text);
        }
        if (c == 't') {
            v->type = Value::Type::Bool;
            v->boolean = true;
            return Literal("true");
        }
        if (c == 'f') {
            v->type = Value::Type::Bool;
            return Literal("false");
        }
        if (c == 'n') {
            v->type = Value::Type::Null;
            return Literal("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(v);
        return Fail("not JSON");
    }

    bool ParseNumber(Value* v) {
        const size_t start = at_;
        if (Peek() == '-') ++at_;
        if (!(Peek() >= '0' && Peek() <= '9')) return Fail("a bad number");
        while (Peek() >= '0' && Peek() <= '9') ++at_;
        if (Peek() == '.') {
            ++at_;
            if (!(Peek() >= '0' && Peek() <= '9')) return Fail("a bad number");
            while (Peek() >= '0' && Peek() <= '9') ++at_;
        }
        if (Peek() == 'e' || Peek() == 'E') {
            ++at_;
            if (Peek() == '+' || Peek() == '-') ++at_;
            if (!(Peek() >= '0' && Peek() <= '9')) return Fail("a bad number");
            while (Peek() >= '0' && Peek() <= '9') ++at_;
        }
        v->type = Value::Type::Number;
        v->text = s_->substr(start, at_ - start);
        return true;
    }

    static void PutUtf8(uint32_t cp, std::string* out) {
        if (cp < 0x80) {
            out->push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool Hex4(uint32_t* out) {
        if (at_ + 4 > s_->size()) return Fail("a bad escape");
        uint32_t n = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = (*s_)[at_++];
            n <<= 4;
            if (c >= '0' && c <= '9') n |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') n |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') n |= static_cast<uint32_t>(c - 'A' + 10);
            else return Fail("a bad escape");
        }
        *out = n;
        return true;
    }

    bool ParseString(std::string* out) {
        ++at_;  // the quote
        out->clear();
        while (More()) {
            const char c = (*s_)[at_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return Fail("a control character in a string");
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (!More()) break;
            const char e = (*s_)[at_++];
            switch (e) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!Hex4(&cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        uint32_t low = 0;
                        if (at_ + 2 > s_->size() || (*s_)[at_] != '\\' || (*s_)[at_ + 1] != 'u') {
                            return Fail("a lone surrogate");
                        }
                        at_ += 2;
                        if (!Hex4(&low) || low < 0xDC00 || low > 0xDFFF) return Fail("a lone surrogate");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return Fail("a lone surrogate");
                    }
                    PutUtf8(cp, out);
                    break;
                }
                default: return Fail("a bad escape");
            }
        }
        return Fail("a string that does not end");
    }

    bool ParseArray(Value* v, int depth) {
        ++at_;
        v->type = Value::Type::Array;
        Skip();
        if (Peek() == ']') {
            ++at_;
            return true;
        }
        for (;;) {
            Skip();
            v->items.emplace_back();
            if (!ParseValue(&v->items.back(), depth + 1)) return false;
            Skip();
            if (Peek() == ',') {
                ++at_;
                continue;
            }
            if (Peek() == ']') {
                ++at_;
                return true;
            }
            return Fail("a bad array");
        }
    }

    bool ParseObject(Value* v, int depth) {
        ++at_;
        v->type = Value::Type::Object;
        Skip();
        if (Peek() == '}') {
            ++at_;
            return true;
        }
        for (;;) {
            Skip();
            if (Peek() != '"') return Fail("a bad object");
            std::string key;
            if (!ParseString(&key)) return false;
            Skip();
            if (Peek() != ':') return Fail("a bad object");
            ++at_;
            Skip();
            v->members.emplace_back(std::move(key), Value{});
            if (!ParseValue(&v->members.back().second, depth + 1)) return false;
            Skip();
            if (Peek() == ',') {
                ++at_;
                continue;
            }
            if (Peek() == '}') {
                ++at_;
                return true;
            }
            return Fail("a bad object");
        }
    }

    const std::string* s_ = nullptr;
    size_t at_ = 0;
    std::string error_;
};

inline bool Parse(const std::string& text, Value* out, std::string* error) {
    Parser p;
    return p.Parse(text, out, error);
}

}  // namespace rv::json
