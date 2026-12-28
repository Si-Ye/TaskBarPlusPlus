// Json.h - small strict JSON parser + string escaper used for import/export.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tbpp {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolValue = false;
    double numberValue = 0.0;
    bool isInteger = false;
    int64_t intValue = 0;
    std::wstring stringValue;
    std::vector<JsonValue> arrayValue;
    std::vector<std::pair<std::wstring, JsonValue>> objectValue;

    const JsonValue* find(const std::wstring& key) const;
};

// Parses UTF-8 JSON bytes. Rejects invalid UTF-8, duplicate object keys,
// trailing content, lone surrogate escapes, unescaped control characters,
// integers outside int64 range (for fields that need integers), and nesting
// deeper than maxDepth.
bool parseJsonUtf8(const std::string& bytes, JsonValue& out, std::wstring& err, int maxDepth = 48);

// Parses a JSON document held as UTF-16 text (already decoded).
bool parseJsonText(const std::wstring& text, JsonValue& out, std::wstring& err, int maxDepth = 48);

// Appends a JSON string literal (with surrounding quotes) to out.
void appendJsonString(std::wstring& out, const std::wstring& s);

} // namespace tbpp
