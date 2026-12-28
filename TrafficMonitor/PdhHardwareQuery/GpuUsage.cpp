#include "GpuUsage.h"
#include "GpuAggregation.h"

///////////////////////////////////////////////////////////////////////////////////////////
// CPdhGPUUsage 实现
///////////////////////////////////////////////////////////////////////////////////////////
CPdhGPUUsage::CPdhGPUUsage()
: CPdhQuery(_T("\\GPU Engine(*)\\Utilization Percentage"))
{
}

CPdhGPUUsage::~CPdhGPUUsage()
{
}

void CPdhGPUUsage::Release()
{
    CPdhQuery::Release();
    failures = 0;
    lastLoad = 0;
    adapter = readyAt = retryAt = 0;
}

int CPdhGPUUsage::Sample(tm_gpu::Subscription& subscription)
{
    using namespace tm_gpu;
    const auto request = subscription.Get();
    if (request.revision != revision || request.mode == Mode::Idle)
    {
        Release();
        revision = request.revision;
        if (request.mode == Mode::Idle) return Idle;
    }
    const auto now = GetTickCount64();
    if (now < retryAt) return request.value;
    auto publish = [&](int value) -> int {
        if (subscription.Publish(request, value)) return value;
        Release();
        return Idle;
    };

    if (request.mode == Mode::Automatic)
    {
        const auto route = ActiveDisplay();
        if (!route.adapter)
        {
            Release();
            retryAt = now + 5000;  // cache a refusal only, never an authorization
            return publish(route.reason);
        }
        if (adapter != route.adapter) Release();
        adapter = route.adapter;
    }
    if (subscription.Get().revision != revision)
    {
        Release();
        return Idle;
    }
    if (!IsInitialized())
    {
        if (!Initialize())
        {
            retryAt = now + 5000;
            return publish(Unavailable);
        }
        readyAt = GetTickCount64() + 150;
        return publish(Warming);
    }
    if (now < readyAt) return Warming;
    std::vector<CounterValueItem> items;
    double load{};
    if (!QueryValues(items) || !BusiestEngine(items,
        [](const CounterValueItem& item) -> const std::wstring& { return item.name; }, load, adapter))
    {
        if (++failures >= 3)
        {
            Release();
            retryAt = now + 5000;
        }
        return publish(Unavailable);
    }
    failures = 0;
    lastLoad = load;
    return publish(static_cast<int>(load + 0.5));
}
