#pragma once
#include <Pdh.h>
#include <PdhMsg.h>
#include "PdhQuery.h"

class CPdhCpuFreq : public CPdhQuery
{
public:
    CPdhCpuFreq();

    // 调用此函数获取CPU频率。
    // 注意：第二次调用此函数开始才能获取到值，两次调用的时间不应过短，最好大于200毫秒
    bool GetCpuFreq(float& freq);
    void Release() override;

private:
    // 首次需要时再查询CPU最大频率
    void QueryMaxCpuFreq();

private:
    float max_cpu_freq = 0;
};
