#include "PluginInterface.h"
#include <limits>
#include <string>
#include <windows.h>
#ifndef FAULT_MODE
#define FAULT_MODE 0
#endif
namespace
{
class Item final : public IPluginItem
{
  public:
    bool draw = false;
    bool taskbar = false;
    std::wstring value = L"initial";
    const wchar_t *GetItemName() const override
    {
        return draw ? L"Canvas" : L"Value";
    }
    const wchar_t *GetItemId() const override
    {
        return FAULT_MODE == 5 ? L"same" : draw ? L"synthetic.canvas" : L"synthetic.value";
    }
    const wchar_t *GetItemLableText() const override
    {
        return L"Test:";
    }
    const wchar_t *GetItemValueText() const override
    {
        return value.c_str();
    }
    const wchar_t *GetItemValueSampleText() const override
    {
        return L"0000000000";
    }
    bool IsCustomDraw() const override
    {
        return draw;
    }
    int GetItemWidth() const override
    {
        return FAULT_MODE == 6 ? 50000 : 64;
    }
    int GetItemWidthEx(void *hdc) const override
    {
        SIZE size{};
        GetTextExtentPoint32W((HDC)hdc, L"AAAA", 4, &size);
        return size.cx;
    }
    int IsDoubleLineExclusive() const override
    {
        return draw ? 1 : 0;
    }
    int IsDrawResourceUsageGraph() const override
    {
        return 1;
    }
    float GetResourceUsageGraphValue() const override
    {
        return .75f;
    }
    void DrawItem(void *hdc, int x, int y, int w, int h, bool) override
    {
        if (FAULT_MODE == 8)
            RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        RECT r{x, y, x + w, y + h};
        value = taskbar ? L"taskbar-frame" : L"main-frame";
        HBRUSH b = CreateSolidBrush(taskbar ? RGB(244, 135, 61) : RGB(13, 77, 199));
        FillRect((HDC)hdc, &r, b);
        DeleteObject(b);
    }
    bool DrawItemEx(IPluginDrawer *drawer, int x, int y, int, int, bool) override
    {
        drawer->FillRect(x, y, 8, 8, RGB(7, 211, 23));
        return true;
    }
    int OnMouseEvent(MouseEventType, int, int, void *, int) override
    {
        value = L"mouse";
        return 1;
    }
    int OnKeboardEvent(int, bool, bool, bool, void *, int) override
    {
        value = L"keyboard";
        return 1;
    }
};
class Plugin final : public ITMPlugin
{
    Item text_, draw_;
    ITrafficMonitor *host_{};
    unsigned counter_{};
    bool checked_{};
    std::wstring resource_;

  public:
    Plugin()
    {
        draw_.draw = true;
    }
    int GetAPIVersion() const override
    {
        return FAULT_MODE == 7 ? 2 : 8;
    }
    IPluginItem *GetItem(int i) override
    {
        return i == 0 ? &text_ : i == 1 ? &draw_ : nullptr;
    }
    void OnMonitorInfo(const MonitorInfo &info) override
    {
        text_.value = L"monitor:" + std::to_wstring(info.cpu_usage);
    }
    void OnInitialize(ITrafficMonitor *host) override
    {
        host_ = host;
        if (FAULT_MODE == 1)
            RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        if (FAULT_MODE == 2)
            Sleep(INFINITE);
        resource_ = host_->GetStringRes(L"SYNTHETIC_RESOURCE", L"text");
    }
    void DataRequired() override
    {
        if (FAULT_MODE == 3)
            RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        if (FAULT_MODE == 4)
            Sleep(INFINITE);
        text_.value = L"sample:" + std::to_wstring(++counter_) + L":cpu=" +
                      std::to_wstring(host_ ? int(host_->GetMonitorValue(ITrafficMonitor::MI_CPU)) : 73) +
                      L":formatted=" + (host_ ? host_->GetMonitorValueString(ITrafficMonitor::MI_CPU) : L"legacy");
    }
    const wchar_t *GetInfo(PluginInfoIndex i) override
    {
        return i == TMI_NAME ? L"Synthetic" : i == TMI_VERSION ? L"1.2" : L"owned test plugin";
    }
    const wchar_t *GetTooltipInfo() override
    {
        static std::wstring tooltip;
        tooltip = L"isolated synthetic tooltip resource=" + resource_;
        return tooltip.c_str();
    }
    void OnExtenedInfo(ExtendedInfoIndex i, const wchar_t *value) override
    {
        if (i == EI_LABEL_TEXT_COLOR)
            text_.value = value;
        if (i == EI_DRAW_TASKBAR_WND)
            draw_.taskbar = std::wstring(value) == L"1";
        if (i == EI_VALUE_TEXT_COLOR && std::wstring(value) == L"barrier")
            Sleep(120);
    }
    OptionReturn ShowOptionsDialog(void *) override
    {
        if (FAULT_MODE == 9)
            return OR_OPTION_NOT_PROVIDED;
        if (FAULT_MODE == 10)
            RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        if (FAULT_MODE == 11)
            Sleep(INFINITE);
        text_.value = L"options";
        return OR_OPTION_CHANGED;
    }
    int GetCommandCount() override
    {
        return 1;
    }
    const wchar_t *GetCommandName(int) override
    {
        return L"Toggle";
    }
    void OnPluginCommand(int, void *, void *) override
    {
        checked_ = !checked_;
        text_.value = L"command";
        if (host_)
            host_->ShowNotifyMessage(L"synthetic notice");
    }
    int IsCommandChecked(int) override
    {
        return checked_;
    }
};
Plugin plugin;
} // namespace
extern "C" __declspec(dllexport) ITMPlugin *TMPluginGetInstance()
{
    return &plugin;
}
