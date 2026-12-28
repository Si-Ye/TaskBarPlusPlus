// TaskbarCore.cpp
#include "TaskbarCore.h"

#include <algorithm>
#include <climits>

#ifdef _MSC_VER
#pragma warning(disable: 26451) // 对 int 运算的算术溢出警告（尺寸均为小整数）
#endif

namespace taskbar_core
{

namespace
{

int ClampInt(int v, int lo, int hi)
{
    if (hi < lo)
        return lo;
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

struct RelRect
{
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    bool valid = false;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
};

RelRect ToRel(const Rect& r, const Rect& tb)
{
    RelRect out;
    if (r.IsEmpty() || tb.IsEmpty())
        return out;
    const int w = tb.Width();
    const int h = tb.Height();
    int l = r.left - tb.left;
    int t = r.top - tb.top;
    int rr = r.right - tb.left;
    int b = r.bottom - tb.top;
    if (rr <= 0 || b <= 0 || l >= w || t >= h)
        return out;
    l = std::max(l, 0);
    t = std::max(t, 0);
    rr = std::min(rr, w);
    b = std::min(b, h);
    if (rr <= l || b <= t)
        return out;
    out.left = l;
    out.top = t;
    out.right = rr;
    out.bottom = b;
    out.valid = true;
    return out;
}

struct Gap
{
    bool valid = false;
    int left = 0;
    int right = 0;

    int Width() const { return right - left; }
};

int OffsetInsideGap(int left, int offset, const Gap& gap, int width)
{
    const long long requested = static_cast<long long>(left) + offset;
    return static_cast<int>(std::max(static_cast<long long>(gap.left),
        std::min(requested, static_cast<long long>(gap.right - width))));
}

struct BuiltFit
{
    bool built = false;
    int rows = 0;
    int folded = 0;
    int spacing = 0;
    bool compressed = false;
    int width = 0;
    int height = 0;
    std::vector<CellRect> cells;
};

struct FitChoice
{
    bool valid = false;
    BuiltFit built;
    bool alternate = false;
};

int BaseRows(const PlacementOptions& options)
{
    return options.horizontal_arrange ? 1 : 2;
}

int MaxRows(const PlacementOptions& options)
{
    int base = BaseRows(options);
    int maxRows = options.max_rows;
    if (maxRows < base)
        maxRows = base;
    return maxRows;
}

int WindowHeightForRows(int rows, const PlacementOptions& options, int taskbarHeight)
{
    int h = options.multi_row_height;
    if (BaseRows(options) == 1 && rows == 1)
        h = options.single_row_height;
    const int gap = std::max(0, options.vertical_margin);
    const int minRow = std::max(1, options.min_row_height);
    h = std::max(h, rows * minRow + (rows - 1) * gap);
    // 不允许通过压扁文字来满足三行/大字体；调用方尝试折叠或隐藏。
    if (h > taskbarHeight)
        return 0;
    if (h < 1)
        h = 1;
    return h;
}

int EffectiveItemSpace(const PlacementOptions& options)
{
    return options.item_space > 0 ? options.item_space : 0;
}

std::vector<int> SpacingCandidates(const PlacementOptions& options)
{
    std::vector<int> result;
    const int s = EffectiveItemSpace(options);
    result.push_back(s);
    if (options.compress_spacing && s > 1)
    {
        int half = s / 2;
        if (half != s && half >= 1 && std::find(result.begin(), result.end(), half) == result.end())
            result.push_back(half);
        if (std::find(result.begin(), result.end(), 1) == result.end())
            result.push_back(1);
    }
    return result;
}

BuiltFit BuildCells(
    const std::vector<LayoutItem>& items,
    int rows,
    int folded,
    int spacing,
    int height,
    int verticalMargin,
    bool horizontal,
    bool compressed)
{
    BuiltFit out;
    const int n = static_cast<int>(items.size());
    const int count = n - folded;
    if (count <= 0 || rows <= 0 || height <= 0 || spacing < 0)
        return out;

    struct Col
    {
        int width = 0;
        struct Cell
        {
            int index = 0;
            int y = 0;
            int h = 0;
            int w = 0;      // 实际占宽（配对列中可能为整列宽）
            bool vertical = false;
        };
        std::vector<Cell> cells;
    };
    std::vector<Col> cols;

    if (horizontal && rows == 1)
    {
        for (int i = 0; i < count; ++i)
        {
            Col col;
            col.width = items[i].TotalWidth();
            if (col.width < 0)
                col.width = 0;
            Col::Cell c;
            c.index = i;
            c.y = 0;
            c.h = height;
            c.w = col.width;
            c.vertical = false;
            col.cells.push_back(c);
            cols.push_back(col);
        }
    }
    else if (!horizontal && rows == 2)
    {
        // 兼容旧版：每列最多两个普通项上下排列；独占双行项单独一列占满高度；
        // 当普通项无法配对时也占满高度。
        int rowH = (height - (verticalMargin > 0 ? verticalMargin : 0)) / 2;
        int gap = verticalMargin > 0 ? verticalMargin : 0;
        if (rowH < 1)
        {
            gap = 0;
            rowH = height / 2;
        }
        if (rowH < 1)
            return out;
        int bottomH = height - (rowH + gap);
        if (bottomH < 1)
        {
            gap = 0;
            rowH = height / 2;
            bottomH = height - rowH;
            if (bottomH < 1)
                return out;
        }

        int i = 0;
        while (i < count)
        {
            const LayoutItem& it = items[i];
            const bool exclusive = it.double_line_exclusive;
            const bool canPair = !exclusive && (i + 1 < count) && !items[i + 1].double_line_exclusive;
            if (canPair)
            {
                int w1 = it.TotalWidth() > 0 ? it.TotalWidth() : 0;
                int w2 = items[i + 1].TotalWidth() > 0 ? items[i + 1].TotalWidth() : 0;
                Col col;
                col.width = std::max(w1, w2);
                Col::Cell top;
                top.index = i;
                top.y = 0;
                top.h = rowH;
                top.w = col.width;
                top.vertical = false;
                Col::Cell bottom;
                bottom.index = i + 1;
                bottom.y = rowH + gap;
                bottom.h = bottomH;
                bottom.w = col.width;
                bottom.vertical = false;
                col.cells.push_back(top);
                col.cells.push_back(bottom);
                cols.push_back(col);
                i += 2;
            }
            else
            {
                int w = exclusive ? it.MaxWidth() : it.MaxWidth();
                if (w < 0)
                    w = 0;
                Col col;
                col.width = w;
                Col::Cell c;
                c.index = i;
                c.y = 0;
                c.h = height;
                c.w = col.width;
                c.vertical = true;
                col.cells.push_back(c);
                cols.push_back(col);
                i += 1;
            }
        }
    }
    else
    {
        // 通用网格。独占双行插件独立占整列，不能被塞进单行格子。
        int gap = (rows > 1 && verticalMargin > 0) ? verticalMargin : 0;
        int rowH = (height - gap * (rows - 1)) / rows;
        if (rowH < 1 && gap > 0)
        {
            gap = 0;
            rowH = height / rows;
        }
        if (rowH < 1)
            return out;
        int first = 0;
        while (first < count)
        {
            Col col;
            if (items[first].double_line_exclusive)
            {
                col.width = std::max(0, items[first].MaxWidth());
                Col::Cell cell;
                cell.index = first++;
                cell.h = height;
                cell.w = col.width;
                cell.vertical = true;
                col.cells.push_back(cell);
            }
            else
            {
                int end = first;
                while (end < count && end - first < rows && !items[end].double_line_exclusive)
                {
                    col.width = std::max(col.width, std::max(0, items[end].TotalWidth()));
                    ++end;
                }
                for (int idx = first; idx < end; ++idx)
                {
                    Col::Cell cell;
                    cell.index = idx;
                    cell.y = (idx - first) * (rowH + gap);
                    cell.h = rowH;
                    cell.w = col.width;
                    col.cells.push_back(cell);
                }
                first = end;
            }
            cols.push_back(col);
        }
    }

    int totalWidth = 0;
    for (const Col& col : cols)
    {
        totalWidth += col.width;
        totalWidth += spacing;
    }
    totalWidth += spacing;

    int x = spacing;
    for (const Col& col : cols)
    {
        for (const Col::Cell& c : col.cells)
        {
            CellRect cell;
            cell.index = c.index;
            cell.left = x;
            cell.top = c.y;
            cell.right = x + c.w;
            cell.bottom = c.y + c.h;
            cell.vertical = c.vertical;
            out.cells.push_back(cell);
        }
        x += col.width + spacing;
    }
    out.built = true;
    out.rows = rows;
    out.folded = folded;
    out.spacing = spacing;
    out.compressed = compressed;
    out.width = totalWidth;
    out.height = height;
    return out;
}

void BuildGaps(
    const TaskbarGeometry& geometry,
    const PlacementOptions& options,
    const RelRect& relNotify,
    const RelRect& relStart,
    const RelRect& relSearch,
    const RelRect& relTasklist,
    const RelRect& relWidgets,
    Gap& rightGap,
    Gap& leftGap)
{
    const int W = geometry.taskbar.Width();
    const int leftSafe = ClampInt(options.left_safe_space, 0, W);
    const int rightSafe = ClampInt(options.right_safe_space, 0, W);
    const int edgeGap = options.edge_gap > 0 ? options.edge_gap : 0;

    if (geometry.occupied_valid)
    {
        // UIA 给出真实控件的屏幕矩形；按半开区间减去所有占用区，
        // 包括搜索、任务视图、小组件、通知和时钟。忽略 MSTaskSwWClass 容器。
        std::vector<RelRect> blocked;
        for (const auto& rect : geometry.occupied)
        {
            const RelRect r = ToRel(rect, geometry.taskbar);
            if (r.valid)
                blocked.push_back(r);
        }
        if (relNotify.valid)
            blocked.push_back(relNotify);
        if (relStart.valid)
            blocked.push_back(relStart);
        if (relSearch.valid)
            blocked.push_back(relSearch);
        if (relWidgets.valid)
            blocked.push_back(relWidgets);
        std::sort(blocked.begin(), blocked.end(), [](const RelRect& a, const RelRect& b) { return a.left < b.left; });
        const int limit = relNotify.valid ? W : W - rightSafe;
        const int anchor = relStart.valid ? relStart.left : W / 2;
        int cursor = leftSafe;
        auto consider = [&](int left, int right)
        {
            if (right <= left)
                return;
            Gap gap;
            gap.valid = true;
            gap.left = left;
            gap.right = right;
            // 两侧各保留最大真实空槽；不会使用图标容器的虚假边界。
            Gap& side = right <= anchor ? leftGap : rightGap;
            if (!side.valid || gap.Width() > side.Width())
                side = gap;
        };
        for (const auto& r : blocked)
        {
            consider(cursor, std::min(limit, r.left - edgeGap));
            cursor = std::max(cursor, std::min(limit, r.right + edgeGap));
        }
        consider(cursor, limit);
        return;
    }

    // 右侧间隙：右边界为通知区域（或预留宽度）的左边界
    const int boundary = relNotify.valid ? relNotify.left : (W - rightSafe);
    int entriesRight = 0;
    bool hasEntriesRight = false;
    if (relTasklist.valid)
    {
        entriesRight = relTasklist.right;
        if (relStart.valid && relStart.right > entriesRight)
            entriesRight = relStart.right;
        if (relSearch.valid && relSearch.right > entriesRight)
            entriesRight = relSearch.right;
        hasEntriesRight = true;
    }
    else if (geometry.center_align)
    {
        if (relStart.valid)
        {
            entriesRight = relStart.right + (options.apps_reserve > 0 ? options.apps_reserve : 0);
        }
        else
        {
            entriesRight = boundary - (options.apps_reserve > 0 ? options.apps_reserve : 0);
        }
        hasEntriesRight = true;
    }
    else
    {
        int sr = 0;
        if (relStart.valid)
        {
            sr = relStart.right;
            hasEntriesRight = true;
        }
        if (relSearch.valid)
        {
            sr = std::max(sr, relSearch.right);
            hasEntriesRight = true;
        }
        if (hasEntriesRight)
        {
            entriesRight = sr + (options.apps_reserve > 0 ? options.apps_reserve : 0);
        }
        else if (options.apps_reserve > 0)
        {
            entriesRight = leftSafe + options.apps_reserve;
            hasEntriesRight = true;
        }
    }
    int rightStart = hasEntriesRight ? entriesRight + edgeGap : 0;
    rightStart = ClampInt(rightStart, 0, W);
    int rightEnd = ClampInt(boundary, 0, W);
    // Live Win32 bounds win over a stale widget preference or UIA cache.
    if (relWidgets.valid && relWidgets.right > rightStart && relWidgets.left < rightEnd)
    {
        const int before = ClampInt(relWidgets.left - edgeGap, 0, W);
        const int after = ClampInt(relWidgets.right + edgeGap, 0, W);
        if (before - rightStart >= rightEnd - after)
            rightEnd = before;
        else
            rightStart = after;
    }
    rightGap.left = rightStart;
    rightGap.right = rightEnd;
    rightGap.valid = rightGap.right > rightGap.left && rightGap.left >= 0 && rightGap.right <= W;
    if (geometry.only_start_side)
    {
        rightGap.valid = false;
        if (!relStart.valid)
            return;
    }

    // 左侧间隙：Start 按钮（或搜索/任务列表）左侧
    int safeLeft = leftSafe;
    if (relWidgets.valid && (!relStart.valid || relWidgets.left < relStart.left))
    {
        int widgetsRight = relWidgets.right + edgeGap;
        if (widgetsRight > safeLeft)
            safeLeft = widgetsRight;
    }
    int anchor = INT_MAX;
    bool hasAnchor = false;
    if (relStart.valid)
    {
        anchor = std::min(anchor, relStart.left);
        hasAnchor = true;
    }
    if (relSearch.valid)
    {
        anchor = std::min(anchor, relSearch.left);
        hasAnchor = true;
    }
    if (relTasklist.valid)
    {
        anchor = std::min(anchor, relTasklist.left);
        hasAnchor = true;
    }
    int leftEnd = -1;
    if (hasAnchor)
    {
        leftEnd = anchor - edgeGap;
    }
    else if (geometry.center_align)
    {
        leftEnd = boundary - edgeGap;
    }
    leftGap.left = safeLeft;
    leftGap.right = ClampInt(leftEnd, 0, W);
    leftGap.valid = hasAnchor || geometry.center_align;
    leftGap.valid = leftGap.valid && leftGap.right > leftGap.left && leftGap.left >= 0 && leftGap.right <= W;
}

FitChoice BestInGap(
    const Gap& gap,
    int margin,
    bool alternate,
    const std::vector<LayoutItem>& items,
    const PlacementOptions& options,
    int taskbarHeight)
{
    FitChoice out;
    if (!gap.valid)
        return out;
    const int available = gap.Width() - (margin > 0 ? margin : 0);
    if (available <= 0)
        return out;
    const int n = static_cast<int>(items.size());
    int minItems = ClampInt(options.min_items, 0, n);
    const int maxFolded = n - minItems;
    const int base = BaseRows(options);
    const int maxRows = MaxRows(options);
    const std::vector<int> spacings = SpacingCandidates(options);
    const int vm = options.vertical_margin > 0 ? options.vertical_margin : 0;
    const int s0 = EffectiveItemSpace(options);

    // 偏好顺序：尽量不折叠 → 行数尽量少 → 间距尽量保持原值（最后才压缩）
    for (int folded = 0; folded <= maxFolded; ++folded)
    {
        for (int rows = base; rows <= maxRows; ++rows)
        {
            const int height = WindowHeightForRows(rows, options, taskbarHeight);
            for (int spacing : spacings)
            {
                BuiltFit built = BuildCells(items, rows, folded, spacing, height, vm, options.horizontal_arrange, spacing < s0);
                if (!built.built)
                    continue;
                if (built.width <= available)
                {
                    out.valid = true;
                    out.built = built;
                    out.alternate = alternate;
                    return out;
                }
            }
        }
    }
    return out;
}

FitChoice ChooseBest(
    const Gap& primaryGap,
    const Gap& alternateGap,
    int margin,
    const std::vector<LayoutItem>& items,
    const PlacementOptions& options,
    int taskbarHeight)
{
    FitChoice primary = BestInGap(primaryGap, margin, false, items, options, taskbarHeight);
    if (primary.valid)
        return primary;
    return BestInGap(alternateGap, margin, true, items, options, taskbarHeight);
}

bool IsBetterThan(const FitChoice& cand, const LayoutState& prev, int baseItemSpace)
{
    (void)baseItemSpace;
    if (!prev.visible)
        return true;
    if (cand.alternate != prev.using_alternate)
        return !cand.alternate;             // 优先回到首选间隙
    if (cand.built.folded != prev.folded)
        return cand.built.folded < prev.folded;
    if (cand.built.rows != prev.rows)
        return cand.built.rows < prev.rows;
    if (cand.built.spacing != prev.spacing)
        return cand.built.spacing > prev.spacing;
    return false;
}

bool SamePendingConfig(const FitChoice& cand, const LayoutState& prev)
{
    if (!prev.pending)
        return false;
    return cand.built.rows == prev.pending_rows &&
        cand.built.folded == prev.pending_folded &&
        cand.built.spacing == prev.pending_spacing &&
        cand.built.compressed == prev.pending_compressed &&
        cand.alternate == prev.pending_alternate;
}

void FillPending(LayoutState& state, const FitChoice& cand, bool pending)
{
    state.pending = pending;
    if (pending)
    {
        state.pending_visible = true;
        state.pending_rows = cand.built.rows;
        state.pending_folded = cand.built.folded;
        state.pending_spacing = cand.built.spacing;
        state.pending_compressed = cand.built.compressed;
        state.pending_alternate = cand.alternate;
    }
    else
    {
        state.pending_visible = false;
        state.pending_rows = 0;
        state.pending_folded = 0;
        state.pending_spacing = 0;
        state.pending_compressed = false;
        state.pending_alternate = false;
    }
}

int ComputeWindowTop(
    const RelRect& relStart,
    const PlacementOptions& options,
    int taskbarHeight,
    int windowHeight)
{
    int startHeight = relStart.valid ? ClampInt(relStart.Height(), 0, taskbarHeight) : taskbarHeight;
    int top = (startHeight - windowHeight) / 2 + (taskbarHeight - startHeight) + options.offset_top;
    return ClampInt(top, 0, std::max(0, taskbarHeight - windowHeight));
}

} // namespace

LayoutResult ComputeLayout(
    const TaskbarGeometry& geometry,
    const std::vector<LayoutItem>& items,
    const PlacementOptions& options,
    const LayoutState& previous)
{
    LayoutResult out;
    const int W = geometry.taskbar.Width();
    const int H = geometry.taskbar.Height();
    if (geometry.taskbar.IsEmpty() || W <= 0 || H <= 0 || items.empty())
    {
        out.status = LayoutStatus::InvalidInput;
        out.visible = false;
        out.next_state = LayoutState{};
        out.next_state.initialized = false;
        out.next_state.visible = false;
        return out;
    }

    const RelRect relNotify = ToRel(geometry.notify, geometry.taskbar);
    const RelRect relStart = ToRel(geometry.start, geometry.taskbar);
    const RelRect relSearch = ToRel(geometry.search, geometry.taskbar);
    const RelRect relTasklist = ToRel(geometry.tasklist, geometry.taskbar);
    const RelRect relWidgets = ToRel(geometry.widgets, geometry.taskbar);

    Gap rightGap, leftGap;
    BuildGaps(geometry, options, relNotify, relStart, relSearch, relTasklist, relWidgets, rightGap, leftGap);

    const bool preferLeft = geometry.center_align && options.prefer_left;
    const Gap primaryGap = preferLeft ? leftGap : rightGap;
    const Gap alternateGap = preferLeft ? rightGap : leftGap;

    const int expandMargin = options.expand_margin > 0 ? options.expand_margin : 0;
    const int stableTicksNeeded = options.show_stable_ticks > 0 ? options.show_stable_ticks : 1;

    FitChoice cand0 = ChooseBest(primaryGap, alternateGap, 0, items, options, H);
    if (!cand0.valid)
    {
        out.status = LayoutStatus::Hidden;
        out.visible = false;
        out.pending = false;
        out.next_state = LayoutState{};
        out.next_state.initialized = true;
        out.next_state.visible = false;
        return out;
    }
    FitChoice candM = ChooseBest(primaryGap, alternateGap, expandMargin, items, options, H);

    auto gapFor = [&](bool alternate) -> const Gap&
    {
        return alternate ? alternateGap : primaryGap;
    };
    auto gapIsLeft = [&](bool alternate) -> bool
    {
        return preferLeft ? !alternate : alternate;
    };

    auto applyFit = [&](const FitChoice& choice)
    {
        const Gap& gap = gapFor(choice.alternate);
        const bool leftSide = gapIsLeft(choice.alternate);
        const bool rightAligned = leftSide ? options.snap : !(options.prefer_left && !geometry.center_align);
        const int width = choice.built.width;
        const int height = choice.built.height;
        int left = rightAligned ? (gap.right - width) : gap.left;
        left = OffsetInsideGap(left, options.offset_left, gap, width);
        const int top = ComputeWindowTop(relStart, options, H, height);

        out.status = LayoutStatus::Ok;
        out.visible = true;
        out.pending = false;
        out.rows = choice.built.rows;
        out.folded = choice.built.folded;
        out.spacing = choice.built.spacing;
        out.compressed = choice.built.compressed;
        out.using_alternate = choice.alternate;
        out.window_left = left;
        out.window_top = top;
        out.window_width = width;
        out.window_height = height;
        out.gap_left = gap.left;
        out.gap_right = gap.right;
        out.cells = choice.built.cells;

        LayoutState next;
        next.initialized = true;
        next.visible = true;
        next.rows = choice.built.rows;
        next.folded = choice.built.folded;
        next.spacing = choice.built.spacing;
        next.compressed = choice.built.compressed;
        next.using_alternate = choice.alternate;
        next.pending = false;
        next.stable_ticks = 0;
        out.next_state = next;
    };

    auto applyKeep = [&](const FitChoice& keep, const LayoutState& prev, bool pending, const FitChoice& pendingChoice, int ticks)
    {
        const Gap& gap = gapFor(keep.alternate);
        const bool leftSide = gapIsLeft(keep.alternate);
        const bool rightAligned = leftSide ? options.snap : !(options.prefer_left && !geometry.center_align);
        const int width = keep.built.width;
        const int height = keep.built.height;
        int left = rightAligned ? (gap.right - width) : gap.left;
        left = OffsetInsideGap(left, options.offset_left, gap, width);
        const int top = ComputeWindowTop(relStart, options, H, height);

        out.status = LayoutStatus::Ok;
        out.visible = true;
        out.pending = pending;
        out.rows = keep.built.rows;
        out.folded = keep.built.folded;
        out.spacing = keep.built.spacing;
        out.compressed = keep.built.compressed;
        out.using_alternate = keep.alternate;
        out.window_left = left;
        out.window_top = top;
        out.window_width = width;
        out.window_height = height;
        out.gap_left = gap.left;
        out.gap_right = gap.right;
        out.cells = keep.built.cells;

        LayoutState next = prev;
        next.initialized = true;
        next.visible = true;
        next.rows = keep.built.rows;
        next.folded = keep.built.folded;
        next.spacing = keep.built.spacing;
        next.compressed = keep.built.compressed;
        next.using_alternate = keep.alternate;
        next.stable_ticks = pending ? ticks : 0;
        FillPending(next, pendingChoice, pending);
        if (pending)
        {
            next.pending_visible = false;
            next.pending_rows = pendingChoice.built.rows;
            next.pending_folded = pendingChoice.built.folded;
            next.pending_spacing = pendingChoice.built.spacing;
            next.pending_compressed = pendingChoice.built.compressed;
            next.pending_alternate = pendingChoice.alternate;
        }
        out.next_state = next;
    };

    auto makePrevFit = [&](const LayoutState& prev) -> FitChoice
    {
        FitChoice keep;
        if (!prev.visible || prev.rows <= 0 || prev.folded < 0)
            return keep;
        const Gap& gap = gapFor(prev.using_alternate);
        if (!gap.valid)
            return keep;
        const int n = static_cast<int>(items.size());
        if (prev.folded >= n)
            return keep;
        const int height = WindowHeightForRows(prev.rows, options, H);
        int spacing = prev.spacing;
        if (spacing < 0)
            spacing = 0;
        BuiltFit built = BuildCells(items, prev.rows, prev.folded, spacing, height, options.vertical_margin > 0 ? options.vertical_margin : 0, options.horizontal_arrange, prev.compressed);
        if (!built.built || built.width > gap.Width())
            return keep;
        keep.valid = true;
        keep.built = built;
        keep.alternate = prev.using_alternate;
        return keep;
    };

    // 未显示 → 首次计算直接采用；若此前已因空间不足隐藏，则需要连续稳定探测后才显示
    if (!previous.visible)
    {
        if (!previous.initialized)
        {
            applyFit(cand0);
            return out;
        }
        FitChoice show = candM.valid ? candM : cand0;
        int ticks = 1;
        if (SamePendingConfig(show, previous))
            ticks = previous.stable_ticks + 1;
        if (ticks >= stableTicksNeeded)
        {
            applyFit(show);
            return out;
        }
        out.status = LayoutStatus::Hidden;
        out.visible = false;
        out.pending = true;
        out.window_width = 0;
        out.window_height = 0;
        LayoutState next;
        next.initialized = true;
        next.visible = false;
        next.pending = true;
        next.stable_ticks = ticks;
        FillPending(next, show, true);
        next.pending_visible = true;
        out.next_state = next;
        return out;
    }

    // 已显示 → 变差立刻生效；变好需要稳定性
    if (!IsBetterThan(cand0, previous, EffectiveItemSpace(options)))
    {
        applyFit(cand0);
        return out;
    }

    FitChoice keep = makePrevFit(previous);
    if (candM.valid && IsBetterThan(candM, previous, EffectiveItemSpace(options)))
    {
        int ticks = 1;
        if (SamePendingConfig(candM, previous) && previous.pending && !previous.pending_visible)
            ticks = previous.stable_ticks + 1;
        if (ticks >= stableTicksNeeded)
        {
            applyFit(candM);
            return out;
        }
        if (keep.valid)
        {
            applyKeep(keep, previous, true, candM, ticks);
        }
        else
        {
            // 上次配置已放不下，立即采用可用的候选
            applyFit(cand0);
        }
        return out;
    }

    // 有改善但没有足够余量 → 保持上次布局并清空待生效计数
    if (keep.valid)
    {
        FitChoice none;
        applyKeep(keep, previous, false, none, 0);
    }
    else
    {
        applyFit(cand0);
    }
    return out;
}

int RetryPolicy::DelayForAttempt(int attempt, int base_delay_ms, int max_delay_ms)
{
    if (base_delay_ms < 0)
        base_delay_ms = 0;
    if (max_delay_ms < base_delay_ms)
        max_delay_ms = base_delay_ms;
    if (attempt <= 0)
        return base_delay_ms;
    long long delay = base_delay_ms;
    for (int i = 1; i < attempt; ++i)
    {
        delay *= 2;
        if (delay >= max_delay_ms)
            return max_delay_ms;
    }
    if (delay > max_delay_ms)
        delay = max_delay_ms;
    return static_cast<int>(delay);
}

int RetryPolicy::OnFailure(uint64_t now_ms)
{
    ++attempt;
    int delay = DelayForAttempt(attempt, base_delay_ms, max_delay_ms);
    next_attempt_ms = now_ms + static_cast<uint64_t>(delay);
    return delay;
}

EmbedAction DecideEmbedAction(const EmbedContext& ctx, bool retry_due)
{
    if (!ctx.window_alive)
        return EmbedAction::None;
    if (!ctx.parent_alive || !ctx.embedded)
        return retry_due ? EmbedAction::Reembed : EmbedAction::Hide;
    if (!ctx.parent_visible || !ctx.probe_valid || !ctx.layout_visible)
        return EmbedAction::Hide;
    return EmbedAction::Relayout;
}

} // namespace taskbar_core
