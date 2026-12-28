// Json.cpp
#include "Json.h"
#include "TextUtil.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstdio>

namespace tbpp {

const JsonValue* JsonValue::find(const std::wstring& key) const
{
    if (type != Type::Object) return nullptr;
    for (const auto& kv : objectValue) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

namespace {

class Parser {
public:
    Parser(const std::wstring& text, int maxDepth) : s_(text), maxDepth_(maxDepth) {}

    bool parse(JsonValue& out, std::wstring& err)
    {
        skipWs();
        if (!parseValue(out, 0, err)) return false;
        skipWs();
        if (pos_ != s_.size()) {
            err = L"JSON 末尾存在多余内容";
            return false;
        }
        return true;
    }

private:
    const std::wstring& s_;
    size_t pos_ = 0;
    int maxDepth_;

    void skipWs()
    {
        while (pos_ < s_.size()) {
            wchar_t c = s_[pos_];
            if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') ++pos_;
            else break;
        }
    }

    bool fail(std::wstring& err, const wchar_t* msg)
    {
        wchar_t buf[64];
        swprintf_s(buf, L"（位置 %zu）", pos_);
        err = std::wstring(msg) + buf;
        return false;
    }

    bool parseValue(JsonValue& out, int depth, std::wstring& err)
    {
        if (depth > maxDepth_) return fail(err, L"JSON 嵌套过深");
        if (pos_ >= s_.size()) return fail(err, L"JSON 意外结束");
        wchar_t c = s_[pos_];
        if (c == L'{') return parseObject(out, depth, err);
        if (c == L'[') return parseArray(out, depth, err);
        if (c == L'"') {
            out.type = JsonValue::Type::String;
            return parseString(out.stringValue, err);
        }
        if (c == L't') return parseLiteral(L"true", JsonValue::Type::Bool, true, out, err);
        if (c == L'f') return parseLiteral(L"false", JsonValue::Type::Bool, false, out, err);
        if (c == L'n') return parseLiteral(L"null", JsonValue::Type::Null, false, out, err);
        if (c == L'-' || (c >= L'0' && c <= L'9')) return parseNumber(out, err);
        return fail(err, L"JSON 含有无效字符");
    }

    bool parseLiteral(const wchar_t* lit, JsonValue::Type type, bool boolVal, JsonValue& out, std::wstring& err)
    {
        size_t n = wcslen(lit);
        if (s_.compare(pos_, n, lit) != 0) return fail(err, L"JSON 字面量无效");
        pos_ += n;
        out.type = type;
        out.boolValue = boolVal;
        return true;
    }

    bool parseHex4(unsigned int& value, std::wstring& err)
    {
        if (pos_ + 4 > s_.size()) return fail(err, L"Unicode 转义不完整");
        value = 0;
        for (int i = 0; i < 4; ++i) {
            wchar_t c = s_[pos_++];
            unsigned int d;
            if (c >= L'0' && c <= L'9') d = static_cast<unsigned int>(c - L'0');
            else if (c >= L'a' && c <= L'f') d = static_cast<unsigned int>(c - L'a' + 10);
            else if (c >= L'A' && c <= L'F') d = static_cast<unsigned int>(c - L'A' + 10);
            else return fail(err, L"Unicode 转义含非十六进制字符");
            value = (value << 4) | d;
        }
        return true;
    }

    bool parseString(std::wstring& out, std::wstring& err)
    {
        if (pos_ >= s_.size() || s_[pos_] != L'"') return fail(err, L"缺少字符串引号");
        ++pos_;
        out.clear();
        while (true) {
            if (pos_ >= s_.size()) return fail(err, L"字符串未闭合");
            wchar_t c = s_[pos_++];
            if (c == L'"') return true;
            if (c < 0x20) return fail(err, L"字符串包含未转义的控制字符");
            if (c != L'\\') {
                // Raw characters: validate surrogate pairing.
                if (c >= 0xD800 && c <= 0xDBFF) {
                    if (pos_ >= s_.size()) return fail(err, L"字符串包含孤立的代理项");
                    wchar_t lo = s_[pos_];
                    if (!(lo >= 0xDC00 && lo <= 0xDFFF)) return fail(err, L"字符串包含孤立的代理项");
                    out.push_back(c);
                    out.push_back(lo);
                    ++pos_;
                } else if (c >= 0xDC00 && c <= 0xDFFF) {
                    return fail(err, L"字符串包含孤立的代理项");
                } else {
                    out.push_back(c);
                }
                continue;
            }
            if (pos_ >= s_.size()) return fail(err, L"转义序列不完整");
            wchar_t e = s_[pos_++];
            switch (e) {
            case L'"': out.push_back(L'"'); break;
            case L'\\': out.push_back(L'\\'); break;
            case L'/': out.push_back(L'/'); break;
            case L'b': out.push_back(L'\b'); break;
            case L'f': out.push_back(L'\f'); break;
            case L'n': out.push_back(L'\n'); break;
            case L'r': out.push_back(L'\r'); break;
            case L't': out.push_back(L'\t'); break;
            case L'u': {
                unsigned int u = 0;
                if (!parseHex4(u, err)) return false;
                if (u >= 0xD800 && u <= 0xDBFF) {
                    if (pos_ + 1 < s_.size() && s_[pos_] == L'\\' && s_[pos_ + 1] == L'u') {
                        pos_ += 2;
                        unsigned int lo = 0;
                        if (!parseHex4(lo, err)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail(err, L"Unicode 代理对无效");
                        out.push_back(static_cast<wchar_t>(u));
                        out.push_back(static_cast<wchar_t>(lo));
                    } else {
                        return fail(err, L"字符串包含孤立的代理项转义");
                    }
                } else if (u >= 0xDC00 && u <= 0xDFFF) {
                    return fail(err, L"字符串包含孤立的代理项转义");
                } else if (u == 0) {
                    return fail(err, L"字符串包含空字符");
                } else {
                    out.push_back(static_cast<wchar_t>(u));
                }
                break;
            }
            default:
                return fail(err, L"字符串包含无效转义");
            }
        }
    }

    bool parseNumber(JsonValue& out, std::wstring& err)
    {
        size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == L'-') ++pos_;
        if (pos_ >= s_.size()) return fail(err, L"数字不完整");
        if (s_[pos_] == L'0') {
            ++pos_;
            if (pos_ < s_.size() && s_[pos_] >= L'0' && s_[pos_] <= L'9') return fail(err, L"数字含前导零");
        } else if (s_[pos_] >= L'1' && s_[pos_] <= L'9') {
            while (pos_ < s_.size() && s_[pos_] >= L'0' && s_[pos_] <= L'9') ++pos_;
        } else {
            return fail(err, L"数字格式无效");
        }
        bool isInt = true;
        if (pos_ < s_.size() && s_[pos_] == L'.') {
            isInt = false;
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < L'0' || s_[pos_] > L'9') return fail(err, L"小数部分无效");
            while (pos_ < s_.size() && s_[pos_] >= L'0' && s_[pos_] <= L'9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == L'e' || s_[pos_] == L'E')) {
            isInt = false;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < L'0' || s_[pos_] > L'9') return fail(err, L"指数部分无效");
            while (pos_ < s_.size() && s_[pos_] >= L'0' && s_[pos_] <= L'9') ++pos_;
        }
        std::wstring tok = s_.substr(start, pos_ - start);
        out.type = JsonValue::Type::Number;
        out.isInteger = false;
        out.intValue = 0;
        errno = 0;
        wchar_t* endp = nullptr;
        double d = wcstod(tok.c_str(), &endp);
        if (endp == tok.c_str() || !std::isfinite(d)) return fail(err, L"数字超出范围");
        out.numberValue = d;
        if (isInt) {
            // Accumulate manually to detect int64 overflow.
            bool neg = tok[0] == L'-';
            uint64_t acc = 0;
            uint64_t limit = neg ? 9223372036854775808ULL : 9223372036854775807ULL;
            bool overflow = false;
            for (size_t i = neg ? 1 : 0; i < tok.size(); ++i) {
                unsigned int digit = static_cast<unsigned int>(tok[i] - L'0');
                if (acc > (limit - digit) / 10) { overflow = true; break; }
                acc = acc * 10 + digit;
            }
            if (!overflow) {
                out.isInteger = true;
                if (neg) {
                    if (acc == 9223372036854775808ULL) out.intValue = INT64_MIN;
                    else out.intValue = -static_cast<int64_t>(acc);
                } else {
                    out.intValue = static_cast<int64_t>(acc);
                }
            }
        }
        return true;
    }

    bool parseArray(JsonValue& out, int depth, std::wstring& err)
    {
        out.type = JsonValue::Type::Array;
        out.arrayValue.clear();
        ++pos_; // '['
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == L']') { ++pos_; return true; }
        while (true) {
            skipWs();
            JsonValue item;
            if (!parseValue(item, depth + 1, err)) return false;
            out.arrayValue.push_back(std::move(item));
            skipWs();
            if (pos_ >= s_.size()) return fail(err, L"数组未闭合");
            if (s_[pos_] == L',') {
                ++pos_;
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == L']') return fail(err, L"数组含多余的逗号");
                continue;
            }
            if (s_[pos_] == L']') { ++pos_; return true; }
            return fail(err, L"数组缺少逗号或右括号");
        }
    }

    bool parseObject(JsonValue& out, int depth, std::wstring& err)
    {
        out.type = JsonValue::Type::Object;
        out.objectValue.clear();
        ++pos_; // '{'
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == L'}') { ++pos_; return true; }
        while (true) {
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != L'"') return fail(err, L"对象的键必须是字符串");
            std::wstring key;
            if (!parseString(key, err)) return false;
            for (const auto& kv : out.objectValue) {
                if (kv.first == key) return fail(err, L"对象包含重复的键");
            }
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != L':') return fail(err, L"对象缺少冒号");
            ++pos_;
            skipWs();
            JsonValue val;
            if (!parseValue(val, depth + 1, err)) return false;
            out.objectValue.emplace_back(std::move(key), std::move(val));
            skipWs();
            if (pos_ >= s_.size()) return fail(err, L"对象未闭合");
            if (s_[pos_] == L',') {
                ++pos_;
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == L'}') return fail(err, L"对象含多余的逗号");
                continue;
            }
            if (s_[pos_] == L'}') { ++pos_; return true; }
            return fail(err, L"对象缺少逗号或右花括号");
        }
    }
};

} // namespace

bool parseJsonText(const std::wstring& text, JsonValue& out, std::wstring& err, int maxDepth)
{
    Parser p(text, maxDepth);
    return p.parse(out, err);
}

bool parseJsonUtf8(const std::string& bytes, JsonValue& out, std::wstring& err, int maxDepth)
{
    std::string body = bytes;
    // Strip a single UTF-8 BOM if present.
    if (body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF &&
        static_cast<unsigned char>(body[1]) == 0xBB && static_cast<unsigned char>(body[2]) == 0xBF) {
        body.erase(0, 3);
    }
    std::wstring wide;
    if (!utf8ToWideStrict(body, wide)) {
        err = L"文件不是有效的 UTF-8 编码";
        return false;
    }
    return parseJsonText(wide, out, err, maxDepth);
}

void appendJsonString(std::wstring& out, const std::wstring& s)
{
    out.push_back(L'"');
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        switch (c) {
        case L'"': out += L"\\\""; break;
        case L'\\': out += L"\\\\"; break;
        case L'\b': out += L"\\b"; break;
        case L'\f': out += L"\\f"; break;
        case L'\n': out += L"\\n"; break;
        case L'\r': out += L"\\r"; break;
        case L'\t': out += L"\\t"; break;
        default:
            if (c < 0x20 || c == 0x7F) {
                wchar_t buf[8];
                swprintf_s(buf, L"\\u%04x", static_cast<unsigned int>(c));
                out += buf;
            } else if (c >= 0xD800 && c <= 0xDBFF) {
                if (i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
                    out.push_back(c);
                    out.push_back(s[i + 1]);
                    ++i;
                } else {
                    out += L"\\ufffd";
                }
            } else if (c >= 0xDC00 && c <= 0xDFFF) {
                out += L"\\ufffd";
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back(L'"');
}

} // namespace tbpp
