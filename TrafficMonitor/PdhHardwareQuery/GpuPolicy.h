#pragma once
#include <atomic>
#include <cstdint>

namespace tm_gpu {

enum class Mode : uint16_t { Idle, Automatic, All };
enum State : int { Idle = -1, Warming = -2, Battery = -3, Protected = -4, Unavailable = -5, Retry = -6 };

inline int PowerBlock(bool available, unsigned line, unsigned saver) {
    if (!available || line > 1 || saver > 1) return Retry;
    return line == 1 && !saver ? 0 : Battery;
}

struct Route {
    uint64_t adapter{};  // zero never grants access
    int reason{Protected};
};

// A PDH wildcard can touch more adapters than its final result includes.
// A positive decision requires a sole physical adapter, already driving
// an available physical output, with corroborating live Windows metadata.
struct DisplayEvidence {
    uint64_t source{}, target{};
    bool active{}, connected{}, physical{}, forced{}, singleAdapter{}, matches{}, powered{};
    Route Decide() const {
        if (!source || source != target || !active || !connected || !physical ||
            forced || !singleAdapter || !matches || !powered)
            return {};
        return {target, Protected};
    }
};

Route ActiveDisplay();

// The UI owns demand and the worker owns sampling. An old answer cannot
// overwrite a cancellation, even after a rapid lock/unlock or monitor change.
class Subscription {
public:
    struct Request {
        uint32_t revision{};
        Mode mode{Mode::Idle};
        int16_t value{Idle};
    };
    static_assert(sizeof(Request) == 8);

    Request Get() const { return current.load(); }
    int Value() const {
        const int v = Get().value;
        return v >= 0 ? v : -1;   // legacy plugins understand one sentinel
    }
    void Select(Mode mode, bool invalidate = false) {
        auto before = Get();
        if (invalidate || before.mode != mode)
            current.store({before.revision + 1, mode, static_cast<int16_t>(mode == Mode::Idle ? Idle : Warming)});
    }
    bool Publish(Request expected, int value) {
        Request result = expected;
        result.value = static_cast<int16_t>(value);
        return current.compare_exchange_strong(expected, result);
    }
private:
    std::atomic<Request> current{Request{}};
};
} // namespace tm_gpu
