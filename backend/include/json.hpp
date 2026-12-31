#pragma once

// Minimal JSON / JSONC value, parser and writer for the Windows port.
// Header-only on purpose: no extra translation unit has to be wired into
// the build. Supports the JSON5 subset used by config.jsonc and the UI:
// // and /* */ comments, trailing commas, single-quoted strings and
// unquoted object keys.

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace json {

class Value {
public:
    enum class Type { Null, Bool, Integer, Number, String, Array, Object };

    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool v) : type_(Type::Bool), bool_(v) {}
    template <typename T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool>, int> = 0>
    Value(T v) : type_(Type::Integer), int_(static_cast<int64_t>(v)) {}
    Value(double v) : type_(Type::Number), num_(v) {}
    Value(const char* v) : type_(Type::String), str_(v ? v : "") {}
    Value(std::string v) : type_(Type::String), str_(std::move(v)) {}

    static Value array() {
        Value v;
        v.type_ = Type::Array;
        return v;
    }

    static Value object() {
        Value v;
        v.type_ = Type::Object;
        return v;
    }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Integer || type_ == Type::Number; }
    bool isInteger() const { return type_ == Type::Integer; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    // Mirrors NSNumber boolValue / intValue / floatValue for JSON values.
    bool asBool() const {
        switch (type_) {
        case Type::Bool: return bool_;
        case Type::Integer: return int_ != 0;
        case Type::Number: return num_ != 0;
        default: return false;
        }
    }

    int asInt() const {
        switch (type_) {
        case Type::Bool: return bool_ ? 1 : 0;
        case Type::Integer:
            return int_ < std::numeric_limits<int>::min() ? std::numeric_limits<int>::min()
                : int_ > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max()
                : static_cast<int>(int_);
        case Type::Number:
            if (!std::isfinite(num_)) return 0;
            if (num_ <= static_cast<double>(std::numeric_limits<int>::min())) return std::numeric_limits<int>::min();
            if (num_ >= static_cast<double>(std::numeric_limits<int>::max())) return std::numeric_limits<int>::max();
            return static_cast<int>(num_);
        default: return 0;
        }
    }

    int64_t asInt64() const {
        switch (type_) {
        case Type::Bool: return bool_ ? 1 : 0;
        case Type::Integer: return int_;
        case Type::Number:
            if (!std::isfinite(num_)) return 0;
            if (num_ <= static_cast<double>(std::numeric_limits<int64_t>::min())) return std::numeric_limits<int64_t>::min();
            if (num_ >= static_cast<double>(std::numeric_limits<int64_t>::max())) return std::numeric_limits<int64_t>::max();
            return static_cast<int64_t>(num_);
        default: return 0;
        }
    }

    double asDouble() const {
        switch (type_) {
        case Type::Bool: return bool_ ? 1.0 : 0.0;
        case Type::Integer: return static_cast<double>(int_);
        case Type::Number: return num_;
        default: return 0.0;
        }
    }

    const std::string& asString() const {
        static const std::string empty;
        return type_ == Type::String ? str_ : empty;
    }

    size_t size() const {
        if (type_ == Type::Array) return arr_.size();
        if (type_ == Type::Object) return obj_.size();
        return 0;
    }

    const Array& elements() const {
        static const Array empty;
        return type_ == Type::Array ? arr_ : empty;
    }

    const Object& items() const {
        static const Object empty;
        return type_ == Type::Object ? obj_ : empty;
    }

    void push(Value v) {
        if (type_ != Type::Array) {
            type_ = Type::Array;
            arr_.clear();
        }
        arr_.push_back(std::move(v));
    }

    const Value* find(const std::string& key) const {
        if (type_ != Type::Object) return nullptr;
        for (const auto& [name, value] : obj_)
            if (name == key) return &value;
        return nullptr;
    }

    Value* find(const std::string& key) {
        if (type_ != Type::Object) return nullptr;
        for (auto& [name, value] : obj_)
            if (name == key) return &value;
        return nullptr;
    }

    const Value& at(const std::string& key) const {
        static const Value null;
        const Value* v = find(key);
        return v ? *v : null;
    }

    const Value& at(size_t index) const {
        static const Value null;
        return type_ == Type::Array && index < arr_.size() ? arr_[index] : null;
    }

    bool contains(const std::string& key) const { return find(key) != nullptr; }

    Value& operator[](const std::string& key) {
        if (type_ != Type::Object) {
            type_ = Type::Object;
            obj_.clear();
        }
        if (Value* v = find(key)) return *v;
        obj_.emplace_back(key, Value());
        return obj_.back().second;
    }

    bool erase(const std::string& key) {
        if (type_ != Type::Object) return false;
        for (auto it = obj_.begin(); it != obj_.end(); ++it) {
            if (it->first == key) {
                obj_.erase(it);
                return true;
            }
        }
        return false;
    }

    std::string dump(int indent = -1, bool sortKeys = false) const {
        std::string out;
        write(out, 0, indent, sortKeys);
        return out;
    }

private:
    static void escape(std::string& out, const std::string& text) {
        static const char hex[] = "0123456789abcdef";
        out.push_back('"');
        for (unsigned char c : text) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[c >> 4]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
            }
        }
        out.push_back('"');
    }

    static void newline(std::string& out, int indent, int level) {
        if (indent < 0) return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent) * static_cast<size_t>(level), ' ');
    }

    void write(std::string& out, int level, int indent, bool sortKeys) const {
        switch (type_) {
        case Type::Null: out += "null"; return;
        case Type::Bool: out += bool_ ? "true" : "false"; return;
        case Type::Integer: out += std::to_string(int_); return;
        case Type::Number: {
            if (!std::isfinite(num_)) {
                out += "null";
                return;
            }
            char buffer[64];
            auto result = std::to_chars(buffer, buffer + sizeof(buffer), num_);
            if (result.ec == std::errc{})
                out.append(buffer, result.ptr);
            else
                out += "0";
            return;
        }
        case Type::String: escape(out, str_); return;
        case Type::Array: {
            if (arr_.empty()) {
                out += "[]";
                return;
            }
            out.push_back('[');
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) out.push_back(',');
                newline(out, indent, level + 1);
                arr_[i].write(out, level + 1, indent, sortKeys);
            }
            newline(out, indent, level);
            out.push_back(']');
            return;
        }
        case Type::Object: {
            if (obj_.empty()) {
                out += "{}";
                return;
            }
            std::vector<const std::pair<std::string, Value>*> order;
            order.reserve(obj_.size());
            for (const auto& item : obj_) order.push_back(&item);
            if (sortKeys) {
                std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
                    return a->first < b->first;
                });
            }
            out.push_back('{');
            for (size_t i = 0; i < order.size(); ++i) {
                if (i) out.push_back(',');
                newline(out, indent, level + 1);
                escape(out, order[i]->first);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                order[i]->second.write(out, level + 1, indent, sortKeys);
            }
            newline(out, indent, level);
            out.push_back('}');
            return;
        }
        }
    }

    Type type_ = Type::Null;
    bool bool_ = false;
    int64_t int_ = 0;
    double num_ = 0.0;
    std::string str_;
    Array arr_;
    Object obj_;
};

namespace detail {

inline bool hexValue(char c, uint32_t& out) {
    if (c >= '0' && c <= '9') { out = static_cast<uint32_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<uint32_t>(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<uint32_t>(c - 'A' + 10); return true; }
    return false;
}

inline void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

struct Parser {
    const std::string& text;
    size_t at = 0;
    std::string error;

    bool fail(const char* message) {
        if (error.empty())
            error = message;
        return false;
    }

    void skip() {
        for (;;) {
            while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\r' || text[at] == '\n'))
                ++at;
            if (at + 1 < text.size() && text[at] == '/' && text[at + 1] == '/') {
                at += 2;
                while (at < text.size() && text[at] != '\n') ++at;
                continue;
            }
            if (at + 1 < text.size() && text[at] == '/' && text[at + 1] == '*') {
                at += 2;
                while (at + 1 < text.size() && !(text[at] == '*' && text[at + 1] == '/')) ++at;
                at = at + 1 < text.size() ? at + 2 : text.size();
                continue;
            }
            return;
        }
    }

    bool literal(const char* word) {
        size_t n = 0;
        while (word[n]) ++n;
        if (text.compare(at, n, word) != 0) return fail("invalid literal");
        at += n;
        return true;
    }

    bool string(std::string& out) {
        char quote = text[at++];
        out.clear();
        while (at < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[at++]);
            if (c == static_cast<unsigned char>(quote)) return true;
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (at >= text.size()) return fail("unterminated escape");
            char esc = text[at++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\'': out.push_back('\''); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                auto readHex = [&](uint32_t& value) {
                    if (at + 4 > text.size()) return false;
                    value = 0;
                    for (int k = 0; k < 4; ++k) {
                        uint32_t digit = 0;
                        if (!hexValue(text[at + k], digit)) return false;
                        value = (value << 4) | digit;
                    }
                    at += 4;
                    return true;
                };
                uint32_t cp = 0;
                if (!readHex(cp)) return fail("bad unicode escape");
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t low = 0;
                    if (at + 2 <= text.size() && text[at] == '\\' && text[at + 1] == 'u') {
                        size_t save = at;
                        at += 2;
                        if (readHex(low) && low >= 0xDC00 && low <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        else
                            at = save;
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default: return fail("unknown escape");
            }
        }
        return fail("unterminated string");
    }

    bool number(Value& out) {
        size_t start = at;
        if (at < text.size() && (text[at] == '-' || text[at] == '+')) ++at;
        bool digits = false;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') { ++at; digits = true; }
        bool isFloat = false;
        if (at < text.size() && text[at] == '.') {
            isFloat = true;
            ++at;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9') { ++at; digits = true; }
        }
        if (!digits) return fail("invalid number");
        if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
            isFloat = true;
            ++at;
            if (at < text.size() && (text[at] == '-' || text[at] == '+')) ++at;
            bool expDigits = false;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9') { ++at; expDigits = true; }
            if (!expDigits) return fail("invalid exponent");
        }
        const char* first = text.data() + start;
        const char* last = text.data() + at;
        if (!isFloat) {
            int64_t value = 0;
            auto result = std::from_chars(first, last, value);
            if (result.ec == std::errc{} && result.ptr == last) {
                out = Value(value);
                return true;
            }
        }
        double value = 0;
        auto result = std::from_chars(first, last, value);
        if (result.ec != std::errc{} || result.ptr != last) return fail("number out of range");
        out = Value(value);
        return true;
    }

    bool value(int depth, Value& out) {
        if (depth > 64) return fail("nesting too deep");
        skip();
        if (at >= text.size()) return fail("unexpected end of input");
        char c = text[at];
        switch (c) {
        case '{': {
            ++at;
            Value object = Value::object();
            skip();
            if (at < text.size() && text[at] == '}') {
                ++at;
                out = std::move(object);
                return true;
            }
            for (;;) {
                skip();
                if (at < text.size() && text[at] == '}') {
                    ++at;
                    out = std::move(object);
                    return true;
                }
                std::string key;
                if (at < text.size() && (text[at] == '"' || text[at] == '\'')) {
                    if (!string(key)) return false;
                } else {
                    size_t begin = at;
                    while (at < text.size()) {
                        unsigned char k = static_cast<unsigned char>(text[at]);
                        if (!(std::isalnum(k) || k == '_' || k == '$' || k == '-')) break;
                        ++at;
                    }
                    if (at == begin) return fail("expected object key");
                    key = text.substr(begin, at - begin);
                }
                skip();
                if (at >= text.size() || text[at] != ':') return fail("expected ':'");
                ++at;
                Value item;
                if (!value(depth + 1, item)) return false;
                object[key] = std::move(item);
                skip();
                if (at < text.size() && text[at] == ',') {
                    ++at;
                    continue;
                }
                if (at < text.size() && text[at] == '}') {
                    ++at;
                    out = std::move(object);
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        case '[': {
            ++at;
            Value array = Value::array();
            skip();
            if (at < text.size() && text[at] == ']') {
                ++at;
                out = std::move(array);
                return true;
            }
            for (;;) {
                skip();
                if (at < text.size() && text[at] == ']') {
                    ++at;
                    out = std::move(array);
                    return true;
                }
                Value item;
                if (!value(depth + 1, item)) return false;
                array.push(std::move(item));
                skip();
                if (at < text.size() && text[at] == ',') {
                    ++at;
                    continue;
                }
                if (at < text.size() && text[at] == ']') {
                    ++at;
                    out = std::move(array);
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        case '"':
        case '\'': {
            std::string s;
            if (!string(s)) return false;
            out = Value(std::move(s));
            return true;
        }
        case 't':
            if (!literal("true")) return false;
            out = Value(true);
            return true;
        case 'f':
            if (!literal("false")) return false;
            out = Value(false);
            return true;
        case 'n':
            if (!literal("null")) return false;
            out = Value();
            return true;
        default:
            return number(out);
        }
    }
};

} // namespace detail

inline bool parse(const std::string& text, Value& out, std::string* error = nullptr) {
    detail::Parser parser{text};
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
        parser.at = 3;
    Value result;
    bool ok = parser.value(0, result);
    if (ok) {
        parser.skip();
        if (parser.at != text.size()) {
            parser.error = "trailing characters";
            ok = false;
        }
    }
    if (!ok) {
        if (error) *error = parser.error.empty() ? "invalid JSON" : parser.error;
        return false;
    }
    out = std::move(result);
    return true;
}

// Returns the input when it is well-formed UTF-8, otherwise an empty string.
// Mirrors +[NSString stringWithUTF8String:] returning nil for invalid bytes.
inline bool validUtf8(const std::string& text) {
    size_t i = 0;
    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t extra = 0;
        uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; }
        else return false;
        if (i + extra >= text.size()) return false;
        for (size_t k = 1; k <= extra; ++k) {
            unsigned char n = static_cast<unsigned char>(text[i + k]);
            if ((n & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (n & 0x3F);
        }
        if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) || (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += extra + 1;
    }
    return true;
}

inline std::string utf8(const std::string& text) {
    return validUtf8(text) ? text : std::string{};
}

inline size_t utf16Length(const std::string& text) {
    size_t units = 0;
    for (size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        size_t extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
        units += extra == 3 ? 2 : 1;
        i += extra + 1;
    }
    return units;
}

} // namespace json
