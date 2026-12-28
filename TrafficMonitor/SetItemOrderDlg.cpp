// SetItemOrderDlg.cpp: 实现文件
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "SetItemOrderDlg.h"
#include "afxdialogex.h"
#include <uxtheme.h>
#undef min
#undef max
#include "../include/NativeDrawing.h"

void CMetricCheckList::DrawItem(LPDRAWITEMSTRUCT item)
{
    const auto& theme = CFluentTheme::Instance();
    if (!theme.IsEnabled())
    {
        CCheckListBox::DrawItem(item);
        return;
    }
    if (item->itemID == UINT(-1) || item->itemID >= static_cast<UINT>(GetCount()))
        return;
    const auto& c = theme.Colors();
    const auto px = [this](int n) { return MulDiv(n, ::GetDpiForWindow(m_hWnd), 96); };
    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    RECT r = item->rcItem;
    // MFC has already painted the accessible checkbox at the start of this row.
    tbpp::PaintBuffer buffer(item->hDC, r);
    const auto dc = buffer.dc();
    tbpp::fill(dc, r, c.control_bg);
    if (selected)
    {
        InflateRect(&r, -px(3), -px(2));
        const auto bg = CFluentTheme::Blend(c.control_bg, c.accent, 0.13);
        tbpp::surface(dc, r, px(4), bg, bg);
        RECT stripe{r.left, r.top + px(5), r.left + px(3), r.bottom - px(5)};
        tbpp::surface(dc, stripe, px(1), c.accent, c.accent);
    }
    CString line;
    GetText(item->itemID, line);
    const CString separator(L"    ·    ");
    const int split = line.Find(separator);
    const auto font = reinterpret_cast<HFONT>(SendMessage(WM_GETFONT));
    RECT label = item->rcItem;
    label.left += px(12);
    label.right -= px(12);
    if (split > 0)
    {
        const std::wstring detail(line.Mid(split + separator.GetLength()).GetString());
        RECT right = label;
        right.left = label.left + (label.right - label.left) / 2;
        tbpp::label(dc, font, CFluentTheme::Blend(c.text, c.control_bg, 0.26), detail, right, DT_RIGHT);
        label.right = right.left - px(8);
        line.Truncate(split);
    }
    tbpp::label(dc, font, c.text, line.GetString(), label);
    if ((item->itemState & ODS_FOCUS) && !(item->itemState & ODS_NOFOCUSRECT))
        ::DrawFocusRect(dc, &r);
}

// CSetItemOrderDlg 对话框

IMPLEMENT_DYNAMIC(CSetItemOrderDlg, CBaseDialog)

CSetItemOrderDlg::CSetItemOrderDlg(CWnd* pParent /*=nullptr*/)
    : CBaseDialog(IDD_SELECT_ORDER_DIALOG, pParent), m_item_order(true)
{
    m_item_order.Init();
}

CSetItemOrderDlg::~CSetItemOrderDlg()
{
}

void CSetItemOrderDlg::SetItemOrder(const std::vector<int>& item_order)
{
    m_item_order.SetOrder(item_order);
}

const std::vector<int>& CSetItemOrderDlg::GetItemOrder() const
{
    return m_item_order.GetItemOrderConst();
}

void CSetItemOrderDlg::SetDisplayItem(const DisplayItemSet& display_item)
{
    m_display_item = display_item;
}

DisplayItemSet CSetItemOrderDlg::GetDisplayItem() const
{
    return m_display_item;
}

void CSetItemOrderDlg::SetPluginDisplayItem(const StringSet& plugin_item)
{
    m_plugin_item = plugin_item;
}

const StringSet& CSetItemOrderDlg::GetPluginDisplayItem() const
{
    return m_plugin_item;
}

void CSetItemOrderDlg::DoDataExchange(CDataExchange* pDX)
{
    CBaseDialog::DoDataExchange(pDX);
    DDX_Control(pDX, IDC_LIST1, m_list_ctrl);
}


BEGIN_MESSAGE_MAP(CSetItemOrderDlg, CBaseDialog)
    ON_WM_CTLCOLOR()
    ON_WM_SIZE()
    ON_WM_SETTINGCHANGE()
    ON_BN_CLICKED(IDC_MOVE_UP_BUTTON, &CSetItemOrderDlg::OnBnClickedMoveUpButton)
    ON_BN_CLICKED(IDC_MOVE_DOWN_BUTTON, &CSetItemOrderDlg::OnBnClickedMoveDownButton)
    ON_BN_CLICKED(IDC_RESTORE_DEFAULT_BUTTON, &CSetItemOrderDlg::OnBnClickedRestoreDefaultButton)
    ON_LBN_SELCHANGE(IDC_LIST1, &CSetItemOrderDlg::OnLbnSelchangeList1)
    ON_CLBN_CHKCHANGE(IDC_LIST1, &CSetItemOrderDlg::OnCheckChanged)
END_MESSAGE_MAP()


// CSetItemOrderDlg 消息处理程序


BOOL CSetItemOrderDlg::OnInitDialog()
{
    CBaseDialog::OnInitDialog();

    SetIcon(theApp.GetMenuIcon(IDI_ITEM), FALSE);
    EnableDynamicLayout(FALSE);
    const bool chinese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    m_hint.Create(chinese ? L"空格切换显示     Ctrl + ↑ / ↓ 调整顺序" : L"Space to toggle     Ctrl + ↑ / ↓ to reorder",
                  WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX, CRect(), this);
    ApplyMetricsTheme();
    LayoutMetrics();
    EnableCtrl(-1);
    ShowItem();
    if (m_list_ctrl.GetCount())
    {
        m_list_ctrl.SetCurSel(0);
        EnableCtrl(0);
    }

    m_list_ctrl.SetFocus();
    return FALSE;
}

void CSetItemOrderDlg::ApplyMetricsTheme()
{
    m_theme.Apply(this, (COLORREF)-1);
    auto& theme = CFluentTheme::Instance();
    ::SetWindowTheme(m_list_ctrl.GetSafeHwnd(), !theme.IsEnabled() ? nullptr :
                     (theme.IsDark() ? L"DarkMode_Explorer" : L"Explorer"), nullptr);
    if (theme.IsEnabled())
    {
        LOGFONT font{};
        font.lfHeight = -DPI(14);
        font.lfCharSet = DEFAULT_CHARSET;
        font.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(font.lfFaceName, L"Microsoft YaHei UI");
        if (m_metric_font.GetSafeHandle())
            m_metric_font.DeleteObject();
        if (m_metric_font.CreateFontIndirect(&font))
            theme.ApplyFontToChildren(this, static_cast<HFONT>(m_metric_font.GetSafeHandle()));
    }
    m_list_ctrl.SetItemHeight(0, DPI(32));
    m_list_ctrl.SetHorizontalExtent(0);
    RedrawWindow(nullptr, nullptr, RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_ERASE);
}

void CSetItemOrderDlg::LayoutMetrics()
{
    if (!m_hint.GetSafeHwnd() || !m_list_ctrl.GetSafeHwnd()) return;
    CRect client;
    GetClientRect(client);
    const int margin = DPI(18), gap = DPI(6), buttonHeight = DPI(32);
    const int content = client.Width() - 2 * margin;
    const int y = client.Height() - margin - buttonHeight;
    if (content < DPI(250) || y < DPI(96)) return;
    m_hint.MoveWindow(margin, DPI(8), content, DPI(32));
    m_list_ctrl.MoveWindow(margin, DPI(46), content, y - DPI(59));
    const int width = std::min(DPI(84), (content - 5 * gap - DPI(22)) / 5);
    GetDlgItem(IDC_MOVE_UP_BUTTON)->MoveWindow(margin, y, width, buttonHeight);
    GetDlgItem(IDC_MOVE_DOWN_BUTTON)->MoveWindow(margin + width + gap, y, width, buttonHeight);
    GetDlgItem(IDC_RESTORE_DEFAULT_BUTTON)->MoveWindow(margin + 2 * (width + gap), y, width + DPI(22), buttonHeight);
    GetDlgItem(IDOK)->MoveWindow(client.right - margin - 2 * width - gap, y, width, buttonHeight);
    GetDlgItem(IDCANCEL)->MoveWindow(client.right - margin - width, y, width, buttonHeight);
}

void CSetItemOrderDlg::OnSize(UINT type, int cx, int cy)
{
    CBaseDialog::OnSize(type, cx, cy);
    if (type != SIZE_MINIMIZED)
        LayoutMetrics();
}

BOOL CSetItemOrderDlg::OnNotify(WPARAM wParam, LPARAM lParam, LRESULT* result)
{
    const auto header = reinterpret_cast<NMHDR*>(lParam);
    const auto& theme = CFluentTheme::Instance();
    if (header && header->code == NM_CUSTOMDRAW && theme.IsEnabled() &&
        (wParam == IDC_MOVE_UP_BUTTON || wParam == IDC_MOVE_DOWN_BUTTON ||
         wParam == IDC_RESTORE_DEFAULT_BUTTON || wParam == IDOK || wParam == IDCANCEL))
    {
        auto draw = reinterpret_cast<NMCUSTOMDRAW*>(header);
        if (draw->dwDrawStage == CDDS_PREPAINT)
        {
            const auto& c = theme.Colors();
            const bool enabled = ::IsWindowEnabled(header->hwndFrom) != FALSE;
            const bool primary = wParam == IDOK && enabled;
            const bool over = (draw->uItemState & CDIS_HOT) != 0;
            const auto fg = !enabled ? c.text_disabled : !primary ? c.text :
                (GetRValue(c.accent) * 299 + GetGValue(c.accent) * 587 + GetBValue(c.accent) * 114 > 145000
                 ? RGB(15, 15, 15) : RGB(255, 255, 255));
            auto bg = primary ? c.accent : (over ? c.hot_bg : c.control_bg);
            if (draw->uItemState & CDIS_SELECTED) bg = CFluentTheme::Blend(bg, fg, 0.13);
            else if (over && primary) bg = CFluentTheme::Blend(bg, fg, 0.09);
            tbpp::fill(draw->hdc, draw->rc, c.window_bg);
            tbpp::surface(draw->hdc, draw->rc, DPI(4), bg, primary ? bg : c.border);
            auto font = reinterpret_cast<HFONT>(::SendMessage(header->hwndFrom, WM_GETFONT, 0, 0));
            tbpp::label(draw->hdc, font, fg, tbpp::controlText(header->hwndFrom), draw->rc, DT_CENTER);
            if (draw->uItemState & CDIS_FOCUS) ::DrawFocusRect(draw->hdc, &draw->rc);
            *result = CDRF_SKIPDEFAULT;
            return TRUE;
        }
    }
    return CBaseDialog::OnNotify(wParam, lParam, result);
}

void CSetItemOrderDlg::ShowItem()
{
    //向列表中添加项目
    m_list_ctrl.ResetContent();
    m_all_displayed_item = m_item_order.GetAllDisplayItemsWithOrder();
    for (const auto& item : m_all_displayed_item)
    {
        CString title = CTaskbarItemOrderHelper::GetItemDisplayName(item);
        if (!item.IsPlugin())
        {
            if (auto field = SensorFieldFor(item.ItemType()))
            {
                title += L"    ·    ";
                title += theApp.SensorState(*field);
            }
            else if (item.ItemType() == TDI_GPU_USAGE)
            {
                title += L"    ·    ";
                title += theApp.GpuState();
            }
        }
        m_list_ctrl.AddString(title);
        if (GetItemChecked(item))
            m_list_ctrl.SetCheck(m_list_ctrl.GetCount() - 1, TRUE);
        else
            m_list_ctrl.SetCheck(m_list_ctrl.GetCount() - 1, FALSE);
    }
}

void CSetItemOrderDlg::EnableCtrl(int list_selected)
{
    EnableDlgCtrl(IDC_MOVE_UP_BUTTON, list_selected > 0 && list_selected < static_cast<int>(m_all_displayed_item.size()));
    EnableDlgCtrl(IDC_MOVE_DOWN_BUTTON, list_selected >= 0 && list_selected < static_cast<int>(m_all_displayed_item.size()) - 1);
}

void CSetItemOrderDlg::EnableDlgCtrl(UINT id, bool enable)
{
    CWnd* pCtrl = GetDlgItem(id);
    if (pCtrl != nullptr)
        pCtrl->EnableWindow(enable);
}

bool CSetItemOrderDlg::GetItemChecked(CommonDisplayItem item)
{
    if (item.IsPlugin())
    {
        if (item.PluginItem() != nullptr)
            return m_plugin_item.Contains(item.PluginItem()->GetItemId());
    }
    else
    {
        return m_display_item.Contains(item.ItemType());
    }
    return false;
}

void CSetItemOrderDlg::SaveItemChecked(CommonDisplayItem item, bool checked)
{
    if (item.IsPlugin())
    {
        if (item.PluginItem() != nullptr)
            m_plugin_item.SetStrContained(item.PluginItem()->GetItemId(), checked);
    }
    else
    {
        if (checked)
            m_display_item.Add(item.ItemType());
        else
            m_display_item.Remove(item.ItemType());
    }
}


void CSetItemOrderDlg::OnBnClickedMoveUpButton()
{
    // TODO: 在此添加控件通知处理程序代码
    auto& item_list{ m_item_order.GetItemOrder() };
    int cur_index{ m_list_ctrl.GetCurSel() };
    int item_count{ static_cast<int>(item_list.size()) };
    if (cur_index > 0 && cur_index < item_count)
    {
        std::swap(item_list[cur_index], item_list[cur_index - 1]);
        ShowItem();
        m_list_ctrl.SetCurSel(cur_index - 1);
        EnableCtrl(cur_index - 1);
    }
}


void CSetItemOrderDlg::OnBnClickedMoveDownButton()
{
    // TODO: 在此添加控件通知处理程序代码
    auto& item_list{ m_item_order.GetItemOrder() };
    int cur_index{ m_list_ctrl.GetCurSel() };
    int item_count{ static_cast<int>(item_list.size()) };
    if (cur_index >= 0 && cur_index < item_count - 1)
    {
        std::swap(item_list[cur_index], item_list[cur_index + 1]);
        ShowItem();
        m_list_ctrl.SetCurSel(cur_index + 1);
        EnableCtrl(cur_index + 1);
    }
}


void CSetItemOrderDlg::OnBnClickedRestoreDefaultButton()
{
    // TODO: 在此添加控件通知处理程序代码
    auto item_list{ m_item_order.GetItemOrder() };
    std::sort(item_list.begin(), item_list.end());
    m_item_order.SetOrder(item_list);
    ShowItem();
    if (m_list_ctrl.GetCount()) m_list_ctrl.SetCurSel(0);
    EnableCtrl(m_list_ctrl.GetCurSel());
}

CString CSetItemOrderDlg::GetDialogName() const
{
    return _T("SetItemOrderDlg");
}


void CSetItemOrderDlg::OnLbnSelchangeList1()
{
    // TODO: 在此添加控件通知处理程序代码
    int cur_index{ m_list_ctrl.GetCurSel() };
    EnableCtrl(cur_index);
}


void CSetItemOrderDlg::OnCheckChanged()
{
    //当用户点击项目前面的复选框时保存该项目的勾选状态
    int cur_index{ m_list_ctrl.GetCurSel() };
    if (cur_index >= 0 && cur_index < static_cast<int>(m_all_displayed_item.size()))
    {
        bool is_checked = (m_list_ctrl.GetCheck(cur_index) != 0);
        CommonDisplayItem item = m_all_displayed_item[cur_index];
        SaveItemChecked(item, is_checked);
    }
}

void CSetItemOrderDlg::OnOK()
{
    // TODO: 在此添加专用代码和/或调用基类

    //保存每个项目的勾选状态
    //auto item_list = m_item_order.GetAllDisplayItemsWithOrder();
    //int i = 0;
    //for (; i < static_cast<int>(item_list.size()); i++)
    //{
    //    bool is_checked = (m_list_ctrl.GetCheck(i) != 0);
    //    CommonDisplayItem item = item_list[i];
    //    SaveItemChecked(item, is_checked);
    //}

    if (m_display_item.IsEmpty() && m_plugin_item.data().empty())
        m_display_item.Add(TDI_UP);

    CBaseDialog::OnOK();
}

HBRUSH CSetItemOrderDlg::OnCtlColor(CDC* dc, CWnd* window, UINT kind)
{
    return m_theme.OnCtlColor(dc, window, kind, CBaseDialog::OnCtlColor(dc, window, kind));
}

void CSetItemOrderDlg::OnSettingChange(UINT flags, LPCTSTR section)
{
    CBaseDialog::OnSettingChange(flags, section);
    if (m_list_ctrl.GetSafeHwnd()) ApplyMetricsTheme();
}

BOOL CSetItemOrderDlg::PreTranslateMessage(MSG* message)
{
    if (message->message == WM_KEYDOWN && message->hwnd == m_list_ctrl.GetSafeHwnd() && GetKeyState(VK_CONTROL) < 0)
    {
        if (message->wParam == VK_UP) { OnBnClickedMoveUpButton(); return TRUE; }
        if (message->wParam == VK_DOWN) { OnBnClickedMoveDownButton(); return TRUE; }
    }
    return CBaseDialog::PreTranslateMessage(message);
}
