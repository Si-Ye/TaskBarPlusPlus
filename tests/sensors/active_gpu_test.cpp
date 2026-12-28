// Explicit, optional test for machines meeting the protected display policy.
// Uses the same display checks and sampler as the shipped program. Never
// selects unrestricted collection, prints only state, load and elapsed time.
#include "stdafx.h"
#include "GpuUsage.h"
#include <cstdio>
#include <chrono>
int main() {
    using namespace tm_gpu;
    Subscription sub;
    CPdhGPUUsage gpu;
    if (gpu.Sample(sub) != Idle || gpu.IsInitialized()) return 1;
    sub.Select(Mode::Automatic);
    int valid = 0;
    for (int i = 0; i < 12; ++i) {
        if (i) Sleep(1000);
        auto begin = std::chrono::steady_clock::now();
        int state = gpu.Sample(sub);
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - begin).count();
        std::printf("tick %2d  status/percent %3d  PDH open %d  elapsed %lld us\n",
                    i, state, gpu.IsInitialized(), static_cast<long long>(us));
        std::fflush(stdout);
        if (state == Protected || state == Battery) {
            if (gpu.IsInitialized()) return 2;
            std::puts("SKIP no verified active adapter, PDH closed");
            return 3;
        }
        if (state >= 0 && state <= 100) ++valid;
    }
    sub.Select(Mode::Idle);
    if (gpu.Sample(sub) != Idle || gpu.IsInitialized() || sub.Value() != -1 || valid < 10) return 4;
    std::puts("PASS demand, protected acquisition and immediate release");
}
