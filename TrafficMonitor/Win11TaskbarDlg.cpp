#include "stdafx.h"
#include "Win11TaskbarDlg.h"
#include "WindowsSettingHelper.h"
#include <UIAutomation.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace
{
    std::atomic<uint64_t> taskbar_event_version{ 0 };

    int QueryNotificationState()
    {
        using Query = HRESULT(WINAPI*)(int*);
        static const auto query = reinterpret_cast<Query>(
            ::GetProcAddress(::GetModuleHandleW(L"shell32.dll"), "SHQueryUserNotificationState"));
        int result{};
        return query && SUCCEEDED(query(&result)) ? result : 0;
    }

    void CALLBACK TaskbarGeometryEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG, LONG, DWORD, DWORD)
    {
        if (event != EVENT_OBJECT_CREATE && event != EVENT_OBJECT_DESTROY && event != EVENT_OBJECT_SHOW
            && event != EVENT_OBJECT_HIDE && event != EVENT_OBJECT_REORDER && event != EVENT_OBJECT_LOCATIONCHANGE)
            return;
        // 只监听 Shell 任务栏后代，不因 Explorer 文件夹窗口移动而重跑 UIA。
        const HWND root = ::GetAncestor(hwnd, GA_ROOT);
        wchar_t cls[64]{};
        if (::GetClassNameW(root, cls, _countof(cls)) > 0
            && (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0))
            ++taskbar_event_version;
    }

    struct AutomationProbeState
    {
        std::mutex mutex;
        std::condition_variable wake;
        bool running = false;
        bool stop = false;
        bool request = false;
        uint64_t last_start_ms = 0;
        uint64_t last_ok_ms = 0;
        taskbar_core::RetryPolicy retries;
        uint64_t request_generation{};
        bool refresh_pending{};
        HWND presentation_window{};
        uint64_t presentation_until{};
        uint64_t request_event = 0;
        uint64_t result_event = 0;
        HWND request_hwnd{};
        HWND result_hwnd{};
        CRect request_scope{ 0, 0, 0, 0 };
        CRect result_scope{ 0, 0, 0, 0 };
        std::vector<taskbar_core::Rect> occupied;
    };

    std::shared_ptr<AutomationProbeState> AutomationState()
    {
        static const auto state = std::make_shared<AutomationProbeState>();
        return state;
    }

    class AutomationEvents final : public IUIAutomationStructureChangedEventHandler,
        public IUIAutomationPropertyChangedEventHandler
    {
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
        {
            if (result == nullptr)
                return E_POINTER;
            *result = nullptr;
            if (iid == __uuidof(IUnknown) || iid == __uuidof(IUIAutomationStructureChangedEventHandler))
                *result = static_cast<IUIAutomationStructureChangedEventHandler*>(this);
            else if (iid == __uuidof(IUIAutomationPropertyChangedEventHandler))
                *result = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            else
                return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG count = --references;
            if (count == 0)
                delete this;
            return count;
        }
        HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement* sender,
            StructureChangeType, SAFEARRAY*) override
        {
            Notify(sender);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement* sender,
            PROPERTYID, VARIANT) override
        {
            Notify(sender);
            return S_OK;
        }
    private:
        void Notify(IUIAutomationElement* sender)
        {
            int pid = 0;
            // 回调只看所属进程；不读取标题、文本或用户数据，并排除自身移动引发的事件。
            if (sender != nullptr && SUCCEEDED(sender->get_CachedProcessId(&pid))
                && pid == static_cast<int>(::GetCurrentProcessId()))
                return;
            ++taskbar_event_version;
        }
        std::atomic<ULONG> references{ 1 };
    };

    // UIA 对象、注册和注销始终留在同一 MTA 线程；消息环只读取有时限的快照。
    // 事件触发重探测，5秒完整复查是事件丢失的兜底，不逐帧枚举自动化树。
    void AutomationWorker(const std::shared_ptr<AutomationProbeState>& state)
    {
        const HRESULT initialized = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(initialized))
        {
            CComPtr<IUIAutomation> automation;
            try
            {
                HRESULT created = automation.CoCreateInstance(__uuidof(CUIAutomation8));
                if (FAILED(created))
                    created = automation.CoCreateInstance(__uuidof(CUIAutomation));
                if (SUCCEEDED(created))
                {
                    CComQIPtr<IUIAutomation2> timed(automation);
                    if (timed != nullptr)
                    {
                        timed->put_ConnectionTimeout(200);
                        timed->put_TransactionTimeout(300);
                    }
                    CComPtr<IUIAutomationCondition> condition;
                    CComPtr<IUIAutomationCacheRequest> cache;
                    const int types[] = { UIA_ButtonControlTypeId, UIA_SplitButtonControlTypeId,
                        UIA_MenuItemControlTypeId, UIA_CheckBoxControlTypeId, UIA_EditControlTypeId,
                        UIA_ComboBoxControlTypeId, UIA_ListItemControlTypeId, UIA_HyperlinkControlTypeId };
                    bool conditions_ok = true;
                    for (int type : types)
                    {
                        CComPtr<IUIAutomationCondition> single;
                        if (FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, CComVariant(type), &single)))
                        {
                            conditions_ok = false;
                            break;
                        }
                        if (condition == nullptr)
                            condition = single;
                        else
                        {
                            CComPtr<IUIAutomationCondition> combined;
                            if (FAILED(automation->CreateOrCondition(condition, single, &combined)))
                            {
                                conditions_ok = false;
                                break;
                            }
                            condition = combined;
                        }
                    }
                    if (conditions_ok && SUCCEEDED(automation->CreateCacheRequest(&cache)))
                    {
                        cache->AddProperty(UIA_BoundingRectanglePropertyId);
                        cache->AddProperty(UIA_IsOffscreenPropertyId);
                        cache->AddProperty(UIA_ProcessIdPropertyId);
                        CComPtr<IUIAutomationElement> root;
                        CComPtr<AutomationEvents> events;
                        events.Attach(new AutomationEvents());
                        HWND registered_hwnd = nullptr;
                        while (true)
                        {
                            HWND taskbar;
                            CRect scope;
                            uint64_t event_version;
                            uint64_t generation;
                            {
                                std::unique_lock<std::mutex> pending(state->mutex);
                                state->wake.wait(pending, [&]() { return state->stop || state->request; });
                                if (state->stop)
                                    break;
                                taskbar = state->request_hwnd;
                                scope = state->request_scope;
                                event_version = state->request_event;
                                generation = state->request_generation;
                                state->request = false;
                            }
                            // Never call a shell API while holding the cache lock.
                            // Keep a bounded cached presentation state and refresh
                            // it even when no taskbar content is currently drawn.
                            const int shell_state = QueryNotificationState();
                            const bool exclusive = shell_state == 3 &&
                                ::MonitorFromWindow(::GetForegroundWindow(), MONITOR_DEFAULTTONEAREST) ==
                                ::MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
                            {
                                std::lock_guard<std::mutex> publish(state->mutex);
                                if (state->stop) break;
                                if (state->request_hwnd == taskbar && generation == state->request_generation)
                                {
                                    state->presentation_window = taskbar;
                                    state->presentation_until = (shell_state == 4 || exclusive)
                                        ? ::GetTickCount64() + 5500 : 0;
                                }
                            }
                            if (!::IsWindow(taskbar))
                                continue;
                            if (registered_hwnd != taskbar || root == nullptr)
                            {
                                automation->RemoveAllEventHandlers();
                                root.Release();
                                registered_hwnd = nullptr;
                                if (FAILED(automation->ElementFromHandle(taskbar, &root)))
                                    continue;
                                PROPERTYID properties[] = { UIA_BoundingRectanglePropertyId, UIA_IsOffscreenPropertyId };
                                automation->AddStructureChangedEventHandler(root, TreeScope_Subtree, cache,
                                    static_cast<IUIAutomationStructureChangedEventHandler*>(events.p));
                                automation->AddPropertyChangedEventHandlerNativeArray(root, TreeScope_Subtree, cache,
                                    static_cast<IUIAutomationPropertyChangedEventHandler*>(events.p), properties, _countof(properties));
                                registered_hwnd = taskbar;
                            }
                            CComPtr<IUIAutomationElementArray> elements;
                            if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, condition, cache, &elements)))
                            {
                                root.Release();
                                continue;
                            }
                            int count = 0;
                            if (FAILED(elements->get_Length(&count)) || count <= 0 || count > 256)
                                continue;
                            bool ok = true;
                            std::vector<taskbar_core::Rect> rectangles;
                            const taskbar_core::Rect bounds_of_taskbar{ scope.left, scope.top, scope.right, scope.bottom };
                            for (int i = 0; i < count; ++i)
                            {
                                CComPtr<IUIAutomationElement> element;
                                RECT bounds{};
                                BOOL offscreen = TRUE;
                                int pid = 0;
                                if (FAILED(elements->GetElement(i, &element))
                                    || FAILED(element->get_CachedProcessId(&pid))
                                    || FAILED(element->get_CachedIsOffscreen(&offscreen))
                                    || FAILED(element->get_CachedBoundingRectangle(&bounds)))
                                {
                                    ok = false;
                                    break;
                                }
                                if (pid == static_cast<int>(::GetCurrentProcessId()) || offscreen)
                                    continue;
                                taskbar_core::Rect r{ bounds.left, bounds.top, bounds.right, bounds.bottom };
                                if (!r.Intersect(bounds_of_taskbar).IsEmpty())
                                    rectangles.push_back(r);
                            }
                            std::lock_guard<std::mutex> completed(state->mutex);
                            if (ok && !rectangles.empty() && !state->stop && ::IsWindow(taskbar)
                                && generation == state->request_generation)
                            {
                                state->result_hwnd = taskbar;
                                state->result_scope = scope;
                                state->result_event = event_version;
                                state->occupied = std::move(rectangles);
                                state->last_ok_ms = ::GetTickCount64();
                                state->retries.OnSuccess();
                            }
                        }
                    }
                }
            }
            catch (...)
            {
                // UIA 提供者/资源失败不得终止宿主；调用方可继续使用验证过的 Win32 空槽。
            }
            if (automation != nullptr)
                automation->RemoveAllEventHandlers();
            automation.Release();
            ::CoUninitialize();
        }
        std::lock_guard<std::mutex> stopped(state->mutex);
        state->running = false;
    }

    bool ReadAutomationGeometry(HWND taskbar, const CRect& scope, uint64_t now, bool refresh, int ttl_ms, int max_stale_ms,
        std::vector<taskbar_core::Rect>& occupied)
    {
        const auto state = AutomationState();
        const uint64_t event_version = taskbar_event_version.load();
        std::lock_guard<std::mutex> guard(state->mutex);
        if (refresh)
        {
            state->result_hwnd = nullptr;
            state->refresh_pending = true;
        }
        const bool matches = state->result_hwnd == taskbar && state->result_scope == scope;
        const bool changed = !matches || state->result_event != event_version;
        const bool new_target = state->request_hwnd != taskbar || state->request_scope != scope
            || state->request_event != event_version;
        state->stop = false;
        const bool expired = now - state->last_ok_ms >= static_cast<uint64_t>(ttl_ms);
        const bool urgent = new_target || state->refresh_pending;
        // An empty UIA tree is common during Explorer startup and with custom
        // shells. A failed or outstanding probe must not re-run at the 250 ms
        // layout cadence. Bounds changes still force a prompt fresh request.
        if ((urgent || ((changed || expired) && state->retries.CanAttempt(now))) &&
            (state->last_start_ms == 0 || now - state->last_start_ms >= 250))
        {
            if (urgent) state->retries.OnSuccess();
            state->retries.base_delay_ms = 500;
            state->retries.max_delay_ms = min(ttl_ms, 5000);
            state->retries.OnFailure(now);
            state->refresh_pending = false;
            ++state->request_generation;
            state->request_hwnd = taskbar;
            state->request_scope = scope;
            state->request_event = event_version;
            state->request = true;
            state->last_start_ms = now;
            if (!state->running)
            {
                state->running = true;
                try { std::thread(AutomationWorker, state).detach(); }
                catch (...) { state->running = false; }
            }
            state->wake.notify_one();
        }
        if (!matches || changed || now - state->last_ok_ms > static_cast<uint64_t>(max_stale_ms))
            return false;
        occupied = state->occupied;
        return !occupied.empty();
    }

    void StopAutomationGeometry()
    {
        const auto state = AutomationState();
        std::lock_guard<std::mutex> guard(state->mutex);
        state->stop = true;
        state->request = false;
        ++state->request_generation;
        state->request_hwnd = nullptr;
        state->last_start_ms = 0;
        state->refresh_pending = false;
        state->retries.OnSuccess();
        state->result_hwnd = nullptr;
        state->presentation_window = nullptr;
        state->presentation_until = 0;
        state->occupied.clear();
        state->wake.notify_one();
        // 不在 UI 线程等待跨进程提供者。工作线程持有自己的状态，并在 MTA 内注销事件。
    }

    // 在 parent 下按类名递归查找子窗口（深度受限，避免大范围枚举）
    HWND FindChildByClassRecursive(HWND parent, LPCWSTR cls, int max_depth)
    {
        if (parent == NULL || max_depth < 0)
            return NULL;
        HWND child = ::FindWindowEx(parent, NULL, cls, NULL);
        if (child != NULL)
            return child;
        if (max_depth == 0)
            return NULL;
        for (HWND c = ::FindWindowEx(parent, NULL, NULL, NULL); c != NULL; c = ::FindWindowEx(parent, c, NULL, NULL))
        {
            HWND found = FindChildByClassRecursive(c, cls, max_depth - 1);
            if (found != NULL)
                return found;
        }
        return NULL;
    }

    taskbar_core::Rect ToCoreRect(const CRect& rc)
    {
        taskbar_core::Rect r;
        if (rc.IsRectEmpty())
            return r;
        r.left = rc.left;
        r.top = rc.top;
        r.right = rc.right;
        r.bottom = rc.bottom;
        return r;
    }
}

CWin11TaskbarDlg::~CWin11TaskbarDlg()
{
    StopAutomationGeometry();
    if (m_taskbar_event_hook != nullptr)
        ::UnhookWinEvent(m_taskbar_event_hook);
}

void CWin11TaskbarDlg::AdjustTaskbarWndPos(bool force_adjust)
{
    // 安全布局优先接管；未启用或探测不可用时回退到原逻辑
    if (ApplySafeLayout(force_adjust))
        return;

    if (m_rcTaskbar.IsRectEmpty())
        return;

    if (!m_is_secondary_display && (m_hNotify == NULL || !::IsWindow(m_hNotify)))
        m_hNotify = ::FindWindowEx(m_hTaskbar, 0, L"TrayNotifyWnd", NULL);
    if (m_hStart == NULL || !::IsWindow(m_hStart))
        m_hStart = ::FindWindowEx(m_hTaskbar, nullptr, L"Start", NULL);

    if (m_hNotify == NULL || !::GetWindowRect(m_hNotify, m_rcNotify))
        m_rcNotify.SetRectEmpty();
    if (m_hStart == NULL || !::GetWindowRect(m_hStart, m_rcStart))
        m_rcStart.SetRectEmpty();
    else
        m_rcStart.MoveToXY(m_rcStart.left - m_rcTaskbar.left, m_rcStart.top - m_rcTaskbar.top);

    //通知区相对任务栏左边缘的水平位置
    int notify_left = m_rcNotify.IsRectEmpty() ? 0 : (m_rcNotify.left - m_rcTaskbar.left);

    //检查窗口在任务栏中的实际位置/尺寸是否被系统外部改变（例如缩放切换时系统自动移动或缩放子窗口）
    bool wnd_rect_changed = IsWndRectChangedInParent();

    //设置窗口大小
    m_rect.right = m_rect.left + m_window_width;
    m_rect.bottom = m_rect.top + m_window_height;
    if (force_adjust
        || notify_left != m_last_notify_left
        || m_rcNotify.Width() != m_last_notify_width
        || m_rcStart.left != m_last_start_pos
        || m_rcStart.Height() != m_last_start_height
        || wnd_rect_changed)   //如果任务栏通知区、开始按钮或窗口自身位置/尺寸改变了，重新设置任务栏窗口的位置
    {
        m_last_notify_left = notify_left;
        m_last_notify_width = m_rcNotify.Width();
        m_last_start_pos = m_rcStart.left;
        m_last_start_height = m_rcStart.Height();
        //任务窗口显示在右侧时，或者Windows11下任务栏左对齐时
        //（Windows11下，如果任务栏设置为左对齐，即使在“任务栏窗口设置”中设置了任务窗口显示在左边，窗口仍然显示在右边）
        if (!theApp.m_taskbar_data.tbar_wnd_on_left || !CWindowsSettingHelper::IsTaskbarCenterAlign())
        {
            ////靠近任务栏图标的情况
            //if (theApp.m_taskbar_data.tbar_wnd_snap && IsTaskbarCloseToIconEnable(theApp.m_taskbar_data.tbar_wnd_on_left))
            //{
            //    m_rect.MoveToX(m_rcMin.right + 2);
            //}
            ////靠近通知区的情况
            //else
            //{
            //通知区窗口的水平位置
            int notify_x_pos = notify_left;
            //没有获取到通知区位置的情况
            if (notify_x_pos <= 0)
            {
                //Win11副屏没有通知区窗口，这里使用固定的值（88像素的系统时间区域）
                if (m_is_secondary_display)
                    notify_x_pos = m_rcTaskbar.Width() - DPI(88);
                //如果不是副屏，但是仍然没有获取到通知区域的位置，使用配置文件中taskbar_right_space_win11指定的值
                else
                    notify_x_pos = m_rcTaskbar.Width() - DPI(theApp.m_taskbar_data.taskbar_right_space_win11);
            }
            //如果显示了小组件，并且任务栏靠左显示，则留出小组件的位置
            if (theApp.m_taskbar_data.avoid_overlap_with_widgets && CWindowsSettingHelper::IsTaskbarWidgetsBtnShown() && !CWindowsSettingHelper::IsTaskbarCenterAlign())
                m_rect.MoveToX(notify_x_pos - m_rect.Width() + 2 - DPI(theApp.m_taskbar_data.taskbar_left_space_win11));
            else
                m_rect.MoveToX(notify_x_pos - m_rect.Width() + 2);
            //}
        }
        //任务栏窗口显示在左侧时
        else
        {
            //靠近“开始”按钮
            if (theApp.m_taskbar_data.tbar_wnd_snap)
            {
                m_rect.MoveToX(m_rcStart.left - m_rect.Width() - 2);
            }
            //靠近最左侧
            else
            {
                if (CWindowsSettingHelper::IsTaskbarWidgetsBtnShown())
                    m_rect.MoveToX(2 + DPI(theApp.m_taskbar_data.taskbar_left_space_win11));
                else
                    m_rect.MoveToX(2);
            }
        }
        //水平偏移
        m_rect.MoveToX(m_rect.left + DPI(theApp.m_taskbar_data.window_offset_left));
        ////确保水平方向不超出屏幕边界
        //if (m_rect.left < 0)
        //    m_rect.MoveToX(0);
        //if (m_rcTaskbar.Width() > m_rect.Width() && m_rect.right > m_rcTaskbar.Width())
        //    m_rect.MoveToX(m_rcTaskbar.Width() - m_rect.Width());

        //设置任务栏窗口的垂直位置
        //注：这里加上(m_rcTaskbar.Height() - rcStart.Height())用于修正Windows11 build 22621版本后触屏设备任务栏窗口位置不正确的问题。
        //在这种情况下m_rcTaskbar的高度要大于m_rcBar的高度，正常情况下，它们的高度相同
        //但是当任务栏上没有任何图标时，m_rcBar的高度会变为0，因此使用rcStart代替
        int start_height = (m_rcStart.Height() > 0) ? m_rcStart.Height() : m_rcTaskbar.Height();
        m_rect.MoveToY((start_height - m_rect.Height()) / 2 + (m_rcTaskbar.Height() - start_height) + DPI(theApp.m_taskbar_data.window_offset_top));
        ////确保垂直方向不超出屏幕边界
        //if (m_rect.top < 0)
        //    m_rect.MoveToY(0);
        //if (m_rcTaskbar.Height() > m_rect.Height() && m_rect.bottom > m_rcTaskbar.Height())
        //    m_rect.MoveToY(m_rcTaskbar.Height() - m_rect.Height());

        MoveWindow(m_rect);

        //记录本次移动后窗口在任务栏中的实际位置，避免DPI舍入造成的重复触发
        UpdateLastWndRectInParent();
    }
}

void CWin11TaskbarDlg::InitTaskbarWnd()
{
    m_hNotify = ::FindWindowEx(m_hTaskbar, 0, L"TrayNotifyWnd", NULL);
    m_hStart = ::FindWindowEx(m_hTaskbar, nullptr, L"Start", NULL);
    ::GetWindowRect(m_hNotify, m_rcNotify);

    // 复位安全布局的探测缓存与状态
    m_probe_cache = taskbar_core::ProbeCachePolicy{};
    m_probe_usable = false;
    m_layout_state = taskbar_core::LayoutState{};
    m_embed_retry = taskbar_core::RetryPolicy{};
    m_probeNotify = nullptr;
    m_probeStart = nullptr;
    m_probeTasklist = nullptr;
    m_probeSearch = nullptr;
    m_probeWidgets = nullptr;
    m_probeRcNotify.SetRectEmpty();
    m_probeRcStart.SetRectEmpty();
    m_probeRcTasklist.SetRectEmpty();
    m_probeRcSearch.SetRectEmpty();
    m_probeRcWidgets.SetRectEmpty();
    m_last_probe_search_ms = 0;
    m_last_probe_event = taskbar_event_version.load();
    if (m_taskbar_event_hook != nullptr)
        ::UnhookWinEvent(m_taskbar_event_hook);
    DWORD shell_pid = 0;
    ::GetWindowThreadProcessId(m_hTaskbar, &shell_pid);
    m_taskbar_event_hook = shell_pid == 0 ? nullptr : ::SetWinEventHook(EVENT_OBJECT_CREATE,
        EVENT_OBJECT_LOCATIONCHANGE, nullptr, TaskbarGeometryEvent, shell_pid, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    RefreshTaskbarProbe(::GetTickCount64());
}

void CWin11TaskbarDlg::RefreshTaskbarProbe(uint64_t now, bool find_missing)
{
    auto get = [this, find_missing](HWND& cached, LPCWSTR cls, int depth, CRect& rc) -> bool
    {
        if (cached == NULL || !::IsWindow(cached))
            cached = find_missing ? FindChildByClassRecursive(m_hTaskbar, cls, depth) : nullptr;
        if (cached != NULL && ::IsWindow(cached) && ::GetWindowRect(cached, rc) && !rc.IsRectEmpty())
            return true;
        rc.SetRectEmpty();
        return false;
    };

    CRect rc_notify, rc_start, rc_tasklist, rc_search, rc_widgets;
    get(m_probeNotify, L"TrayNotifyWnd", 1, rc_notify);
    get(m_probeStart, L"Start", 1, rc_start);
    get(m_probeTasklist, L"MSTaskSwWClass", 4, rc_tasklist);
    get(m_probeSearch, L"Search", 2, rc_search);
    get(m_probeWidgets, L"Widgets", 2, rc_widgets);
    if (m_probeSearch && !::IsWindowVisible(m_probeSearch)) rc_search.SetRectEmpty();
    if (m_probeWidgets && !::IsWindowVisible(m_probeWidgets)) rc_widgets.SetRectEmpty();
    const bool taskbar_ok = m_hTaskbar != NULL && ::IsWindow(m_hTaskbar) && !m_rcTaskbar.IsRectEmpty();

    // 缓存 HWND，但每拍刷新它们的物理矩形，避免图标/托盘移动后等待完整 TTL。
    if (taskbar_ok)
    {
        m_probeRcNotify = rc_notify;
        m_probeRcStart = rc_start;
        m_probeRcTasklist = rc_tasklist;
        m_probeRcSearch = rc_search;
        m_probeRcWidgets = rc_widgets;
        m_probe_usable = !rc_start.IsRectEmpty();
        m_probe_cache.OnProbeOk(now);
    }
    else
    {
        m_probe_usable = false;
        m_probe_cache.OnProbeFailed();
    }
}

bool CWin11TaskbarDlg::ProbeTaskbarGeometry(bool force_refresh, taskbar_core::TaskbarGeometry& geometry)
{
    const auto& data = theApp.m_taskbar_data;
    int ttl = data.taskbar_probe_ttl_ms;
    if (ttl < 500)
        ttl = 500;
    int max_stale = data.taskbar_probe_max_stale_ms;
    if (max_stale < ttl)
        max_stale = ttl;
    m_probe_cache.ttl_ms = ttl;
    m_probe_cache.max_stale_ms = max_stale;

    const uint64_t now = ::GetTickCount64();
    const uint64_t event = taskbar_event_version.load();
    const bool event_changed = event != m_last_probe_event;
    const bool find_missing = force_refresh || event_changed || now - m_last_probe_search_ms >= static_cast<uint64_t>(ttl);
    const CRect old_notify = m_probeRcNotify, old_start = m_probeRcStart, old_tasklist = m_probeRcTasklist;
    const CRect old_widgets = m_probeRcWidgets, old_search = m_probeRcSearch;
    RefreshTaskbarProbe(now, find_missing);
    if (find_missing)
        m_last_probe_search_ms = now;
    m_last_probe_event = event;
    if (m_rcTaskbar.IsRectEmpty())
        return false;

    geometry.taskbar = ToCoreRect(m_rcTaskbar);
    geometry.notify = ToCoreRect(m_probeRcNotify);
    geometry.start = ToCoreRect(m_probeRcStart);
    geometry.tasklist = ToCoreRect(m_probeRcTasklist);
    geometry.search = ToCoreRect(m_probeRcSearch);
    geometry.widgets = ToCoreRect(m_probeRcWidgets);
    geometry.center_align = CWindowsSettingHelper::IsTaskbarCenterAlign();
    geometry.widgets_shown = CWindowsSettingHelper::IsTaskbarWidgetsBtnShown();
    const bool geometry_changed = old_notify != m_probeRcNotify || old_start != m_probeRcStart ||
        old_tasklist != m_probeRcTasklist || old_widgets != m_probeRcWidgets || old_search != m_probeRcSearch;
    geometry.occupied_valid = ReadAutomationGeometry(m_hTaskbar, m_rcTaskbar, now,
        force_refresh || event_changed || geometry_changed, ttl, max_stale, geometry.occupied);
    {
        const auto state = AutomationState();
        std::lock_guard<std::mutex> guard(state->mutex);
        if (state->presentation_window == m_hTaskbar && state->presentation_until > now)
            return false;
    }
    // A side-by-side TrafficMonitor build can already occupy the left edge.
    // Its native child is not represented as a Shell button in UI Automation.
    HWND other = nullptr;
    while ((other = ::FindWindowExW(m_hTaskbar, other, L"#32770", TASKBAR_WINDOW_NAME)) != nullptr)
    {
        CRect bounds;
        if (other == GetSafeHwnd() || !::IsWindowVisible(other) || !::GetWindowRect(other, bounds)) continue;
        geometry.occupied.push_back(ToCoreRect(bounds));
    }
    if (geometry.occupied_valid)
        return true;

    // UIA 失败/初始化期间仍可使用经过 Win32 锚点验证的空槽。
    // Win11 的 MSTaskSwWClass 可能撑满任务栏，这种容器不能代表应用按钮，
    // 此时只用 Start 之前的区域，并保留配置的小组件安全宽度。
    if (!m_probe_usable)
        return false;
    // While UIA is refreshing, a centered Start button is a live, conservative
    // right boundary. Include other visible monitor windows in the left budget.
    if (!geometry.occupied.empty())
    {
        if (!geometry.center_align || geometry.start.IsEmpty()) return false;
        geometry.occupied.push_back({geometry.start.left, geometry.taskbar.top,
                                     geometry.taskbar.right, geometry.taskbar.bottom});
        geometry.only_start_side = true;
        geometry.occupied_valid = true;
        return true;
    }
    const bool bounded_tasklist = !m_probeRcTasklist.IsRectEmpty()
        && m_probeRcTasklist.left >= m_probeRcStart.right
        && m_probeRcTasklist.right < m_rcTaskbar.right
        && (m_probeRcNotify.IsRectEmpty() || m_probeRcTasklist.right <= m_probeRcNotify.left);
    if (!bounded_tasklist)
    {
        geometry.tasklist = taskbar_core::Rect{};
        geometry.only_start_side = true;
    }
    return true;
}

bool CWin11TaskbarDlg::IsTaskbarGeometryExpired() const
{
    if (!m_probe_usable)
        return false;
    return m_probe_cache.GetFreshness(::GetTickCount64()) == taskbar_core::ProbeCachePolicy::Freshness::Expired;
}

void CWin11TaskbarDlg::ResetTaskbarPos()
{
}

HWND CWin11TaskbarDlg::GetParentHwnd()
{
    return m_hTaskbar;
}

void CWin11TaskbarDlg::CheckTaskbarOnTopOrBottom()
{
    m_taskbar_on_top_or_bottom = true;
}
