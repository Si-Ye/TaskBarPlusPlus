#pragma once
#include "PdhQuery.h"
#include "GpuPolicy.h"

// GPU利用率监控类（首次读取时按需创建PDH查询；可通过Release()主动释放）
class CPdhGPUUsage : public CPdhQuery
{
public:
    CPdhGPUUsage();
    ~CPdhGPUUsage();

    int Sample(tm_gpu::Subscription& subscription);
    double LastLoad() const { return lastLoad; }
    void Release() override;

private:
    uint32_t revision{};
    unsigned failures{};
    double lastLoad{};
    uint64_t adapter{};
    ULONGLONG readyAt{};
    ULONGLONG retryAt{};
};
