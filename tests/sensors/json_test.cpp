#include "SensorJson.h"
#include "test_harness.h"

#include <string>

using namespace tm_sensors;

namespace {

void TestRoundTrip() {
    JsonValue root = JsonValue::MakeObject();
    root.Set("int", JsonValue::MakeInt(42));
    root.Set("negative", JsonValue::MakeInt(-7));
    root.Set("big", JsonValue::MakeInt(9007199254740993LL));
    root.Set("double", JsonValue::MakeNumber(1.25));
    root.Set("yes", JsonValue::MakeBool(true));
    root.Set("no", JsonValue::MakeBool(false));
    root.Set("nothing", JsonValue::MakeNull());
    root.Set("text", JsonValue::MakeString(std::string("a\"b\\c\n\tline")));
    JsonValue array = JsonValue::MakeArray();
    array.Push(JsonValue::MakeInt(1));
    array.Push(JsonValue::MakeString("two"));
    array.Push(JsonValue::MakeNumber(3.5));
    JsonValue nested = JsonValue::MakeObject();
    nested.Set("inner", JsonValue::MakeBool(true));
    array.Push(nested);
    root.Set("array", array);

    const std::string text = JsonSerialize(root);
    JsonValue parsed;
    std::string error;
    TM_CHECK(ParseJson(text, parsed, error));
    if (!error.empty()) {
        std::printf("  parse error: %s\n", error.c_str());
    }
    TM_CHECK(parsed.type == JsonValue::Type::Object);
    const JsonValue* int_value = parsed.Find("int");
    TM_CHECK(int_value != nullptr);
    if (int_value) {
        TM_CHECK(int_value->type == JsonValue::Type::Number);
        TM_CHECK(int_value->is_integer);
        TM_CHECK_EQ(int_value->int_value, 42);
    }
    const JsonValue* negative = parsed.Find("negative");
    TM_CHECK(negative != nullptr && negative->is_integer && negative->int_value == -7);
    const JsonValue* big = parsed.Find("big");
    TM_CHECK(big != nullptr && big->is_integer && big->int_value == 9007199254740993LL);
    const JsonValue* dbl = parsed.Find("double");
    TM_CHECK(dbl != nullptr && dbl->type == JsonValue::Type::Number && !dbl->is_integer &&
             dbl->number_value == 1.25);
    const JsonValue* yes = parsed.Find("yes");
    TM_CHECK(yes != nullptr && yes->type == JsonValue::Type::Bool && yes->bool_value);
    const JsonValue* no = parsed.Find("no");
    TM_CHECK(no != nullptr && no->type == JsonValue::Type::Bool && !no->bool_value);
    const JsonValue* nothing = parsed.Find("nothing");
    TM_CHECK(nothing != nullptr && nothing->type == JsonValue::Type::Null);
    const JsonValue* text_value = parsed.Find("text");
    TM_CHECK(text_value != nullptr && text_value->type == JsonValue::Type::String &&
             text_value->string_value == "a\"b\\c\n\tline");
    const JsonValue* parsed_array = parsed.Find("array");
    TM_CHECK(parsed_array != nullptr && parsed_array->type == JsonValue::Type::Array);
    if (parsed_array) {
        TM_CHECK_EQ(parsed_array->array_value.size(), static_cast<size_t>(4));
        if (parsed_array->array_value.size() == 4) {
            const auto& items = parsed_array->array_value;
            TM_CHECK(items[0].is_integer && items[0].int_value == 1);
            TM_CHECK(items[1].type == JsonValue::Type::String && items[1].string_value == "two");
            TM_CHECK(items[2].type == JsonValue::Type::Number && items[2].number_value == 3.5);
            const JsonValue* inner = items[3].Find("inner");
            TM_CHECK(inner != nullptr && inner->type == JsonValue::Type::Bool && inner->bool_value);
        }
    }
}

void TestUnicodeEscapes() {
    JsonValue parsed;
    std::string error;
    TM_CHECK(ParseJson("{\"zh\":\"\\u4e2d\\u6587\",\"emoji\":\"\\ud83d\\ude00\"}", parsed, error));
    const JsonValue* zh = parsed.Find("zh");
    TM_CHECK(zh != nullptr && zh->type == JsonValue::Type::String);
    if (zh) {
        TM_CHECK(zh->string_value == std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    }
    const JsonValue* emoji = parsed.Find("emoji");
    TM_CHECK(emoji != nullptr && emoji->type == JsonValue::Type::String);
    if (emoji) {
        TM_CHECK(emoji->string_value == std::string("\xF0\x9F\x98\x80"));
    }

    JsonValue lone;
    std::string lone_error;
    TM_CHECK(!ParseJson("{\"bad\":\"\\ud83d\"}", lone, lone_error));
    TM_CHECK(!lone_error.empty());
}

void TestInvalidDocuments() {
    const char* invalid[] = {
        "",
        "{",
        "{\"a\":}",
        "{\"a\":1} trailing",
        "[1,2,]",
        "{\"a\":1,}",
        "tru",
        "\"unterminated",
        "\"bad\\escape\"",
        "{\"a\":01}",
        "{\"a\":1",
        "[",
        "{\"a\" 1}",
    };
    for (const char* text : invalid) {
        JsonValue parsed;
        std::string error;
        const bool ok = ParseJson(text, parsed, error);
        if (ok) {
            std::printf("  unexpectedly parsed: %s\n", text);
        }
        TM_CHECK(!ok);
        TM_CHECK(!error.empty());
    }
}

void TestEmptyContainers() {
    JsonValue parsed;
    std::string error;
    TM_CHECK(ParseJson("{\"arr\":[],\"obj\":{}}", parsed, error));
    const JsonValue* arr = parsed.Find("arr");
    const JsonValue* obj = parsed.Find("obj");
    TM_CHECK(arr != nullptr && arr->type == JsonValue::Type::Array && arr->array_value.empty());
    TM_CHECK(obj != nullptr && obj->type == JsonValue::Type::Object && obj->object_value.empty());
}

void TestNonFiniteNumbersAreRejected() {
    JsonValue parsed;
    std::string error;
    TM_CHECK(!ParseJson("{\"x\":1e999}", parsed, error));
}

}  // namespace

int main() {
    const std::vector<tm_test::TestCase> tests = {
        {"RoundTrip", TestRoundTrip},
        {"UnicodeEscapes", TestUnicodeEscapes},
        {"InvalidDocuments", TestInvalidDocuments},
        {"EmptyContainers", TestEmptyContainers},
        {"NonFiniteNumbersAreRejected", TestNonFiniteNumbersAreRejected},
    };
    tm_test::RunAll(tests, "json");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}
