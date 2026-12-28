#pragma once
#include "TaskBarDlg.h"
class CWin11TaskbarDlg :
    public CTaskBarDlg
{
public:
    ~CWin11TaskbarDlg() override;

private:
    // 通过 CTaskBarDlg 继承
    void InitTaskbarWnd() override;
    virtual void AdjustTaskbarWndPos(bool force_adjust) override;
    void ResetTaskbarPos() override;
    virtual HWND GetParentHwnd() override;

    HWND m_hNotify{};     //任务栏通知区域的句柄
    HWND m_hStart{};      //开始按钮的句柄
    CRect m_rcNotify{ 0, 0, 0, 0 };   //任务栏通知区域的矩形区域
    CRect m_rcStart{ 0, 0, 0, 0 };     //开始按钮的矩形区域
    int m_last_notify_left{};
    int m_last_notify_width{};
    int m_last_start_pos{};
    int m_last_start_height{};

    // 任务栏安全布局：子窗口几何探测（带 TTL 缓存，探测失败保留旧值直到过期）
    bool ProbeTaskbarGeometry(bool force_refresh, taskbar_core::TaskbarGeometry& geometry) override;
    bool IsTaskbarGeometryExpired() const override;
    void RefreshTaskbarProbe(uint64_t now, bool find_missing = true);

    HWINEVENTHOOK m_taskbar_event_hook{};
    uint64_t m_last_probe_event{};
    uint64_t m_last_probe_search_ms{};

    taskbar_core::ProbeCachePolicy m_probe_cache{};
    bool m_probe_usable{ false };
    HWND m_probeNotify{};
    HWND m_probeStart{};
    HWND m_probeTasklist{};
    HWND m_probeSearch{};
    HWND m_probeWidgets{};
    CRect m_probeRcNotify{ 0, 0, 0, 0 };
    CRect m_probeRcStart{ 0, 0, 0, 0 };
    CRect m_probeRcTasklist{ 0, 0, 0, 0 };
    CRect m_probeRcSearch{ 0, 0, 0, 0 };
    CRect m_probeRcWidgets{ 0, 0, 0, 0 };

    // 通过 CTaskBarDlg 继承
    void CheckTaskbarOnTopOrBottom() override;

};
