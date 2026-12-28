// TaskbarCore 纯逻辑回归测试（不依赖 MFC/Win32）
#include "../../TrafficMonitor/TaskbarCore.h"

#include <cstdio>
#include <climits>
#include <string>
#include <vector>

using namespace taskbar_core;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; long long _va = (long long)(a); long long _vb = (long long)(b); if (!(_va == _vb)) { ++g_failures; std::printf("FAIL %s:%d: %s == %s (got %lld vs %lld)\n", __FILE__, __LINE__, #a, #b, _va, _vb); } } while (0)

static LayoutItem MakeItem(int label, int value, bool exclusive = false)
{
    LayoutItem it;
    it.label_width = label;
    it.value_width = value;
    it.double_line_exclusive = exclusive;
    return it;
}

static Rect MakeRect(int l, int t, int r, int b)
{
    Rect rc;
    rc.left = l;
    rc.top = t;
    rc.right = r;
    rc.bottom = b;
    return rc;
}

static TaskbarGeometry MakeGeometry(int w = 1920, int h = 48, int tbLeft = 0, int tbTop = 0)
{
    TaskbarGeometry g;
    g.taskbar = MakeRect(tbLeft, tbTop, tbLeft + w, tbTop + h);
    g.center_align = true;
    return g;
}

static PlacementOptions MakeOptions()
{
    PlacementOptions o;
    o.item_space = 8;
    o.vertical_margin = 0;
    o.edge_gap = 2;
    o.notify_overlap = 0;
    o.single_row_height = 21;
    o.multi_row_height = 32;
    o.max_rows = 2;
    o.min_items = 1;
    o.expand_margin = 8;
    o.show_stable_ticks = 2;
    o.left_safe_space = 2;
    o.right_safe_space = 0;
    o.apps_reserve = 0;
    o.prefer_left = false;
    o.snap = false;
    o.avoid_widgets = false;
    o.horizontal_arrange = false;
    o.compress_spacing = true;
    return o;
}

static int FindCell(const LayoutResult& r, int index)
{
    for (size_t i = 0; i < r.cells.size(); ++i)
    {
        if (r.cells[i].index == index)
            return static_cast<int>(i);
    }
    return -1;
}

// 右侧间隙基础：居中任务栏，应用列表与通知区域之间
static void TestRightGapBasic()
{
    TaskbarGeometry g = MakeGeometry();
    g.notify = MakeRect(1720, 0, 1920, 48);
    g.start = MakeRect(720, 0, 764, 48);
    g.tasklist = MakeRect(800, 0, 1600, 48);
    std::vector<LayoutItem> items{ MakeItem(25, 35), MakeItem(25, 35) };
    PlacementOptions o = MakeOptions();
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK(r.status == LayoutStatus::Ok);
    CHECK_EQ(r.gap_left, 1602);
    CHECK_EQ(r.gap_right, 1720);
    CHECK_EQ(r.rows, 2);
    CHECK_EQ(r.folded, 0);
    CHECK(!r.using_alternate);
    // 两个普通项配成一列：列宽 60，总宽 8 + 60 + 8
    CHECK_EQ(r.window_width, 76);
    CHECK_EQ(r.window_left, 1720 - 76);
    CHECK_EQ(r.window_top, (48 - 32) / 2);
    CHECK_EQ(r.cells.size(), 2u);
    int c0 = FindCell(r, 0);
    int c1 = FindCell(r, 1);
    CHECK(c0 >= 0 && c1 >= 0);
    CHECK_EQ(r.cells[c0].left, 8);
    CHECK_EQ(r.cells[c0].right, 68);
    CHECK_EQ(r.cells[c0].top, 0);
    CHECK_EQ(r.cells[c0].bottom, 16);
    CHECK(!r.cells[c0].vertical);
    CHECK_EQ(r.cells[c1].left, 8);
    CHECK_EQ(r.cells[c1].right, 68);
    CHECK_EQ(r.cells[c1].top, 16);
    CHECK_EQ(r.cells[c1].bottom, 32);
    CHECK_EQ(r.next_state.visible, 1);
    CHECK_EQ(r.next_state.rows, 2);
    CHECK_EQ(r.next_state.pending, 0);
}

// 居中任务栏优先左侧间隙：贴靠/非贴靠；左侧被占满时回退右侧
static void TestLeftPreferredSnapAndNotSnap()
{
    TaskbarGeometry g = MakeGeometry();
    g.notify = MakeRect(1720, 0, 1920, 48);
    g.start = MakeRect(720, 0, 764, 48);
    g.tasklist = MakeRect(800, 0, 1600, 48);
    std::vector<LayoutItem> items{ MakeItem(25, 35), MakeItem(25, 35) };
    PlacementOptions o = MakeOptions();
    o.prefer_left = true;
    o.snap = true;
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK(!r.using_alternate);
    CHECK_EQ(r.gap_left, 2);
    CHECK_EQ(r.gap_right, 718);
    CHECK_EQ(r.window_left, 718 - 76);
    CHECK_EQ(r.rows, 2);

    o.snap = false;
    LayoutResult r2 = ComputeLayout(g, items, o, st);
    CHECK(r2.visible);
    CHECK_EQ(r2.window_left, 2);
    CHECK_EQ(r2.window_width, 76);

    // A visible widget takes precedence during Explorer preference transitions.
    TaskbarGeometry changing = g;
    changing.widgets_shown = false;
    o.avoid_widgets = false;
    for (int width : { 106, 160, 290, 125 })
    {
        changing.widgets = MakeRect(0, 0, width, 48);
        const auto clear = ComputeLayout(changing, items, o, st);
        CHECK(clear.visible);
        CHECK(clear.window_left >= width);
        CHECK(clear.window_left + clear.window_width <= changing.start.left);
    }
    changing.widgets = MakeRect(1618, 0, 1638, 48);
    PlacementOptions right = o;
    right.prefer_left = false;
    const auto beside = ComputeLayout(changing, items, right, st);
    CHECK(beside.visible);
    CHECK(beside.window_left + beside.window_width <= 1618 || beside.window_left >= 1638);

    // 左侧间隙太小，回退右侧间隙
    TaskbarGeometry g2 = MakeGeometry();
    g2.notify = MakeRect(1700, 0, 1920, 48);
    g2.start = MakeRect(100, 0, 140, 48);
    g2.widgets = MakeRect(0, 0, 80, 48);
    g2.widgets_shown = true;
    g2.tasklist = MakeRect(0, 0, 1500, 48);
    o.avoid_widgets = true;
    LayoutResult r3 = ComputeLayout(g2, items, o, st);
    CHECK(r3.visible);
    CHECK(r3.using_alternate);
    CHECK_EQ(r3.gap_left, 1502);
    CHECK_EQ(r3.gap_right, 1700);
    CHECK_EQ(r3.window_left, 1700 - 76);
}

// 副屏负坐标；探测不到通知区域时使用右预留
static void TestNegativeSecondaryDisplay()
{
    TaskbarGeometry g;
    g.taskbar = MakeRect(-1920, 1040, 0, 1080);
    g.notify = MakeRect(-260, 1040, 0, 1080);
    g.tasklist = MakeRect(-1120, 1040, -560, 1080);
    g.center_align = true;
    std::vector<LayoutItem> items{ MakeItem(25, 35), MakeItem(25, 35) };
    PlacementOptions o = MakeOptions();
    o.apps_reserve = 60;
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK_EQ(r.gap_left, 1362);     // (-560 + 1920) + 2
    CHECK_EQ(r.gap_right, 1660);    // (-260 + 1920) + 2
    CHECK_EQ(r.window_width, 76);
    CHECK_EQ(r.window_left, 1660 - 76);
    CHECK_EQ(g.taskbar.left + r.window_left, -336);
    CHECK_EQ(g.taskbar.left + r.window_left + r.window_width, -260);
    CHECK_EQ(r.window_top, (40 - 32) / 2);

    // 左对齐任务栏，探测不到通知区域：主屏用右侧预留宽度
    TaskbarGeometry g2 = MakeGeometry(1920, 48);
    g2.center_align = false;
    g2.notify = Rect{};
    g2.start = MakeRect(0, 0, 48, 48);
    g2.tasklist = MakeRect(48, 0, 1600, 48);
    std::vector<LayoutItem> smallItems{ MakeItem(10, 10), MakeItem(10, 10) };
    PlacementOptions o2 = MakeOptions();
    o2.right_safe_space = 280;
    LayoutResult r2 = ComputeLayout(g2, smallItems, o2, st);
    CHECK(r2.visible);
    CHECK_EQ(r2.gap_right, 1920 - 280);
    CHECK_EQ(r2.gap_left, 1602);
    CHECK_EQ(r2.window_width, 36);
    CHECK_EQ(r2.window_left, 1640 - 36);
}

// 溢出折叠：折叠项不再产生 rect；折叠到最小项数仍放不下则隐藏
static void TestFolding()
{
    TaskbarGeometry g = MakeGeometry(400, 48);
    g.center_align = false;
    g.notify = MakeRect(168, 0, 400, 48);   // 间隙 [0, 168]
    std::vector<LayoutItem> items;
    for (int i = 0; i < 5; ++i)
        items.push_back(MakeItem(35, 35));
    PlacementOptions o = MakeOptions();
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    // 间隙 168：5 项 3 列最小间距也要 179，放不下；折叠 1 项后 2 列 164 放得下
    CHECK_EQ(r.rows, 2);
    CHECK_EQ(r.folded, 1);
    CHECK_EQ(r.window_width, 164);
    CHECK_EQ(r.window_left, 168 - 164);
    CHECK_EQ(r.cells.size(), 4u);
    CHECK_EQ(FindCell(r, 4), -1);

    // 折叠到 min_items=1 仍放不下 → 隐藏（间隙 28，单项最小宽 37）
    TaskbarGeometry g2 = MakeGeometry(60, 48);
    g2.center_align = false;
    g2.notify = MakeRect(26, 0, 60, 48);
    LayoutResult r2 = ComputeLayout(g2, items, o, st);
    CHECK(!r2.visible);
    CHECK(r2.status == LayoutStatus::Hidden);
    CHECK(r2.cells.empty());
    CHECK(!r2.next_state.visible);
    CHECK_EQ(r2.next_state.stable_ticks, 0);
    CHECK(!r2.next_state.pending);
}

// 独占双行项与普通项配对规则
static void TestDoubleLineExclusivePairing()
{
    TaskbarGeometry g = MakeGeometry(600, 48);
    g.center_align = false;
    g.tasklist = MakeRect(0, 0, 300, 48);
    g.notify = MakeRect(460, 0, 600, 48);
    std::vector<LayoutItem> items{
        MakeItem(10, 20),               // 普通，下一项独占 → 单独一列占满高度
        MakeItem(15, 10, true),         // 独占双行 → 单独一列
        MakeItem(20, 30),               // 与下一项配对
        MakeItem(30, 40)
    };
    PlacementOptions o = MakeOptions();
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK_EQ(r.gap_left, 302);
    CHECK_EQ(r.gap_right, 460);
    CHECK_EQ(r.rows, 2);
    CHECK_EQ(r.folded, 0);
    // 列宽：MaxWidth(10,20)=20、MaxWidth(15,10)=15、max(50,70)=70；总宽 = 8*4 + 105 = 137
    CHECK_EQ(r.window_width, 137);
    CHECK_EQ(r.window_left, 460 - 137);
    CHECK_EQ(r.cells.size(), 4u);
    int i0 = FindCell(r, 0), i1 = FindCell(r, 1), i2 = FindCell(r, 2), i3 = FindCell(r, 3);
    CHECK(i0 >= 0 && i1 >= 0 && i2 >= 0 && i3 >= 0);
    CHECK_EQ(r.cells[i0].left, 8);
    CHECK_EQ(r.cells[i0].right, 28);
    CHECK_EQ(r.cells[i0].top, 0);
    CHECK_EQ(r.cells[i0].bottom, 32);
    CHECK(r.cells[i0].vertical);
    CHECK_EQ(r.cells[i1].left, 8 + 20 + 8);
    CHECK_EQ(r.cells[i1].right, 8 + 20 + 8 + 15);
    CHECK_EQ(r.cells[i1].top, 0);
    CHECK_EQ(r.cells[i1].bottom, 32);
    CHECK(r.cells[i1].vertical);
    CHECK_EQ(r.cells[i2].left, 8 + 20 + 8 + 15 + 8);
    CHECK_EQ(r.cells[i2].right, r.cells[i2].left + 70);
    CHECK_EQ(r.cells[i2].top, 0);
    CHECK_EQ(r.cells[i2].bottom, 16);
    CHECK(!r.cells[i2].vertical);
    CHECK_EQ(r.cells[i3].left, r.cells[i2].left);
    CHECK_EQ(r.cells[i3].right, r.cells[i2].left + 70);
    CHECK_EQ(r.cells[i3].top, 16);
    CHECK_EQ(r.cells[i3].bottom, 32);
    CHECK(!r.cells[i3].vertical);
}

// 内部间距压缩：原始间距放不下时逐级压缩，记录 compressed 与 spacing
static void TestCompressedSpacing()
{
    // 两项 (20+20) 配对列宽 40：间距 8 → 56，4 → 48，1 → 42
    TaskbarGeometry g = MakeGeometry(100, 48);
    g.center_align = false;
    g.notify = MakeRect(42, 0, 100, 48);    // 间隙 [0, 42]
    std::vector<LayoutItem> items{ MakeItem(20, 20), MakeItem(20, 20) };
    PlacementOptions o = MakeOptions();
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK_EQ(r.spacing, 1);
    CHECK(r.compressed);
    CHECK_EQ(r.window_width, 42);
    CHECK_EQ(r.window_left, 0);
    CHECK_EQ(r.cells.size(), 2u);
    CHECK_EQ(r.cells[FindCell(r, 0)].left, 1);
    CHECK_EQ(r.cells[FindCell(r, 0)].right, 41);

    o.compress_spacing = false;
    o.min_items = 2;    // 不允许折叠，验证关闭压缩后放不下
    LayoutResult r2 = ComputeLayout(g, items, o, st);
    CHECK(!r2.visible);
    CHECK(r2.status == LayoutStatus::Hidden);
    o.min_items = 1;

    // 间距 4 足够时不必压到 1（间隙 50）
    TaskbarGeometry g2 = MakeGeometry(100, 48);
    g2.center_align = false;
    g2.notify = MakeRect(48, 0, 100, 48);
    o.compress_spacing = true;
    LayoutResult r3 = ComputeLayout(g2, items, o, st);
    CHECK(r3.visible);
    CHECK_EQ(r3.spacing, 4);
    CHECK(r3.compressed);
    CHECK_EQ(r3.window_width, 48);
    CHECK_EQ(r3.window_left, 0);
}

// 水平单行排列
static void TestHorizontalSingleRow()
{
    TaskbarGeometry g = MakeGeometry(1000, 48);
    g.notify = MakeRect(800, 0, 1000, 48);
    g.start = MakeRect(400, 0, 440, 48);
    std::vector<LayoutItem> items;
    for (int i = 0; i < 4; ++i)
        items.push_back(MakeItem(20, 20));
    PlacementOptions o = MakeOptions();
    o.horizontal_arrange = true;
    o.apps_reserve = 120;
    o.item_space = 6;
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    CHECK_EQ(r.gap_left, 562);      // 440 + 120 + 2
    CHECK_EQ(r.gap_right, 800);
    CHECK_EQ(r.rows, 1);
    CHECK_EQ(r.folded, 0);
    CHECK_EQ(r.window_height, 21);
    CHECK_EQ(r.window_width, 6 * 5 + 4 * 40);
    CHECK_EQ(r.window_left, 800 - 190);
    CHECK_EQ(r.window_top, (48 - 21) / 2);
    CHECK_EQ(r.cells.size(), 4u);
    for (int i = 0; i < 4; ++i)
    {
        int idx = FindCell(r, i);
        CHECK(idx >= 0);
        CHECK_EQ(r.cells[idx].left, 6 + i * 46);
        CHECK_EQ(r.cells[idx].right, 6 + i * 46 + 40);
        CHECK_EQ(r.cells[idx].top, 0);
        CHECK_EQ(r.cells[idx].bottom, 21);
        CHECK(!r.cells[idx].vertical);
    }
}

// 多行网格（max_rows=3）
static void TestThreeRows()
{
    TaskbarGeometry g = MakeGeometry(200, 48);
    g.center_align = false;
    g.tasklist = MakeRect(0, 0, 100, 48);
    g.notify = MakeRect(160, 0, 200, 48);   // 间隙 [102, 160] 宽 58
    std::vector<LayoutItem> items{ MakeItem(20, 20), MakeItem(20, 20), MakeItem(20, 20) };
    PlacementOptions o = MakeOptions();
    o.max_rows = 3;
    o.min_row_height = 14;                 // 12px 字形 + 2px 行距
    o.min_items = 3;                        // 不允许折叠
    LayoutState st;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(r.visible);
    // 2 行 2 列最小间距也要 63 放不下；3 行 1 列宽 56 放得下
    CHECK_EQ(r.rows, 3);
    CHECK_EQ(r.folded, 0);
    CHECK_EQ(r.window_width, 56);
    CHECK_EQ(r.window_height, 42);
    CHECK_EQ(r.cells.size(), 3u);
    CHECK_EQ(r.cells[FindCell(r, 0)].top, 0);
    CHECK_EQ(r.cells[FindCell(r, 0)].bottom, 14);
    CHECK_EQ(r.cells[FindCell(r, 1)].top, 14);
    CHECK_EQ(r.cells[FindCell(r, 1)].bottom, 28);
    CHECK_EQ(r.cells[FindCell(r, 2)].top, 28);
    CHECK_EQ(r.cells[FindCell(r, 2)].bottom, 42);
    CHECK_EQ(r.window_left, 160 - 56);

    // 限制 2 行时，折叠 1 项后配对列宽 40、总宽 56 放得下
    o.max_rows = 2;
    o.min_items = 1;
    LayoutResult r2 = ComputeLayout(g, items, o, st);
    CHECK(r2.visible);
    CHECK_EQ(r2.rows, 2);
    CHECK_EQ(r2.folded, 1);
    CHECK_EQ(r2.window_width, 56);
}

static Rect WindowRect(const TaskbarGeometry& g, const LayoutResult& r)
{
    return MakeRect(g.taskbar.left + r.window_left, g.taskbar.top + r.window_top,
        g.taskbar.left + r.window_left + r.window_width,
        g.taskbar.top + r.window_top + r.window_height);
}

// 复现审查的 +700/+100 偏移，覆盖首次应用和滞回保留两条路径。
static void TestOffsetsStayInGap()
{
    TaskbarGeometry g = MakeGeometry();
    g.notify = MakeRect(1720, 0, 1920, 48);
    g.start = MakeRect(720, 0, 764, 48);
    g.tasklist = MakeRect(800, 0, 1600, 48);
    const std::vector<LayoutItem> items{ MakeItem(25, 35), MakeItem(25, 35) };
    const int offsets[] = { INT_MIN, -800, -100, 0, 100, 700, 800, INT_MAX };
    for (bool preferLeft : { false, true })
    {
        for (int offset : offsets)
        {
            PlacementOptions o = MakeOptions();
            o.prefer_left = preferLeft;
            o.offset_left = offset;
            o.notify_overlap = 100; // 旧调用方也不能重新开启通知区重叠
            LayoutState previous;
            LayoutResult first = ComputeLayout(g, items, o, previous);
            CHECK(first.visible);
            CHECK(first.window_left >= first.gap_left);
            CHECK(first.window_left + first.window_width <= first.gap_right);
            CHECK(WindowRect(g, first).Intersect(g.notify).IsEmpty());
            CHECK(WindowRect(g, first).Intersect(g.start).IsEmpty());
            previous = first.next_state;
            previous.spacing = 1;
            previous.compressed = true;
            LayoutResult pending = ComputeLayout(g, items, o, previous);
            CHECK(pending.visible);
            CHECK(pending.pending);
            CHECK(pending.window_left >= pending.gap_left);
            CHECK(pending.window_left + pending.window_width <= pending.gap_right);
            CHECK(WindowRect(g, pending).Intersect(g.notify).IsEmpty());
            CHECK(WindowRect(g, pending).Intersect(g.start).IsEmpty());
        }
    }
}

// 用历史 2560x1600@125% 几何：整宽 MSTaskSwWClass 是容器，不能挡掉真实空槽。
static void TestRealButtonsAndContainer()
{
    TaskbarGeometry g = MakeGeometry(2560, 60, -2560, 1540);
    g.start = MakeRect(-1611, 1540, -1555, 1600);
    g.notify = MakeRect(-480, 1540, 0, 1600);
    g.tasklist = g.taskbar;
    g.widgets_shown = true;
    g.occupied_valid = true;
    g.occupied = {
        MakeRect(-2560, 1540, -2380, 1600), // 小组件
        g.start,
        MakeRect(-1555, 1540, -1455, 1600), // 搜索
        MakeRect(-1455, 1540, -1225, 1600), // 应用按钮
        g.notify
    };
    PlacementOptions o = MakeOptions();
    o.prefer_left = true;
    o.left_safe_space = 2;
    o.min_row_height = 17;
    o.multi_row_height = 40;
    std::vector<LayoutItem> items(10, MakeItem(28, 34));
    LayoutState state;
    const LayoutResult left = ComputeLayout(g, items, o, state);
    CHECK(left.visible);
    CHECK_EQ(left.folded, 0);
    CHECK_EQ(left.window_height, 40);
    CHECK(WindowRect(g, left).left >= -2378);
    for (const auto& occupied : g.occupied)
        CHECK(WindowRect(g, left).Intersect(occupied).IsEmpty());

    // 通知区扩展及图标增加：下一次已更新几何立刻避让，不等滞回。
    g.notify.left = -900;
    g.occupied.back() = g.notify;
    o.prefer_left = false;
    const LayoutResult right = ComputeLayout(g, items, o, left.next_state);
    CHECK(right.visible);
    for (const auto& occupied : g.occupied)
        CHECK(WindowRect(g, right).Intersect(occupied).IsEmpty());
    g.occupied.push_back(MakeRect(-1225, 1540, -880, 1600));
    const LayoutResult reduced = ComputeLayout(g, items, o, right.next_state);
    CHECK(reduced.visible); // 右侧消失时，真实左槽仍能显示
    for (const auto& occupied : g.occupied)
        CHECK(WindowRect(g, reduced).Intersect(occupied).IsEmpty());
}

static void TestStartSideFallbackAndUnknownGeometry()
{
    TaskbarGeometry g = MakeGeometry(2560, 60);
    g.start = MakeRect(949, 0, 1005, 60);
    g.notify = MakeRect(2080, 0, 2560, 60);
    g.only_start_side = true;
    PlacementOptions o = MakeOptions();
    o.left_safe_space = 202; // 小组件打开但尚无 UIA 时预留保守宽度
    const std::vector<LayoutItem> items(10, MakeItem(28, 34));
    const LayoutResult fallback = ComputeLayout(g, items, o, LayoutState{});
    CHECK(fallback.visible);
    CHECK_EQ(fallback.folded, 0);
    CHECK(fallback.window_left >= 202);
    CHECK(fallback.window_left + fallback.window_width <= 947);
    g.start = Rect{};
    const LayoutResult unknown = ComputeLayout(g, items, o, LayoutState{});
    CHECK(!unknown.visible);
    g.start = MakeRect(0, 0, 56, 60); // 左对齐且无应用边界不能猜测右槽
    CHECK(!ComputeLayout(g, items, o, LayoutState{}).visible);
}

static void TestThreeRowsTextAndExclusiveItem()
{
    TaskbarGeometry g = MakeGeometry(300, 48);
    g.center_align = false;
    g.tasklist = MakeRect(0, 0, 100, 48);
    g.notify = MakeRect(175, 0, 300, 48); // 两行三列最紧仍需86px，三行两列最紧65px
    PlacementOptions o = MakeOptions();
    o.max_rows = 3;
    o.min_row_height = 14;
    o.min_items = 4;
    const std::vector<LayoutItem> items{
        MakeItem(20, 20), MakeItem(20, 20), MakeItem(20, 20), MakeItem(22, 18, true)
    };
    const LayoutResult r = ComputeLayout(g, items, o, LayoutState{});
    CHECK(r.visible);
    CHECK_EQ(r.rows, 3);
    const CellRect& plugin = r.cells[FindCell(r, 3)];
    CHECK(plugin.vertical);
    CHECK_EQ(plugin.bottom - plugin.top, r.window_height);
    for (int i = 0; i < 3; ++i)
        CHECK(r.cells[FindCell(r, i)].bottom - r.cells[FindCell(r, i)].top >= o.min_row_height);

    // 大字体的三行无法放入48px，不能返回看似成功的矮格子。
    o.min_row_height = 20;
    const LayoutResult large = ComputeLayout(g, items, o, LayoutState{});
    CHECK(!large.visible);
    o.min_row_height = 25;
    g.taskbar.bottom = 40;
    CHECK(!ComputeLayout(g, items, o, LayoutState{}).visible);
}

// 批量边界矩阵：负坐标、多 DPI、动态图标/通知区、小组件及极端偏移。
static void TestVisibleLayoutsAvoidEveryOccupiedRegion()
{
    for (int dpi : { 96, 120, 144, 192 })
    {
        const auto scale = [dpi](int n) { return n * dpi / 96; };
        for (bool centered : { false, true })
        {
            for (bool widgets : { false, true })
            {
                for (bool preferLeft : { false, true })
                {
                    LayoutState previous;
                    for (int appsEnd : { 640, 900, 1080, 1200 })
                    {
                        for (int offset : { -800, 0, 800 })
                        {
                            TaskbarGeometry g = MakeGeometry(scale(1280), scale(48), -scale(1280), scale(900));
                            g.center_align = centered;
                            g.widgets_shown = widgets;
                            g.occupied_valid = true;
                            g.tasklist = g.taskbar; // 整宽容器不参与实际按钮安全预算
                            const auto region = [&](int left, int right)
                            {
                                return MakeRect(g.taskbar.left + scale(left), g.taskbar.top,
                                    g.taskbar.left + scale(right), g.taskbar.bottom);
                            };
                            const int start = centered ? 480 : (widgets ? 160 : 0);
                            g.start = region(start, start + 44);
                            g.notify = region(1110, 1280);
                            g.occupied = { g.start, region(start + 44, start + 124), region(start + 124, appsEnd), g.notify };
                            if (widgets)
                                g.occupied.push_back(region(0, 150));
                            PlacementOptions o = MakeOptions();
                            o.prefer_left = preferLeft;
                            o.offset_left = scale(offset);
                            o.left_safe_space = scale(2);
                            o.edge_gap = scale(2);
                            o.max_rows = 3;
                            o.multi_row_height = scale(32);
                            o.min_row_height = scale(14);
                            o.item_space = scale(8);
                            const std::vector<LayoutItem> items(8, MakeItem(scale(25), scale(35)));
                            const LayoutResult r = ComputeLayout(g, items, o, previous);
                            previous = r.next_state;
                            CHECK(r.status != LayoutStatus::InvalidInput);
                            if (!r.visible)
                                continue;
                            const Rect window = WindowRect(g, r);
                            CHECK(g.taskbar.Contains(window));
                            CHECK(r.window_left >= r.gap_left);
                            CHECK(r.window_left + r.window_width <= r.gap_right);
                            for (const Rect& blocked : g.occupied)
                                CHECK(window.Intersect(blocked).IsEmpty());
                            for (const CellRect& cell : r.cells)
                                CHECK(cell.bottom - cell.top >= o.min_row_height);
                        }
                    }
                }
            }
        }
    }
}

// 滞回：变差立即降级；变好需连续稳定；待定期间保持上次布局
static void TestHysteresis()
{
    PlacementOptions o = MakeOptions();
    o.min_items = 1;
    std::vector<LayoutItem> items{ MakeItem(25, 25), MakeItem(25, 25), MakeItem(25, 25) };

    // 宽间隙 [152, 382] 宽 230：不折叠，2 行 2 列（配对列 50、单独列 MaxWidth=25）宽 8*3 + 75 = 99
    TaskbarGeometry gBig = MakeGeometry(400, 48);
    gBig.center_align = false;
    gBig.tasklist = MakeRect(0, 0, 150, 48);
    gBig.notify = MakeRect(380, 0, 400, 48);
    LayoutState st;
    LayoutResult rWide = ComputeLayout(gBig, items, o, st);
    CHECK(rWide.visible);
    CHECK_EQ(rWide.rows, 2);
    CHECK_EQ(rWide.folded, 0);
    CHECK_EQ(rWide.spacing, 8);
    CHECK_EQ(rWide.window_width, 99);

    // 变窄：间隙 [162, 230] 宽 68，不折叠最小宽 78 放不下 → 折叠 1 项（宽 66）立即生效
    TaskbarGeometry gSmall = MakeGeometry(400, 48);
    gSmall.center_align = false;
    gSmall.tasklist = MakeRect(0, 0, 160, 48);
    gSmall.notify = MakeRect(228, 0, 400, 48);
    LayoutResult rNarrow = ComputeLayout(gSmall, items, o, rWide.next_state);
    CHECK(rNarrow.visible);
    CHECK_EQ(rNarrow.folded, 1);
    CHECK_EQ(rNarrow.window_width, 66);
    CHECK(!rNarrow.pending);
    CHECK_EQ(rNarrow.next_state.stable_ticks, 0);

    // 再变宽：恢复不折叠需要 2 次稳定；第 1 次保持折叠布局并挂起候选
    LayoutResult rTick1 = ComputeLayout(gBig, items, o, rNarrow.next_state);
    CHECK(rTick1.visible);
    CHECK_EQ(rTick1.folded, 1);
    CHECK(rTick1.pending);
    CHECK_EQ(rTick1.window_width, 66);
    CHECK_EQ(rTick1.next_state.stable_ticks, 1);
    CHECK_EQ(rTick1.next_state.pending_rows, 2);
    CHECK_EQ(rTick1.next_state.pending_folded, 0);
    CHECK(!rTick1.next_state.pending_visible);

    // 第 2 次稳定 → 应用展开
    LayoutResult rTick2 = ComputeLayout(gBig, items, o, rTick1.next_state);
    CHECK(rTick2.visible);
    CHECK_EQ(rTick2.folded, 0);
    CHECK_EQ(rTick2.rows, 2);
    CHECK_EQ(rTick2.window_width, 99);
    CHECK(!rTick2.pending);
    CHECK_EQ(rTick2.next_state.stable_ticks, 0);
}

// 隐藏→显示：首次计算直接显示；因空间不足隐藏后，恢复显示需要连续稳定
static void TestHiddenShowHysteresis()
{
    PlacementOptions o = MakeOptions();
    o.min_items = 2;   // 至少保留 2 项：最小可用宽 52（2 项压缩间距）
    std::vector<LayoutItem> items{ MakeItem(25, 25), MakeItem(25, 25), MakeItem(25, 25) };

    // 首次调用（未初始化）→ 直接显示
    TaskbarGeometry g = MakeGeometry(400, 48);
    g.center_align = false;
    g.tasklist = MakeRect(0, 0, 150, 48);
    g.notify = MakeRect(380, 0, 400, 48);
    LayoutState st;
    LayoutResult r1 = ComputeLayout(g, items, o, st);
    CHECK(r1.visible);
    CHECK_EQ(r1.folded, 0);
    CHECK_EQ(r1.rows, 2);
    CHECK_EQ(r1.window_width, 99);
    CHECK(!r1.pending);
    CHECK(r1.next_state.initialized);

    // 间隙只有 38：最小宽度 52 放不下 → 隐藏并清空状态
    TaskbarGeometry gTiny = MakeGeometry(400, 48);
    gTiny.center_align = false;
    gTiny.tasklist = MakeRect(0, 0, 218, 48);
    gTiny.notify = MakeRect(256, 0, 400, 48);
    LayoutResult rHidden = ComputeLayout(gTiny, items, o, r1.next_state);
    CHECK(!rHidden.visible);
    CHECK(rHidden.status == LayoutStatus::Hidden);
    CHECK(!rHidden.pending);
    CHECK_EQ(rHidden.next_state.stable_ticks, 0);
    CHECK(!rHidden.next_state.pending);
    CHECK(rHidden.next_state.initialized);

    // 空间恢复：第 1 次仍隐藏并挂起候选
    LayoutResult rTick1 = ComputeLayout(g, items, o, rHidden.next_state);
    CHECK(!rTick1.visible);
    CHECK(rTick1.pending);
    CHECK_EQ(rTick1.next_state.stable_ticks, 1);
    CHECK(rTick1.next_state.pending);
    CHECK(rTick1.next_state.pending_visible);
    CHECK_EQ(rTick1.next_state.pending_folded, 0);
    CHECK_EQ(rTick1.next_state.pending_rows, 2);

    // 第 2 次稳定 → 显示
    LayoutResult rTick2 = ComputeLayout(g, items, o, rTick1.next_state);
    CHECK(rTick2.visible);
    CHECK_EQ(rTick2.folded, 0);
    CHECK_EQ(rTick2.rows, 2);
    CHECK_EQ(rTick2.window_width, 99);
    CHECK(!rTick2.pending);
}

static void TestRetryPolicy()
{
    CHECK_EQ(RetryPolicy::DelayForAttempt(1, 1000, 30000), 1000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(2, 1000, 30000), 2000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(3, 1000, 30000), 4000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(4, 1000, 30000), 8000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(5, 1000, 30000), 16000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(6, 1000, 30000), 30000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(30, 1000, 30000), 30000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(0, 1000, 30000), 1000);
    CHECK_EQ(RetryPolicy::DelayForAttempt(1, 0, 30000), 0);

    RetryPolicy p;
    CHECK(p.CanAttempt(0));
    CHECK_EQ(p.OnFailure(0), 1000);
    CHECK_EQ(p.attempt, 1);
    CHECK(!p.CanAttempt(999));
    CHECK(p.CanAttempt(1000));
    CHECK_EQ(p.OnFailure(1000), 2000);
    CHECK_EQ(p.next_attempt_ms, 3000u);
    CHECK(!p.CanAttempt(2999));
    CHECK(p.CanAttempt(3000));
    p.OnSuccess();
    CHECK_EQ(p.attempt, 0);
    CHECK(p.CanAttempt(0));
}

static void TestProbeCachePolicy()
{
    ProbeCachePolicy p;
    CHECK(p.GetFreshness(0) == ProbeCachePolicy::Freshness::Never);
    CHECK(p.NeedRefresh(0));
    p.OnProbeOk(1000);
    CHECK(!p.NeedRefresh(1000));
    CHECK(p.GetFreshness(1000) == ProbeCachePolicy::Freshness::Fresh);
    CHECK(!p.NeedRefresh(6000));
    CHECK(p.GetFreshness(6000) == ProbeCachePolicy::Freshness::Fresh);
    CHECK(p.NeedRefresh(6001));
    CHECK(p.GetFreshness(6001) == ProbeCachePolicy::Freshness::Stale);
    CHECK(p.GetFreshness(31000) == ProbeCachePolicy::Freshness::Stale);
    CHECK(p.GetFreshness(31001) == ProbeCachePolicy::Freshness::Expired);
    p.OnProbeFailed();
    CHECK(p.GetFreshness(40000) == ProbeCachePolicy::Freshness::Expired);
}

static void TestEmbedDecision()
{
    EmbedContext c;
    CHECK(DecideEmbedAction(c, true) == EmbedAction::None);
    c.window_alive = true;
    CHECK(DecideEmbedAction(c, false) == EmbedAction::Hide);
    CHECK(DecideEmbedAction(c, true) == EmbedAction::Reembed);
    c.parent_alive = true;
    CHECK(DecideEmbedAction(c, false) == EmbedAction::Hide);
    CHECK(DecideEmbedAction(c, true) == EmbedAction::Reembed);
    c.embedded = true;
    CHECK(DecideEmbedAction(c, false) == EmbedAction::Hide);
    c.parent_visible = true;
    CHECK(DecideEmbedAction(c, true) == EmbedAction::Hide);
    c.probe_valid = true;
    CHECK(DecideEmbedAction(c, true) == EmbedAction::Hide);
    c.layout_visible = true;
    CHECK(DecideEmbedAction(c, false) == EmbedAction::Relayout);

    // 非居中任务栏只有右侧间隙；仅空几何/空项目为 InvalidInput
    EmbedContext d;
    d.window_alive = true;
    d.parent_alive = true;
    d.embedded = true;
    d.parent_visible = true;
    d.probe_valid = true;
    d.layout_visible = true;
    CHECK(DecideEmbedAction(d, false) == EmbedAction::Relayout);
}

static void TestInvalidGeometry()
{
    TaskbarGeometry g;
    std::vector<LayoutItem> items{ MakeItem(20, 20) };
    PlacementOptions o = MakeOptions();
    LayoutState st;
    st.visible = true;
    st.rows = 1;
    st.folded = 1;
    st.pending = true;
    st.stable_ticks = 5;
    LayoutResult r = ComputeLayout(g, items, o, st);
    CHECK(!r.visible);
    CHECK(r.status == LayoutStatus::InvalidInput);
    CHECK(!r.next_state.visible);
    CHECK_EQ(r.next_state.stable_ticks, 0);
    CHECK(!r.next_state.pending);
    CHECK(r.cells.empty());

    TaskbarGeometry g2 = MakeGeometry();
    std::vector<LayoutItem> empty;
    LayoutResult r2 = ComputeLayout(g2, empty, o, st);
    CHECK(!r2.visible);
    CHECK(r2.status == LayoutStatus::InvalidInput);
    CHECK(!r2.next_state.visible);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#define RUN(fn) do { std::printf("-- %s\n", #fn); fn(); } while (0)
    RUN(TestRightGapBasic);
    RUN(TestLeftPreferredSnapAndNotSnap);
    RUN(TestNegativeSecondaryDisplay);
    RUN(TestFolding);
    RUN(TestDoubleLineExclusivePairing);
    RUN(TestCompressedSpacing);
    RUN(TestHorizontalSingleRow);
    RUN(TestThreeRows);
    RUN(TestOffsetsStayInGap);
    RUN(TestRealButtonsAndContainer);
    RUN(TestStartSideFallbackAndUnknownGeometry);
    RUN(TestThreeRowsTextAndExclusiveItem);
    RUN(TestVisibleLayoutsAvoidEveryOccupiedRegion);
    RUN(TestHysteresis);
    RUN(TestHiddenShowHysteresis);
    RUN(TestRetryPolicy);
    RUN(TestProbeCachePolicy);
    RUN(TestEmbedDecision);
    RUN(TestInvalidGeometry);
#undef RUN

    std::printf("checks=%d failures=%d\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
