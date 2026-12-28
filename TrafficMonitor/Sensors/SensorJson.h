#pragma once
// Minimal, dependency-free JSON reader/writer shared by the sensor helper and
// the host-side worker client. Only what the line protocol needs is supported;
// no third-party library is linked into the helper.

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace tm_sensors {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool bool_value = false;
    double number_value = 0.0;
    int64_t int_value = 0;
    bool is_integer = false;
    std::string string_value;
    std::vector<JsonValue> array_value;
    std::vector<std::pair<std::string, JsonValue>> object_value;

    static JsonValue MakeNull() { return JsonValue(); }

    static JsonValue MakeBool(bool value) {
        JsonValue v;
        v.type = Type::Bool;
        v.bool_value = value;
        return v;
    }

    static JsonValue MakeInt(int64_t value) {
        JsonValue v;
        v.type = Type::Number;
        v.is_integer = true;
        v.int_value = value;
        v.number_value = static_cast<double>(value);
        return v;
    }

    static JsonValue MakeNumber(double value) {
        JsonValue v;
        v.type = Type::Number;
        v.number_value = value;
        return v;
    }

    static JsonValue MakeString(const std::string& value) {
        JsonValue v;
        v.type = Type::String;
        v.string_value = value;
        return v;
    }

    static JsonValue MakeArray() {
        JsonValue v;
        v.type = Type::Array;
        return v;
    }

    static JsonValue MakeObject() {
        JsonValue v;
        v.type = Type::Object;
        return v;
    }

    const JsonValue* Find(const std::string& key) const {
        if (type != Type::Object) {
            return nullptr;
        }
        for (const auto& kv : object_value) {
            if (kv.first == key) {
                return &kv.second;
            }
        }
        return nullptr;
    }

    void Set(const std::string& key, JsonValue value) {
        if (type != Type::Object) {
            type = Type::Object;
            object_value.clear();
        }
        for (auto& kv : object_value) {
            if (kv.first == key) {
                kv.second = std::move(value);
                return;
            }
        }
        object_value.emplace_back(key, std::move(value));
    }

    void Push(JsonValue value) {
        if (type != Type::Array) {
            type = Type::Array;
            array_value.clear();
        }
        array_value.push_back(std::move(value));
    }
};

inline std::string JsonEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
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
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

inline std::string JsonSerialize(const JsonValue& value) {
    switch (value.type) {
    case JsonValue::Type::Null:
        return "null";
    case JsonValue::Type::Bool:
        return value.bool_value ? "true" : "false";
    case JsonValue::Type::Number: {
        if (value.is_integer) {
            return std::to_string(value.int_value);
        }
        if (!std::isfinite(value.number_value)) {
            return "null";
        }
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), value.number_value);
        if (res.ec != std::errc()) {
            return "null";
        }
        return std::string(buf, res.ptr);
    }
    case JsonValue::Type::String:
        return "\"" + JsonEscape(value.string_value) + "\"";
    case JsonValue::Type::Array: {
        std::string out = "[";
        for (size_t i = 0; i < value.array_value.size(); ++i) {
            if (i > 0) out += ",";
            out += JsonSerialize(value.array_value[i]);
        }
        out += "]";
        return out;
    }
    case JsonValue::Type::Object: {
        std::string out = "{";
        for (size_t i = 0; i < value.object_value.size(); ++i) {
            if (i > 0) out += ",";
            out += "\"" + JsonEscape(value.object_value[i].first) + "\":" +
                   JsonSerialize(value.object_value[i].second);
        }
        out += "}";
        return out;
    }
    }
    return "null";
}

namespace detail {

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : text_(text) {}

    bool Parse(JsonValue& out, std::string& error) {
        SkipWhitespace();
        if (!ParseValue(out, 0, error)) {
            return false;
        }
        SkipWhitespace();
        if (pos_ != text_.size()) {
            error = "trailing characters after JSON value";
            return false;
        }
        return true;
    }

private:
    const std::string& text_;
    size_t pos_ = 0;
    static constexpr int kMaxDepth = 32;

    void SkipWhitespace() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool ParseValue(JsonValue& out, int depth, std::string& error) {
        if (depth > kMaxDepth) {
            error = "JSON nesting too deep";
            return false;
        }
        if (pos_ >= text_.size()) {
            error = "unexpected end of JSON";
            return false;
        }
        const char c = text_[pos_];
        switch (c) {
        case '{': return ParseObject(out, depth, error);
        case '[': return ParseArray(out, depth, error);
        case '"': {
            out = JsonValue();
            out.type = JsonValue::Type::String;
            return ParseString(out.string_value, error);
        }
        case 't':
            if (text_.compare(pos_, 4, "true") == 0) {
                pos_ += 4;
                out = JsonValue::MakeBool(true);
                return true;
            }
            error = "invalid literal";
            return false;
        case 'f':
            if (text_.compare(pos_, 5, "false") == 0) {
                pos_ += 5;
                out = JsonValue::MakeBool(false);
                return true;
            }
            error = "invalid literal";
            return false;
        case 'n':
            if (text_.compare(pos_, 4, "null") == 0) {
                pos_ += 4;
                out = JsonValue::MakeNull();
                return true;
            }
            error = "invalid literal";
            return false;
        default:
            if (c == '-' || (c >= '0' && c <= '9')) {
                return ParseNumber(out, error);
            }
            error = "unexpected character in JSON";
            return false;
        }
    }

    bool ParseObject(JsonValue& out, int depth, std::string& error) {
        out = JsonValue::MakeObject();
        ++pos_; // {
        SkipWhitespace();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            SkipWhitespace();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                error = "expected object key";
                return false;
            }
            std::string key;
            if (!ParseString(key, error)) {
                return false;
            }
            SkipWhitespace();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                error = "expected ':' after object key";
                return false;
            }
            ++pos_;
            SkipWhitespace();
            JsonValue value;
            if (!ParseValue(value, depth + 1, error)) {
                return false;
            }
            out.object_value.emplace_back(std::move(key), std::move(value));
            SkipWhitespace();
            if (pos_ >= text_.size()) {
                error = "unterminated object";
                return false;
            }
            if (text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            error = "expected ',' or '}' in object";
            return false;
        }
    }

    bool ParseArray(JsonValue& out, int depth, std::string& error) {
        out = JsonValue::MakeArray();
        ++pos_; // [
        SkipWhitespace();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            SkipWhitespace();
            JsonValue value;
            if (!ParseValue(value, depth + 1, error)) {
                return false;
            }
            out.array_value.push_back(std::move(value));
            SkipWhitespace();
            if (pos_ >= text_.size()) {
                error = "unterminated array";
                return false;
            }
            if (text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            error = "expected ',' or ']' in array";
            return false;
        }
    }

    static int HexValue(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool ParseHex4(uint32_t& value) {
        if (pos_ + 4 > text_.size()) {
            return false;
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = HexValue(text_[pos_ + i]);
            if (h < 0) {
                return false;
            }
            value = (value << 4) | static_cast<uint32_t>(h);
        }
        pos_ += 4;
        return true;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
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

    bool ParseString(std::string& out, std::string& error) {
        out.clear();
        ++pos_; // opening quote
        while (pos_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') {
                return true;
            }
            if (c < 0x20) {
                error = "unescaped control character in string";
                return false;
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= text_.size()) {
                error = "unterminated escape";
                return false;
            }
            const char esc = text_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!ParseHex4(cp)) {
                    error = "invalid \\u escape";
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                        error = "lone high surrogate in string";
                        return false;
                    }
                    pos_ += 2;
                    uint32_t low = 0;
                    if (!ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) {
                        error = "invalid low surrogate in string";
                        return false;
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    error = "lone low surrogate in string";
                    return false;
                }
                AppendUtf8(out, cp);
                break;
            }
            default:
                error = "unsupported escape in string";
                return false;
            }
        }
        error = "unterminated string";
        return false;
    }

    bool ParseNumber(JsonValue& out, std::string& error) {
        const size_t start = pos_;
        if (text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
            error = "invalid number";
            return false;
        }
        if (text_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
        }
        bool is_float = false;
        if (pos_ < text_.size() && text_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                error = "invalid number fraction";
                return false;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                error = "invalid number exponent";
                return false;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
        }
        const std::string token = text_.substr(start, pos_ - start);
        out = JsonValue();
        out.type = JsonValue::Type::Number;
        if (!is_float) {
            int64_t iv = 0;
            const auto res = std::from_chars(token.data(), token.data() + token.size(), iv);
            if (res.ec == std::errc() && res.ptr == token.data() + token.size()) {
                out.is_integer = true;
                out.int_value = iv;
                out.number_value = static_cast<double>(iv);
                return true;
            }
        }
        double dv = 0.0;
        const auto res = std::from_chars(token.data(), token.data() + token.size(), dv);
        if (res.ec != std::errc() || res.ptr != token.data() + token.size() || !std::isfinite(dv)) {
            error = "invalid number value";
            return false;
        }
        out.number_value = dv;
        return true;
    }
};

} // namespace detail

inline bool ParseJson(const std::string& text, JsonValue& out, std::string& error) {
    detail::JsonParser parser(text);
    return parser.Parse(out, error);
}

} // namespace tm_sensors
