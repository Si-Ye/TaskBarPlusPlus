#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../include/PluginInterface.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <windows.h>

namespace tbpp_plugins::ipc
{
constexpr uint32_t kMagic = 0x50425049;
constexpr uint32_t kVersion = 1;
constexpr unsigned kItems = 32, kCommands = 16, kWidth = 512, kHeight = 256;
enum class Op : uint32_t
{
    Refresh,
    Monitor,
    Extended,
    Draw,
    Measure,
    Mouse,
    Keyboard,
    Options,
    Command,
    Stop
};
struct Item
{
    wchar_t name[128]{}, id[128]{}, label[256]{}, value[512]{}, sample[256]{};
    int32_t width{}, width_ex{}, custom{}, graph{}, double_line{};
    float graph_value{};
};
struct Snapshot
{
    uint32_t error{}, api{}, count{}, command_count{};
    wchar_t info[ITMPlugin::TMI_MAX][1024]{}, tooltip[2048]{};
    wchar_t commands[kCommands][256]{};
    int32_t checked[kCommands]{};
    Item items[kItems]{};
    uint64_t notice_sequence{};
    wchar_t notice[1024]{};
};
struct Host
{
    wchar_t version[128]{}, config[32768]{}, memory_label[256]{}, locale[128]{};
    uint32_t language{}, color{};
    int32_t main_dpi{96}, taskbar_dpi{96};
    double values[13]{};
};
struct Request
{
    Op op{};
    uint32_t item{};
    int32_t a{}, b{}, c{}, d{}, flags{}, dark{}, width{}, height{};
    uint32_t foreground{}, background{};
    LOGFONTW font{};
    ITMPlugin::MonitorInfo monitor{};
    wchar_t text[4096]{};
};
struct Shared
{
    uint32_t magic{kMagic}, version{kVersion}, bytes{sizeof(Shared)}, owner_pid{};
    uint64_t cookie{};
    wchar_t plugin[32768]{};
    Host host{};
    Request request{};
    Snapshot snapshot{};
    int32_t result{}, pixel_width{}, pixel_height{};
    volatile LONG callback_pending{};
    int32_t callback_kind{}, callback_item{}, callback_main{};
    wchar_t callback_key[256]{}, callback_section[128]{}, callback_result[4096]{};
    uint32_t pixels[kWidth * kHeight]{};
};
template <size_t N> inline void Copy(wchar_t (&to)[N], const wchar_t *from)
{
    if (!from)
    {
        to[0] = 0;
        return;
    }
    wcsncpy_s(to, from, N - 1);
}
template <size_t N> inline bool Terminated(const wchar_t (&text)[N])
{
    return std::find(text, text + N, wchar_t(0)) != text + N;
}
inline bool Valid(const Snapshot &snapshot)
{
    if (snapshot.api < 1 || snapshot.api > 8 || snapshot.count > kItems || snapshot.command_count > kCommands ||
        !Terminated(snapshot.tooltip) || !Terminated(snapshot.notice))
        return false;
    for (auto &text : snapshot.info)
        if (!Terminated(text))
            return false;
    for (uint32_t i = 0; i < snapshot.count; ++i)
    {
        const auto &item = snapshot.items[i];
        if (!Terminated(item.name) || !Terminated(item.id) || item.id[0] == 0 || !Terminated(item.label) ||
            !Terminated(item.value) || !Terminated(item.sample) || item.width < 0 || item.width > 4096 ||
            item.width_ex < 0 || item.width_ex > 8192 || !std::isfinite(item.graph_value) || item.graph_value < 0 ||
            item.graph_value > 1)
            return false;
        for (uint32_t j = 0; j < i; ++j)
            if (wcscmp(snapshot.items[j].id, item.id) == 0)
                return false;
    }
    for (uint32_t i = 0; i < snapshot.command_count; ++i)
        if (!Terminated(snapshot.commands[i]))
            return false;
    return true;
}
} // namespace tbpp_plugins::ipc
