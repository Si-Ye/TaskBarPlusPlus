#pragma once
#include "PluginInterface.h"

//内置的显示的项目
enum DisplayItem
{
    TDI_UP,
    TDI_DOWN,
    TDI_CPU,
    TDI_MEMORY,
    TDI_GPU_USAGE,
    TDI_CPU_TEMP,
    TDI_GPU_TEMP,
    TDI_HDD_TEMP,
    TDI_MAIN_BOARD_TEMP,
    TDI_HDD_USAGE,
    TDI_TOTAL_SPEED,
    TDI_CPU_FREQ,
    TDI_TODAY_TRAFFIC,
    TDI_MEMORY_TEMP,
    // Keep the persisted upstream bit numbers and the optional helper separate.
    TDI_VRAM_USED, TDI_VRAM_TOTAL, TDI_CPU_POWER, TDI_GPU_POWER,
    TDI_SENSOR_CPU_TEMP, TDI_SENSOR_GPU_TEMP, TDI_SENSOR_DISK_TEMP, TDI_ACPI_ZONE,
    TDI_DISK_READ, TDI_DISK_WRITE
};

enum class ReadingUnit { Memory, Power, Temperature, Throughput };
struct SensorField
{
    DisplayItem item;
    const char* metric;
    const wchar_t* title;
    const wchar_t* label;
    const wchar_t* key;
    ReadingUnit unit;
};

inline constexpr SensorField SensorFields[] = {
    {TDI_VRAM_USED, "gpu.vram_used_mb", L"已用显存（所有显卡）", L"显存 ", L"vram_used_label", ReadingUnit::Memory},
    {TDI_VRAM_TOTAL, "gpu.vram_total_mb", L"总显存（所有显卡）", L"总显存 ", L"vram_total_label", ReadingUnit::Memory},
    {TDI_CPU_POWER, "cpu.power_w", L"CPU 封装功耗", L"CPU ", L"cpu_power_label", ReadingUnit::Power},
    {TDI_GPU_POWER, "gpu.power_w", L"GPU 整板功耗", L"GPU ", L"gpu_power_label", ReadingUnit::Power},
    {TDI_SENSOR_CPU_TEMP, "cpu.temperature_c", L"CPU 封装温度", L"CPU ", L"sensor_cpu_label", ReadingUnit::Temperature},
    {TDI_SENSOR_GPU_TEMP, "gpu.temperature_c", L"GPU 核心温度", L"GPU ", L"sensor_gpu_label", ReadingUnit::Temperature},
    {TDI_SENSOR_DISK_TEMP, "disk.temperature_c", L"硬盘温度", L"硬盘 ", L"sensor_disk_label", ReadingUnit::Temperature},
    {TDI_ACPI_ZONE, "thermal.acpi_zone_max_c", L"ACPI 热区最高温度", L"热区 ", L"acpi_zone_label", ReadingUnit::Temperature},
    {TDI_DISK_READ, "disk.read_bytes_per_sec", L"硬盘读取速度", L"读 ", L"disk_read_label", ReadingUnit::Throughput},
    {TDI_DISK_WRITE, "disk.write_bytes_per_sec", L"硬盘写入速度", L"写 ", L"disk_write_label", ReadingUnit::Throughput},
};

inline const SensorField* SensorFieldFor(DisplayItem item)
{
    for (const auto& field : SensorFields)
        if (field.item == item) return &field;
    return nullptr;
}

//所有内置显示项目的集合
const std::set<DisplayItem> AllDisplayItems
{
    TDI_UP, TDI_DOWN, TDI_CPU, TDI_MEMORY, TDI_GPU_USAGE
#ifndef WITHOUT_TEMPERATURE
    , TDI_CPU_TEMP, TDI_GPU_TEMP, TDI_HDD_TEMP, TDI_MAIN_BOARD_TEMP, TDI_MEMORY_TEMP
#endif
    , TDI_HDD_USAGE, TDI_CPU_FREQ, TDI_TOTAL_SPEED, TDI_TODAY_TRAFFIC
    , TDI_VRAM_USED, TDI_VRAM_TOTAL, TDI_CPU_POWER, TDI_GPU_POWER,
    TDI_SENSOR_CPU_TEMP, TDI_SENSOR_GPU_TEMP, TDI_SENSOR_DISK_TEMP, TDI_ACPI_ZONE,
    TDI_DISK_READ, TDI_DISK_WRITE
};

//显示的项目
class CommonDisplayItem
{
public:
    CommonDisplayItem() {}
    CommonDisplayItem(DisplayItem item);
    CommonDisplayItem(IPluginItem* item);

    bool operator<(const CommonDisplayItem&) const;
    bool operator==(const CommonDisplayItem&) const;

    //是否为插件项目
    bool IsPlugin() const;

    //获取内置的显示项目
    DisplayItem ItemType() const;

    //获取插件显示项目
    IPluginItem* PluginItem() const;

    //获取显示项目的名称
    CString GetItemName() const;

    //获取一个显示项目的默认显示文本
    std::wstring DefaultString(bool is_main_window) const;

    //获取一个显示项目的显示文本保存在ini文件中的key的名称
    const wchar_t* GetItemIniKeyName() const;

    /**
     * @brief   获取一个显示项目的数值文本
     * @param   is_main_window 如果为true则为主窗口，否则为任务栏窗口
     * @return  显示的文本
     */
    CString GetItemValueText(bool is_main_window) const;

    /**
     * @brief   获取一个显示项目的数值示例文本
     * @param   is_main_window 如果为true则为主窗口，否则为任务栏窗口
     * @return  示例文本
     */
    CString GetItemValueSampleText(bool is_main_window) const;

    //是否在任务栏中独占双行
    bool IsDoubleLineExclusive() const;

private:
    bool is_plugin{};           //是否为插件项目
    DisplayItem item_type{};    //内置的显示项目
    IPluginItem* plugin_item{}; //插件显示项目
};


class DisplayItemSet
{
public:
    DisplayItemSet(){}
    DisplayItemSet(std::initializer_list<DisplayItem> items);

    void Add(DisplayItem item);
    void Remove(DisplayItem item);
    bool Contains(DisplayItem item) const;

    int ToInt() const;
    void FromInt(int value);
    bool IsEmpty() const;

private:
    std::set<DisplayItem> data;
};
