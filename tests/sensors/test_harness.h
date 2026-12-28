#pragma once

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace tm_test {

inline int& FailureCount() {
    static int failures = 0;
    return failures;
}

struct TestCase {
    const char* name;
    void (*fn)();
};

inline void RunAll(const std::vector<TestCase>& tests, const char* suite) {
    int failed_tests = 0;
    for (const auto& test : tests) {
        const int before = FailureCount();
        std::printf("[ RUN  ] %s.%s\n", suite, test.name);
        test.fn();
        const bool passed = FailureCount() == before;
        std::printf("[ %s ] %s.%s\n", passed ? " OK " : "FAIL", suite, test.name);
        if (!passed) {
            ++failed_tests;
        }
    }
    std::printf("%s: %zu tests, %d failed, %d checks failed\n", suite, tests.size(),
                failed_tests, FailureCount());
}

template <typename A, typename B>
void CheckEq(const A& left, const B& right, const char* left_text, const char* right_text,
             const char* file, int line) {
    if (left == right) {
        return;
    }
    ++FailureCount();
    std::ostringstream message;
    message << left_text << " == " << right_text << "  (actual " << left << " vs " << right << ")";
    std::printf("  FAIL %s:%d: %s\n", file, line, message.str().c_str());
}

template <typename A, typename B>
void CheckGe(const A& left, const B& right, const char* left_text, const char* right_text,
             const char* file, int line) {
    if (left >= right) {
        return;
    }
    ++FailureCount();
    std::ostringstream message;
    message << left_text << " >= " << right_text << "  (actual " << left << " vs " << right << ")";
    std::printf("  FAIL %s:%d: %s\n", file, line, message.str().c_str());
}

template <typename A, typename B>
void CheckLe(const A& left, const B& right, const char* left_text, const char* right_text,
             const char* file, int line) {
    if (left <= right) {
        return;
    }
    ++FailureCount();
    std::ostringstream message;
    message << left_text << " <= " << right_text << "  (actual " << left << " vs " << right << ")";
    std::printf("  FAIL %s:%d: %s\n", file, line, message.str().c_str());
}

}  // namespace tm_test

#define TM_CHECK(condition)                                                     \
    do {                                                                        \
        if (!(condition)) {                                                     \
            ++tm_test::FailureCount();                                          \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);  \
        }                                                                       \
    } while (0)

#define TM_CHECK_EQ(left, right) \
    tm_test::CheckEq((left), (right), #left, #right, __FILE__, __LINE__)
#define TM_CHECK_GE(left, right) \
    tm_test::CheckGe((left), (right), #left, #right, __FILE__, __LINE__)
#define TM_CHECK_LE(left, right) \
    tm_test::CheckLe((left), (right), #left, #right, __FILE__, __LINE__)
