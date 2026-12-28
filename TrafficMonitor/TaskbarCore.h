// TaskbarCore.h
// 任务栏窗口的纯逻辑核心：布局计算、稳定滞回、探测缓存、嵌入重试策略。
// 只依赖标准 C++，不依赖 MFC/Win32，便于独立编译单元测试。
#pragma once

#include <cstdint>
#include <vector>

namespace taskbar_core
{

struct Rect
{
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool IsEmpty() const { return Width() <= 0 || Height() <= 0; }

    Rect Intersect(const Rect& other) const
    {
        Rect r;
        r.left = left > other.left ? left : other.left;
        r.top = top > other.top ? top : other.top;
        r.right = right < other.right ? right : other.right;
        r.bottom = bottom < other.bottom ? bottom : other.bottom;
        return r;
    }

    bool Contains(const Rect& other) const
    {
        return other.left >= left && other.top >= top && other.right <= right && other.bottom <= bottom;
    }
};

// 一个要显示的项目（标签+数值）的最小尺寸
struct LayoutItem
{
    int label_width = 0;
    int value_width = 0;
    bool double_line_exclusive = false;     // 独占双行（例如插件项目）

    int TotalWidth() const { return label_width + value_width; }
    int MaxWidth() const { return label_width > value_width ? label_width : value_width; }
};

// 任务栏及其子区域的屏幕矩形（坐标同一坐标系）。无效区域留空即可。
struct TaskbarGeometry
{
    Rect taskbar;
    Rect notify;            // TrayNotifyWnd
    Rect start;             // Start 按钮
    Rect tasklist;          // 中间应用列表（Win11 有）
    Rect search;            // 搜索框（Win11 可能有）
    Rect widgets;           // 小组件按钮（Win11 可能有）
    // 实际可交互控件的占用矩形；不要把 Win11 XAML 容器当作按钮区。
    std::vector<Rect> occupied;
    bool occupied_valid = false;
    bool only_start_side = false; // 无完整按钮快照时，只允许已验证 Start 之前的空槽
    bool center_align = false;
    bool widgets_shown = false;
};

struct PlacementOptions
{
    int item_space = 8;             // 项目之间的间距（已按 DPI 缩放）
    int vertical_margin = 0;        // 双行时上下两行之间的间距
    int edge_gap = 2;               // 与相邻图标/按钮之间的最小间隙
    int notify_overlap = 0;         // 兼容旧接口；安全布局始终不进入通知区域
    int single_row_height = 21;     // 水平排列单行时窗口高度
    int multi_row_height = 32;      // 常规/双行网格窗口高度
    int min_row_height = 0;         // 实测字体高度（含所需行距）；0 保持旧调用兼容
    int max_rows = 2;
    int min_items = 1;              // 至少保留显示的项目数
    int expand_margin = 8;          // 恢复/展开需要多出的宽度余量
    int show_stable_ticks = 2;      // 连续多少次探测满足才显示/扩展
    int left_safe_space = 2;        // 左侧安全起点（例如 2px 或小组件右侧）
    int right_safe_space = 0;       // 探测不到通知区域时右侧预留宽度
    int apps_reserve = 0;           // 探测不到应用列表时预留的应用区宽度
    bool prefer_left = false;       // 是否优先使用 Start 左侧间隙（居中任务栏）
    bool snap = false;              // 左侧间隙中是否贴靠 Start 按钮
    bool avoid_widgets = false;     // 左侧避让小组件
    bool horizontal_arrange = false; // 水平排列（单行）模式
    bool compress_spacing = true;   // 允许压缩内部间距
    int offset_left = 0;
    int offset_top = 0;
};

struct CellRect
{
    int index = 0;          // 对应 items 中的下标
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    bool vertical = false;
};

// 跨次调用的稳定状态（滞回/待生效候选）
struct LayoutState
{
    bool initialized = false;   // 是否已经计算过（首次计算直接采用结果，不等待稳定）
    bool visible = false;
    int rows = 0;               // 上次显示时的行数
    int folded = 0;             // 上次显示时折叠的项目数
    int spacing = 0;            // 上次显示时的间距
    bool compressed = false;    // 上次是否压缩了间距
    bool using_alternate = false;   // 上次是否使用备用间隙
    bool pending = false;
    bool pending_visible = false;
    int pending_rows = 0;
    int pending_folded = 0;
    int pending_spacing = 0;
    bool pending_compressed = false;
    bool pending_alternate = false;
    int stable_ticks = 0;       // 待生效候选已连续满足的次数
};

enum class LayoutStatus
{
    Ok,
    Hidden,
    InvalidInput,
};

struct LayoutResult
{
    LayoutStatus status = LayoutStatus::InvalidInput;
    bool visible = false;
    bool pending = false;
    int rows = 0;
    int folded = 0;
    int spacing = 0;
    bool compressed = false;
    bool using_alternate = false;
    int window_left = 0;        // 相对任务栏左上角
    int window_top = 0;
    int window_width = 0;
    int window_height = 0;
    int gap_left = 0;
    int gap_right = 0;
    std::vector<CellRect> cells;    // 窗口客户区坐标（相对窗口左上角）
    LayoutState next_state;
};

// 主入口：根据任务栏几何、项目尺寸、配置与上次状态，给出本次布局。
LayoutResult ComputeLayout(
    const TaskbarGeometry& geometry,
    const std::vector<LayoutItem>& items,
    const PlacementOptions& options,
    const LayoutState& previous);

// 嵌入失败时的有界指数退避
struct RetryPolicy
{
    int base_delay_ms = 1000;
    int max_delay_ms = 30000;
    int attempt = 0;                    // 连续失败次数
    uint64_t next_attempt_ms = 0;       // 下次允许尝试的时刻（调用方时钟）

    static int DelayForAttempt(int attempt, int base_delay_ms, int max_delay_ms);
    bool CanAttempt(uint64_t now_ms) const { return now_ms >= next_attempt_ms; }
    int OnFailure(uint64_t now_ms);     // 记录失败并返回本次退避延迟
    void OnSuccess()
    {
        attempt = 0;
        next_attempt_ms = 0;
    }
};

// 任务栏子窗口几何探测的缓存策略
struct ProbeCachePolicy
{
    int ttl_ms = 5000;          // 正常刷新周期
    int max_stale_ms = 30000;   // 探测持续失败时几何信息最长可用时间
    uint64_t last_ok_ms = 0;
    bool has_value = false;

    enum class Freshness
    {
        Never,
        Fresh,
        Stale,
        Expired,
    };

    uint64_t Elapsed(uint64_t now_ms) const
    {
        return now_ms >= last_ok_ms ? now_ms - last_ok_ms : 0;
    }
    bool NeedRefresh(uint64_t now_ms) const
    {
        return !has_value || Elapsed(now_ms) > static_cast<uint64_t>(ttl_ms > 0 ? ttl_ms : 0);
    }
    Freshness GetFreshness(uint64_t now_ms) const
    {
        if (!has_value)
            return Freshness::Never;
        uint64_t e = Elapsed(now_ms);
        if (e <= static_cast<uint64_t>(ttl_ms > 0 ? ttl_ms : 0))
            return Freshness::Fresh;
        if (e <= static_cast<uint64_t>(max_stale_ms > 0 ? max_stale_ms : 0))
            return Freshness::Stale;
        return Freshness::Expired;
    }
    void OnProbeOk(uint64_t now_ms)
    {
        has_value = true;
        last_ok_ms = now_ms;
    }
    void OnProbeFailed() {} // 保留上次时间戳，由 GetFreshness 判断
};

// 嵌入决策（纯逻辑，便于测试）
enum class EmbedAction
{
    None,       // 窗口不存在，什么都不用做
    Hide,       // 保持/切换为隐藏
    Relayout,   // 已正确嵌入且任务栏可见，可继续布局
    Reembed,    // 需要（且允许）尝试 SetParent
};

struct EmbedContext
{
    bool window_alive = false;
    bool parent_alive = false;
    bool embedded = false;
    bool parent_visible = false;
    bool probe_valid = false;
    bool layout_visible = false;
};

EmbedAction DecideEmbedAction(const EmbedContext& ctx, bool retry_due);

} // namespace taskbar_core
