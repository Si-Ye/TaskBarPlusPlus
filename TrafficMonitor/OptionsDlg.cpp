// OptionsDlg.cpp : 实现文件
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "OptionsDlg.h"
#include "afxdialogex.h"


// COptionsDlg 对话框

IMPLEMENT_DYNAMIC(COptionsDlg, CBaseDialog)

COptionsDlg::COptionsDlg(int tab, CWnd* pParent /*=NULL*/)
    : CBaseDialog(IDD_OPTIONS_DIALOG, pParent), m_tab_selected{ tab }
{

}

COptionsDlg::~COptionsDlg()
{
}

CString COptionsDlg::GetDialogName() const
{
    return OPTION_DLG_NAME;
}

void COptionsDlg::DoDataExchange(CDataExchange* pDX)
{
    CBaseDialog::DoDataExchange(pDX);
    DDX_Control(pDX, IDC_TAB1, m_tab);
}


BEGIN_MESSAGE_MAP(COptionsDlg, CBaseDialog)
    ON_WM_SIZE()
    ON_BN_CLICKED(IDC_APPLY_BUTTON, &COptionsDlg::OnBnClickedApplyButton)
    ON_WM_CTLCOLOR()
    ON_WM_SETTINGCHANGE()
    ON_WM_DRAWITEM()
END_MESSAGE_MAP()


// COptionsDlg 消息处理程序


BOOL COptionsDlg::OnInitDialog()
{
    CBaseDialog::OnInitDialog();

    // TODO:  在此添加额外的初始化
    SetIcon(theApp.GetMenuIcon(IDI_SETTINGS), FALSE);       // 设置小图标

    //创建子对话框
    m_tab1_dlg.Create(IDD_MAIN_WND_SETTINGS_DIALOG, &m_tab);
    m_tab2_dlg.Create(IDD_TASKBAR_SETTINGS_DIALOG, &m_tab);
    m_tab3_dlg.Create(IDD_GENERAL_SETTINGS_DIALOG, &m_tab);

    //保存子对话框
    m_tab_vect.push_back(&m_tab1_dlg);
    m_tab_vect.push_back(&m_tab2_dlg);
    m_tab_vect.push_back(&m_tab3_dlg);

    //获取子对话框的初始高度
    for (const auto* pDlg : m_tab_vect)
    {
        CRect rect;
        pDlg->GetWindowRect(rect);
        m_tab_height.push_back(rect.Height());
    }

    //添加对话框
    m_tab.AddWindow(&m_tab1_dlg, CCommon::LoadText(IDS_MAIN_WINDOW_SETTINGS));
    m_tab.AddWindow(&m_tab2_dlg, CCommon::LoadText(IDS_TASKBAR_WINDOW_SETTINGS));
    m_tab.AddWindow(&m_tab3_dlg, CCommon::LoadText(IDS_GENERAL_SETTINGS));

    //为每个标签添加图标
    CImageList ImageList;
    ImageList.Create(theApp.DPI(16), theApp.DPI(16), ILC_COLOR32 | ILC_MASK, 2, 2);
    ImageList.Add(theApp.GetMenuIcon(IDI_MAIN_WINDOW));
    ImageList.Add(theApp.GetMenuIcon(IDI_TASKBAR_WINDOW));
    ImageList.Add(theApp.GetMenuIcon(IDI_SETTINGS));
    m_tab.SetImageList(&ImageList);
    ImageList.Detach();

    // Fluent 主题：标题栏、背景/文字、字体；高对比度时自动回退到系统默认
    m_fluent.Apply(this, (COLORREF)-1);
    if (CFluentTheme::Instance().IsEnabled())
    {
        // 启用主题时标签页使用自绘（保留原有 TCN_SELCHANGE 与键盘流程）；
        // 加 TCS_FIXEDWIDTH 才能让 SetItemSize 生效（否则按文字自适应宽度，图标+文字会被省略）
        m_tab.ModifyStyle(0, TCS_OWNERDRAWFIXED | TCS_FIXEDWIDTH);
    }
    UpdateTabItemSize();
    m_tab.AdjustTabWindowSize();

    //为每个子窗口设置滚动信息
    for (size_t i = 0; i < m_tab_vect.size(); i++)
    {
        m_tab_vect[i]->SetScrollbarInfo(m_tab.m_tab_rect.Height(), m_tab_height[i]);
    }

    //设置默认选中的标签
    if (m_tab_selected < 0 || m_tab_selected >= m_tab.GetItemCount())
        m_tab_selected = 0;
    m_tab.SetCurTab(m_tab_selected);

    return TRUE;  // return TRUE unless you set the focus to a control
                  // 异常: OCX 属性页应返回 FALSE
}


void COptionsDlg::OnOK()
{
    // TODO: 在此添加专用代码和/或调用基类
    m_tab1_dlg.OnOK();
    m_tab2_dlg.OnOK();
    m_tab3_dlg.OnOK();

    CBaseDialog::OnOK();
}


void COptionsDlg::OnSize(UINT nType, int cx, int cy)
{
    CBaseDialog::OnSize(nType, cx, cy);

    // TODO: 在此处添加消息处理程序代码
    if (nType != SIZE_MINIMIZED)
    {
        //为每个子窗口设置滚动信息
        for (size_t i = 0; i < m_tab_vect.size(); i++)
        {
            m_tab_vect[i]->SetScrollbarInfo(m_tab.m_tab_rect.Height(), m_tab_height[i]);
        }
    }
}


void COptionsDlg::OnCancel()
{
    // TODO: 在此添加专用代码和/或调用基类
    m_tab3_dlg.OnCancel();

    CBaseDialog::OnCancel();
}


void COptionsDlg::OnBnClickedApplyButton()
{
    m_tab2_dlg.SaveColorSettingToDefaultStyle();
    ::SendMessage(theApp.m_pMainWnd->GetSafeHwnd(), WM_SETTINGS_APPLIED, (WPARAM)this, 0);
    for (size_t i = 0; i < m_tab_vect.size(); i++)
    {
        m_tab_vect[i]->OnSettingsApplied();
    }
}


HBRUSH COptionsDlg::OnCtlColor(CDC* pDC, CWnd* pWnd, UINT nCtlColor)
{
    HBRUSH hbr = CBaseDialog::OnCtlColor(pDC, pWnd, nCtlColor);
    return m_fluent.OnCtlColor(pDC, pWnd, nCtlColor, hbr);
}


void COptionsDlg::OnSettingChange(UINT uFlags, LPCTSTR lpszSection)
{
    CBaseDialog::OnSettingChange(uFlags, lpszSection);

    // 系统深浅色/强调色/高对比度变化后重新应用主题
    m_fluent.Apply(this, (COLORREF)-1);
    CFluentTheme& theme = CFluentTheme::Instance();
    if (theme.IsEnabled())
    {
        m_tab.ModifyStyle(0, TCS_OWNERDRAWFIXED | TCS_FIXEDWIDTH);
    }
    else
    {
        m_tab.ModifyStyle(TCS_OWNERDRAWFIXED | TCS_FIXEDWIDTH, 0);
    }
    UpdateTabItemSize();
    m_tab.AdjustTabWindowSize();
    m_tab.Invalidate(TRUE);

    // 标签子对话框是子窗口，收不到系统广播，需要逐个转发
    for (auto* pDlg : m_tab_vect)
    {
        if (pDlg != nullptr && pDlg->GetSafeHwnd() != nullptr)
            pDlg->SendMessage(WM_SETTINGCHANGE, uFlags, reinterpret_cast<LPARAM>(lpszSection));
    }
    Invalidate(TRUE);
}


void COptionsDlg::OnDrawItem(int nIDCtl, LPDRAWITEMSTRUCT lpDrawItemStruct)
{
    if (nIDCtl == IDC_TAB1 && lpDrawItemStruct != nullptr && lpDrawItemStruct->CtlType == ODT_TAB)
    {
        DrawTabItem(lpDrawItemStruct);
        return;
    }
    CBaseDialog::OnDrawItem(nIDCtl, lpDrawItemStruct);
}


void COptionsDlg::UpdateTabItemSize()
{
    // 高对比度/未启用主题时沿用原尺寸，由系统原生绘制
    if (!CFluentTheme::Instance().IsEnabled())
    {
        m_tab.SetItemSize(CSize(theApp.DPI(60), theApp.DPI(24)));
        return;
    }

    // 自绘标签按当前字体实际文字宽度计算，避免较长标签（如“任务栏窗口设置”）被省略
    CString labels[3] = {
        CCommon::LoadText(IDS_MAIN_WINDOW_SETTINGS),
        CCommon::LoadText(IDS_TASKBAR_WINDOW_SETTINGS),
        CCommon::LoadText(IDS_GENERAL_SETTINGS)
    };
    CClientDC dc(&m_tab);
    CFont* old_font = dc.SelectObject(CFont::FromHandle(CFluentTheme::Instance().GetFont(GetSafeHwnd())));
    int max_cx = 0;
    int max_cy = 0;
    for (const auto& label : labels)
    {
        CSize sz = dc.GetTextExtent(label);
        max_cx = max(max_cx, sz.cx);
        max_cy = max(max_cy, sz.cy);
    }
    if (old_font != nullptr)
        dc.SelectObject(old_font);

    const int icon_size = theApp.DPI(16);
    int width = max_cx + icon_size + theApp.DPI(8) + theApp.DPI(6) + theApp.DPI(4) + theApp.DPI(6);
    int height = max(theApp.DPI(26), max_cy + theApp.DPI(8));
    // 标签必须保持单行：CTabCtrlEx::CalSubWindowSize 按单行标签高度计算子对话框区域，
    // 过长语言（如法语/德语）的标签限制在可用宽度内，由自绘文字省略号处理。
    CRect tab_rc;
    m_tab.GetClientRect(&tab_rc);
    const int max_width = tab_rc.Width() / 3;
    if (max_width > 0 && width > max_width)
        width = max_width;
    m_tab.SetItemSize(CSize(width, height));
}


void COptionsDlg::DrawTabItem(LPDRAWITEMSTRUCT dis)
{
    CFluentTheme& theme = CFluentTheme::Instance();
    const FluentThemeColors& colors = theme.Colors();
    CDC* pDC = CDC::FromHandle(dis->hDC);
    if (pDC == nullptr)
        return;

    const CRect rc = dis->rcItem;
    const int index = static_cast<int>(dis->itemID);
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;

    // 背景与选中强调条
    pDC->FillSolidRect(rc, selected ? colors.hot_bg : colors.window_bg);
    if (selected)
    {
        CRect bar = rc;
        bar.top = bar.bottom - theApp.DPI(2);
        pDC->FillSolidRect(bar, colors.accent);
    }

    // 图标
    int text_left = rc.left + theApp.DPI(8);
    HIMAGELIST hImageList = m_tab.GetImageList() != nullptr ? m_tab.GetImageList()->GetSafeHandle() : nullptr;
    const int icon_size = theApp.DPI(16);
    if (hImageList != nullptr && index >= 0)
    {
        const int x = rc.left + theApp.DPI(8);
        const int y = rc.top + (rc.Height() - icon_size) / 2;
        if (ImageList_Draw(hImageList, index, dis->hDC, x, y, ILD_TRANSPARENT))
            text_left = x + icon_size + theApp.DPI(6);
    }

    // 标签文字
    wchar_t text[128]{};
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = text;
    item.cchTextMax = _countof(text);
    ::SendMessageW(m_tab.GetSafeHwnd(), TCM_GETITEMW, index, reinterpret_cast<LPARAM>(&item));

    CRect text_rc = rc;
    text_rc.left = text_left;
    text_rc.right -= theApp.DPI(4);
    pDC->SetBkMode(TRANSPARENT);
    pDC->SetTextColor(selected ? colors.accent : colors.text);
    CFont* old_font = pDC->SelectObject(CFont::FromHandle(theme.GetFont(GetSafeHwnd())));
    pDC->DrawTextW(text, text_rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (old_font != nullptr)
        pDC->SelectObject(old_font);

    // 焦点态：强调色焦点框
    if ((dis->itemState & ODS_FOCUS) != 0)
    {
        CRect focus_rc = rc;
        focus_rc.DeflateRect(theApp.DPI(2), theApp.DPI(2));
        theme.DrawFocusFrame(pDC, focus_rc, true);
    }
}
