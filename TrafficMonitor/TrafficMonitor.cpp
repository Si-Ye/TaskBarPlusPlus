
// TrafficMonitor.cpp : 定义应用程序的类行为。
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "TrafficMonitorDlg.h"
#include "crashtool.h"
#include "UpdateHelper.h"
#include "Test.h"
#include "WIC.h"
#include "auto_start_helper.h"
#include "AppAlreadyRuningDlg.h"
#include "WindowsSettingHelper.h"
#include "ForkConfig.h"
#include "SkinManager.h"
#include "SettingsHelper.h"
#include "PluginIsolation.h"
#ifndef DISABLE_WINDOWS_WEB_EXPERIENCE_DETECTOR
#include "winrt/base.h"
#endif
#include <gdiplus.h>
#include <shellapi.h>
#include <cmath>
#include <algorithm>

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

//TaskBarPlusPlus: 全局热键字符串解析（如 "Ctrl+Alt+P"）
namespace
{
    std::wstring TrimHotkeyToken(const std::wstring& s)
    {
        size_t b = 0, e = s.size();
        while (b < e && (s[b] == L' ' || s[b] == L'\t')) ++b;
        while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t')) --e;
        return s.substr(b, e - b);
    }

    bool ParseHotkeyKeyToken(const std::wstring& token, UINT& vk)
    {
        if (token.size() == 1)
        {
            wchar_t c = token[0];
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
            if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9'))
            {
                vk = static_cast<UINT>(c);
                return true;
            }
        }
        if (token.size() >= 2 && (token[0] == L'F' || token[0] == L'f'))
        {
            int number = 0;
            bool digits_ok = true;
            for (size_t i = 1; i < token.size(); ++i)
            {
                if (token[i] < L'0' || token[i] > L'9') { digits_ok = false; break; }
                number = number * 10 + static_cast<int>(token[i] - L'0');
            }
            if (digits_ok && number >= 1 && number <= 24)
            {
                vk = VK_F1 + static_cast<UINT>(number - 1);
                return true;
            }
        }
        struct KeyName { const wchar_t* name; UINT vk; };
        static const KeyName names[] = {
            { L"SPACE", VK_SPACE }, { L"TAB", VK_TAB }, { L"ENTER", VK_RETURN }, { L"ESC", VK_ESCAPE },
            { L"ESCAPE", VK_ESCAPE }, { L"HOME", VK_HOME }, { L"END", VK_END }, { L"INSERT", VK_INSERT },
            { L"DELETE", VK_DELETE }, { L"PAGEUP", VK_PRIOR }, { L"PAGEDOWN", VK_NEXT },
            { L"UP", VK_UP }, { L"DOWN", VK_DOWN }, { L"LEFT", VK_LEFT }, { L"RIGHT", VK_RIGHT }
        };
        for (const auto& key : names)
        {
            if (_wcsicmp(token.c_str(), key.name) == 0) { vk = key.vk; return true; }
        }
        return false;
    }

    bool ParseHotkeyString(const std::wstring& text, UINT& mods, UINT& vk)
    {
        mods = MOD_NOREPEAT;
        vk = 0;
        bool have_key = false;
        size_t start = 0;
        while (start <= text.size())
        {
            const size_t pos = text.find(L'+', start);
            const std::wstring token = TrimHotkeyToken(text.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
            start = (pos == std::wstring::npos) ? text.size() + 1 : pos + 1;
            if (token.empty()) return false;
            if (_wcsicmp(token.c_str(), L"CTRL") == 0 || _wcsicmp(token.c_str(), L"CONTROL") == 0)
                mods |= MOD_CONTROL;
            else if (_wcsicmp(token.c_str(), L"ALT") == 0)
                mods |= MOD_ALT;
            else if (_wcsicmp(token.c_str(), L"SHIFT") == 0)
                mods |= MOD_SHIFT;
            else if (_wcsicmp(token.c_str(), L"WIN") == 0 || _wcsicmp(token.c_str(), L"WINDOWS") == 0)
                mods |= MOD_WIN;
            else
            {
                UINT code = 0;
                if (have_key || !ParseHotkeyKeyToken(token, code)) return false;
                vk = code;
                have_key = true;
            }
        }
        return have_key && (mods & ~MOD_NOREPEAT) != 0;
    }
}


// CTrafficMonitorApp

BEGIN_MESSAGE_MAP(CTrafficMonitorApp, CWinApp)
    //ON_COMMAND(ID_HELP, &CWinApp::OnHelp)
    ON_COMMAND(ID_HELP, &CTrafficMonitorApp::OnHelp)
    ON_COMMAND(ID_FREQUENTY_ASKED_QUESTIONS, &CTrafficMonitorApp::OnFrequentyAskedQuestions)
    ON_COMMAND(ID_UPDATE_LOG, &CTrafficMonitorApp::OnUpdateLog)
END_MESSAGE_MAP()


CTrafficMonitorApp* CTrafficMonitorApp::self = NULL;


// CTrafficMonitorApp 构造
CTrafficMonitorApp::CTrafficMonitorApp()
{
    self = this;
    // 支持重新启动管理器
    //m_dwRestartManagerSupportFlags = AFX_RESTART_MANAGER_SUPPORT_RESTART;

    // TODO: 在此处添加构造代码，
    // 将所有重要的初始化放置在 InitInstance 中
    CRASHREPORT::StartCrashReport();
#ifndef DISABLE_WINDOWS_WEB_EXPERIENCE_DETECTOR
    if (m_win_version.IsWindows11OrLater())
        winrt::init_apartment();
#endif

    CheckWindows11Taskbar();
    m_theme_color = CCommon::GetWindowsThemeColor();
}

void CTrafficMonitorApp::LoadLanguageConfig(CSettingsHelper& ini)
{
    m_general_data.language.fromConfigString(ini.GetString(_T("general"), _T("language"), L""));
}

void CTrafficMonitorApp::LoadConfig(CSettingsHelper& ini)
{

    //常规设置
    // TaskBarPlusPlus: the inherited updater pointed to the old fork's releases. It is disabled so this product never upgrades into another build.
    m_general_data.check_update_when_start = false;
    //m_general_data.allow_skin_cover_font = ini.GetBool(_T("general"), _T("allow_skin_cover_font"), true);
    //m_general_data.allow_skin_cover_text = ini.GetBool(_T("general"), _T("allow_skin_cover_text"), true);
    m_general_data.show_all_interface = ini.GetBool(L"general", L"show_all_interface", false);
    //Fork: everything (updates, plugin and skin lists) comes from GitHub; the Gitee option is hidden in the settings
    m_general_data.update_source = static_cast<int>(CUpdateHelper::UpdateSource::GitHubSource);
    m_general_data.cpu_usage_acquire_method = static_cast<GeneralSettingData::CpuUsageAcquireMethod>(ini.GetInt(L"general", L"cpu_usage_acquire_method", GeneralSettingData::CA_PDH));
    m_general_data.monitor_time_span = ini.GetInt(L"general", L"monitor_time_span", 1000);
    if (m_general_data.monitor_time_span < MONITOR_TIME_SPAN_MIN || m_general_data.monitor_time_span > MONITOR_TIME_SPAN_MAX)
        m_general_data.monitor_time_span = 1000;
    m_general_data.hard_disk_name = ini.GetString(L"general", L"hard_disk_name", L"");
    m_general_data.cpu_core_name = ini.GetString(L"general", L"cpu_core_name", L"Core Average");
    m_general_data.gpu_name = ini.GetString(L"general", L"gpu_name", L"");
    m_general_data.hardware_monitor_item = ini.GetInt(L"general", L"hardware_monitor_item", 0);
    std::vector<std::wstring> connections_hide;
    ini.GetStringList(L"general", L"connections_hide", connections_hide, std::vector<std::wstring>{});
    m_general_data.connections_hide.FromVector(connections_hide);

    //Windows10颜色模式设置
    bool is_windows10_light_theme = CWindowsSettingHelper::IsWindows10LightTheme();
    if (is_windows10_light_theme)
        CCommon::SetColorMode(ColorMode::Light);
    else
        CCommon::SetColorMode(ColorMode::Default);

    //主窗口设置
    m_cfg_data.m_transparency = ini.GetInt(_T("config"), _T("transparency"), 80);
    m_main_wnd_data.m_always_on_top = ini.GetBool(_T("config"), _T("always_on_top"), true);
    m_main_wnd_data.m_lock_window_pos = ini.GetBool(_T("config"), _T("lock_window_pos"), false);
    m_general_data.show_notify_icon = ini.GetBool(_T("config"), _T("show_notify_icon"), true);
    m_cfg_data.m_show_more_info = ini.GetBool(_T("config"), _T("show_cpu_memory"), false);
    m_main_wnd_data.m_mouse_penetrate = ini.GetBool(_T("config"), _T("mouse_penetrate"), false);
    m_cfg_data.m_show_task_bar_wnd = ini.GetBool(_T("config"), _T("show_task_bar_wnd"), false);
    m_cfg_data.m_position_x = ini.GetInt(_T("config"), _T("position_x"), -1);
    m_cfg_data.m_position_y = ini.GetInt(_T("config"), _T("position_y"), -1);
    m_cfg_data.m_auto_select = ini.GetBool(_T("connection"), _T("auto_select"), true);
    m_cfg_data.m_select_all = ini.GetBool(_T("connection"), _T("select_all"), false);
    m_cfg_data.m_hide_main_window = ini.GetBool(_T("config"), _T("hide_main_window"), false);
    m_cfg_data.m_connection_name = CCommon::UnicodeToStr(ini.GetString(L"connection", L"connection_name", L"").c_str());
    m_cfg_data.m_skin_name = ini.GetString(_T("config"), _T("skin_selected"), _T(""));
    if (m_cfg_data.m_skin_name.substr(0, 8) == L".\\skins\\")       //如果读取到的皮肤名称前面有".\\skins\\"，则把它删除。（用于和前一个版本保持兼容性）
        m_cfg_data.m_skin_name = m_cfg_data.m_skin_name.substr(7);
    CSkinManager::SkinNameNormalize(m_cfg_data.m_skin_name);

    m_cfg_data.skin_auto_adapt = ini.GetBool(L"skins", L"skin_auto_adapt", false);
    m_cfg_data.skin_name_dark_mode = ini.GetString(L"skins", L"skin_name_dark_mode", L"");
    m_cfg_data.skin_name_light_mode = ini.GetString(L"skins", L"skin_name_light_mode", L"");

    m_cfg_data.m_notify_icon_selected = ini.GetInt(_T("config"), _T("notify_icon_selected"), (m_win_version.IsWindows7() || m_win_version.IsWindows8Or8point1() ? 2 : m_cfg_data.m_dft_notify_icon));       //Win7/8/8.1默认使用蓝色通知区图标，因为隐藏通知区图标后白色图标会看不清，其他系统默认使用白色图标
    m_cfg_data.m_notify_icon_auto_adapt = ini.GetBool(_T("config"), _T("notify_icon_auto_adapt"), true);
    if (m_cfg_data.m_notify_icon_auto_adapt)
        AutoSelectNotifyIcon();
    m_main_wnd_data.swap_up_down = ini.GetBool(_T("config"), _T("swap_up_down"), false);
    m_main_wnd_data.hide_main_wnd_when_fullscreen = ini.GetBool(_T("config"), _T("hide_main_wnd_when_fullscreen"), true);

    //由于主窗口的文本颜色、字体、显示文本设置不再从配置文件读取，这些设置保存在每个皮肤的单独设置中，因此这里只将它们初始化为固定的值
    m_main_wnd_data.text_colors[TDI_UP] = RGB(255, 255, 255);
    m_main_wnd_data.specify_each_item_color = false;
    m_main_wnd_data.font.name = m_str_table.GetLanguageInfo().default_font_name.c_str();
    m_main_wnd_data.font.size = 10;
    m_main_wnd_data.disp_str.Get(TDI_UP) = CCommon::LoadText(IDS_UPLOAD_DISP, L": ");
    m_main_wnd_data.disp_str.Get(TDI_DOWN) = CCommon::LoadText(IDS_DOWNLOAD_DISP, L": ");
    m_main_wnd_data.disp_str.Get(TDI_CPU) = L"CPU: ";
    m_main_wnd_data.disp_str.Get(TDI_MEMORY) = CCommon::LoadText(IDS_MEMORY_DISP, _T(": "));

    m_main_wnd_data.speed_short_mode = ini.GetBool(_T("config"), _T("speed_short_mode"), false);
    m_main_wnd_data.separate_value_unit_with_space = ini.GetBool(_T("config"), _T("separate_value_unit_with_space"), true);
    m_main_wnd_data.show_tool_tip = ini.GetBool(_T("config"), _T("show_tool_tip"), true);
    m_main_wnd_data.memory_display = static_cast<MemoryDisplay>(ini.GetInt(L"config", L"memory_display", static_cast<int>(MemoryDisplay::USAGE_PERCENTAGE)));
    m_main_wnd_data.unit_byte = ini.GetBool(_T("config"), _T("unit_byte"), true);
    m_main_wnd_data.speed_unit = static_cast<SpeedUnit>(ini.GetInt(_T("config"), _T("speed_unit"), 0));
    m_main_wnd_data.hide_unit = ini.GetBool(_T("config"), _T("hide_unit"), false);
    m_main_wnd_data.hide_percent = ini.GetBool(_T("config"), _T("hide_percent"), false);
    m_main_wnd_data.double_click_action = static_cast<DoubleClickAction>(ini.GetInt(_T("config"), _T("double_click_action"), 0));
    m_main_wnd_data.double_click_exe = ini.GetString(L"config", L"double_click_exe", (theApp.m_system_dir + L"\\Taskmgr.exe").c_str());

    m_main_wnd_data.m_alow_out_of_border = ini.GetBool(_T("config"), _T("alow_out_of_border"), false);

    m_general_data.traffic_tip_enable = ini.GetBool(L"notify_tip", L"traffic_tip_enable", false);
    m_general_data.traffic_tip_value = ini.GetInt(L"notify_tip", L"traffic_tip_value", 200);
    m_general_data.traffic_tip_unit = ini.GetInt(L"notify_tip", L"traffic_tip_unit", 0);
    m_general_data.memory_usage_tip.enable = ini.GetBool(L"notify_tip", L"memory_usage_tip_enable", false);
    m_general_data.memory_usage_tip.tip_value = ini.GetInt(L"notify_tip", L"memory_tip_value", 80);
    m_general_data.cpu_temp_tip.enable = ini.GetBool(L"notify_tip", L"cpu_temperature_tip_enable", false);
    m_general_data.cpu_temp_tip.tip_value = ini.GetInt(L"notify_tip", L"cpu_temperature_tip_value", 80);
    m_general_data.gpu_temp_tip.enable = ini.GetBool(L"notify_tip", L"gpu_temperature_tip_enable", false);
    m_general_data.gpu_temp_tip.tip_value = ini.GetInt(L"notify_tip", L"gpu_temperature_tip_value", 80);
    m_general_data.hdd_temp_tip.enable = ini.GetBool(L"notify_tip", L"hdd_temperature_tip_enable", false);
    m_general_data.hdd_temp_tip.tip_value = ini.GetInt(L"notify_tip", L"hdd_temperature_tip_value", 80);
    m_general_data.mainboard_temp_tip.enable = ini.GetBool(L"notify_tip", L"mainboard_temperature_tip_enable", false);
    m_general_data.mainboard_temp_tip.tip_value = ini.GetInt(L"notify_tip", L"mainboard_temperature_tip_value", 80);

    //任务栏窗口设置
    m_taskbar_data.back_color = ini.GetInt(_T("task_bar"), _T("task_bar_back_color"), m_taskbar_data.dft_back_color);
    m_taskbar_data.transparent_color = ini.GetInt(_T("task_bar"), _T("transparent_color"), m_taskbar_data.dft_transparent_color);
    if (m_taskbar_data.IsTaskbarTransparent()) //如果任务栏背景透明，则需要将颜色转换一下
    {
        CCommon::TransparentColorConvert(m_taskbar_data.back_color);
        CCommon::TransparentColorConvert(m_taskbar_data.transparent_color);
    }
    m_taskbar_data.status_bar_color = ini.GetInt(_T("task_bar"), _T("status_bar_color"), m_taskbar_data.dft_status_bar_color);
    //m_taskbar_data.text_color = GetPrivateProfileInt(_T("task_bar"), _T("task_bar_text_color"), 0x00ffffffU, m_config_path.c_str());
    ini.LoadTaskbarWndColors(_T("task_bar"), _T("task_bar_text_color"), m_taskbar_data.text_colors, m_taskbar_data.dft_text_colors);
    m_taskbar_data.specify_each_item_color = ini.GetBool(L"task_bar", L"specify_each_item_color", false);
    //m_cfg_data.m_tbar_show_cpu_memory = ini.GetBool(_T("task_bar"), _T("task_bar_show_cpu_memory"), false);
    m_taskbar_data.display_item.FromInt(ini.GetInt(L"task_bar", L"tbar_display_item", DisplayItemSet{ TDI_UP, TDI_DOWN }.ToInt()));
    m_taskbar_data.show_taskbar_wnd_in_secondary_display = ini.GetBool(L"task_bar", L"show_taskbar_wnd_in_secondary_display", false);
    m_taskbar_data.secondary_display_index = ini.GetInt(L"task_bar", L"secondary_display_index", 0);

    //不含温度监控的版本，不显示温度监控相关项目
#ifdef WITHOUT_TEMPERATURE
    m_taskbar_data.display_item.Remove(TDI_CPU_TEMP);
    m_taskbar_data.display_item.Remove(TDI_GPU_TEMP);
    m_taskbar_data.display_item.Remove(TDI_HDD_TEMP);
    m_taskbar_data.display_item.Remove(TDI_MAIN_BOARD_TEMP);
    m_taskbar_data.display_item.Remove(TDI_MEMORY_TEMP);
#endif

    //如果选项设置中关闭了某个硬件监控，则不显示对应的温度监控相关项目
    if (!m_general_data.IsHardwareEnable(HI_CPU))
        m_taskbar_data.display_item.Remove(TDI_CPU_TEMP);
    if (!m_general_data.IsHardwareEnable(HI_GPU))
    {
        m_taskbar_data.display_item.Remove(TDI_GPU_TEMP);
    }
    if (!m_general_data.IsHardwareEnable(HI_HDD))
    {
        m_taskbar_data.display_item.Remove(TDI_HDD_TEMP);
    }
    if (!m_general_data.IsHardwareEnable(HI_MBD))
    {
        m_taskbar_data.display_item.Remove(TDI_MAIN_BOARD_TEMP);
        m_taskbar_data.display_item.Remove(TDI_MEMORY_TEMP);
    }

    //m_taskbar_data.swap_up_down = ini.GetBool(_T("task_bar"), _T("task_bar_swap_up_down"), false);

    if (m_taskbar_data.back_color == 0 && !m_taskbar_data.text_colors.empty() && m_taskbar_data.text_colors.begin()->second.label == 0)     //万一读取到的背景色和文本颜色都为0（黑色），则将文本色和背景色设置成默认颜色
    {
        m_taskbar_data.back_color = m_taskbar_data.dft_back_color;
        m_taskbar_data.text_colors.begin()->second.label = m_taskbar_data.dft_text_colors;
    }

    FontInfo default_font;
    default_font.name = m_str_table.GetLanguageInfo().default_font_name.c_str();
    default_font.size = 9;
    ini.LoadFontData(_T("task_bar"), m_taskbar_data.font, default_font);

    //载入显示文本设置
    ini.LoadDisplayStr(L"task_bar", m_taskbar_data.disp_str, false);
    ini.LoadPluginDisplayStr(L"plugin_display_str_taskbar_window", m_taskbar_data.disp_str, false);

    m_taskbar_data.tbar_wnd_on_left = ini.GetBool(_T("task_bar"), _T("task_bar_wnd_on_left"), false);
    m_taskbar_data.speed_short_mode = ini.GetBool(_T("task_bar"), _T("task_bar_speed_short_mode"), true);
    m_taskbar_data.tbar_wnd_snap = ini.GetBool(_T("task_bar"), _T("task_bar_wnd_snap"), false);
    m_taskbar_data.unit_byte = ini.GetBool(_T("task_bar"), _T("unit_byte"), true);
    m_taskbar_data.speed_unit = static_cast<SpeedUnit>(ini.GetInt(_T("task_bar"), _T("task_bar_speed_unit"), 0));
    m_taskbar_data.hide_unit = ini.GetBool(_T("task_bar"), _T("task_bar_hide_unit"), false);
    m_taskbar_data.hide_percent = ini.GetBool(_T("task_bar"), _T("task_bar_hide_percent"), false);
    m_taskbar_data.value_right_align = ini.GetBool(_T("task_bar"), _T("value_right_align"), true);
    m_taskbar_data.horizontal_arrange = ini.GetBool(_T("task_bar"), _T("horizontal_arrange"), false);
    m_taskbar_data.show_status_bar = ini.GetBool(_T("task_bar"), _T("show_status_bar"), true);
    m_taskbar_data.separate_value_unit_with_space = ini.GetBool(_T("task_bar"), _T("separate_value_unit_with_space"), true);
    m_taskbar_data.show_tool_tip = ini.GetBool(_T("task_bar"), _T("show_tool_tip"), true);
    m_taskbar_data.digits_number = ini.GetInt(_T("task_bar"), _T("digits_number"), 4);
    m_taskbar_data.memory_display = static_cast<MemoryDisplay>(ini.GetInt(L"task_bar", L"memory_display", static_cast<int>(MemoryDisplay::USAGE_PERCENTAGE)));
    m_taskbar_data.double_click_action = static_cast<DoubleClickAction>(ini.GetInt(_T("task_bar"), _T("double_click_action"), 0));
    m_taskbar_data.double_click_exe = ini.GetString(L"task_bar", L"double_click_exe", (theApp.m_system_dir + L"\\Taskmgr.exe").c_str());
    m_taskbar_data.cm_graph_type = ini.GetBool(_T("task_bar"), _T("cm_graph_type"), true);
    m_taskbar_data.show_graph_dashed_box = ini.GetBool(L"task_bar", L"show_graph_dashed_box", false);
    m_taskbar_data.item_space = ini.GetInt(L"task_bar", L"item_space", 8);
    m_taskbar_data.vertical_margin = ini.GetInt(L"task_bar", L"vertical_margin", 0);
    m_taskbar_data.window_offset_top = ini.GetInt(L"task_bar", L"window_offset_top", 0);
    m_taskbar_data.window_offset_left = ini.GetInt(L"task_bar", L"window_offset_left", 0);
    m_taskbar_data.ValidItemSpace();
    m_taskbar_data.ValidWindowOffsetTop();
    m_taskbar_data.ValidWindowOffsetLeft();
    m_taskbar_data.avoid_overlap_with_widgets = ini.GetBool(_T("task_bar"), _T("avoid_overlap_with_widgets"), false);
    m_taskbar_data.taskbar_left_space_win11 = ini.GetInt(L"task_bar", L"taskbar_left_space_win11", 160);
    m_taskbar_data.taskbar_right_space_win11 = ini.GetInt(L"task_bar", L"taskbar_right_space_win11", 280);
    m_taskbar_data.taskbar_layout_engine = IsWindows11Taskbar() ||
        ini.GetBool(L"task_bar", L"taskbar_layout_engine", true);
    m_taskbar_data.taskbar_compress_spacing = ini.GetBool(L"task_bar", L"taskbar_compress_spacing", true);
    m_taskbar_data.taskbar_max_rows = ini.GetInt(L"task_bar", L"taskbar_max_rows", 2);
    m_taskbar_data.taskbar_min_items = ini.GetInt(L"task_bar", L"taskbar_min_items", 2);
    m_taskbar_data.taskbar_show_stable_ticks = ini.GetInt(L"task_bar", L"taskbar_show_stable_ticks", 3);
    m_taskbar_data.taskbar_probe_ttl_ms = ini.GetInt(L"task_bar", L"taskbar_probe_ttl_ms", 5000);
    m_taskbar_data.taskbar_probe_max_stale_ms = ini.GetInt(L"task_bar", L"taskbar_probe_max_stale_ms", 30000);
    m_taskbar_data.taskbar_retry_base_ms = ini.GetInt(L"task_bar", L"taskbar_retry_base_ms", 1000);
    m_taskbar_data.taskbar_retry_max_ms = ini.GetInt(L"task_bar", L"taskbar_retry_max_ms", 30000);

    if (m_win_version.IsWindows10OrLater())     //只有Win10才支持自动适应系统深色/浅色主题
        m_taskbar_data.auto_adapt_light_theme = ini.GetBool(L"task_bar", L"auto_adapt_light_theme", false);
    else
        m_taskbar_data.auto_adapt_light_theme = false;
    m_taskbar_data.dark_default_style = ini.GetInt(L"task_bar", L"dark_default_style", 0);
    m_taskbar_data.light_default_style = ini.GetInt(L"task_bar", L"light_default_style", TASKBAR_DEFAULT_LIGHT_STYLE_INDEX);

    if (m_win_version.IsWindows8OrLater())
        m_taskbar_data.auto_set_background_color = ini.GetBool(L"task_bar", L"auto_set_background_color", false);
    else
        m_taskbar_data.auto_set_background_color = false;

    m_taskbar_data.item_order.Init();
    m_taskbar_data.item_order.FromString(ini.GetString(L"task_bar", L"item_order", L""));
    m_taskbar_data.plugin_display_item.FromString(ini.GetString(L"task_bar", L"plugin_display_item", L""));
    m_taskbar_data.auto_save_taskbar_color_settings_to_preset = ini.GetBool(L"task_bar", L"auto_save_taskbar_color_settings_to_preset", true);

    m_taskbar_data.show_netspeed_figure = ini.GetBool(L"task_bar", L"show_netspeed_figure", true);
    m_taskbar_data.netspeed_figure_max_value = ini.GetInt(L"task_bar", L"netspeed_figure_max_value", 10);
    m_taskbar_data.netspeed_figure_max_value_unit = ini.GetInt(L"task_bar", L"netspeed_figure_max_value_unit", 1);
    m_taskbar_data.graph_color_following_system = ini.GetBool(L"task_bar", L"graph_color_following_system", true);

    if (CTaskBarDlgDrawCommonSupport::CheckSupport())
        m_taskbar_data.disable_d2d = ini.GetBool(L"task_bar", L"disable_d2d", true);
    else
        m_taskbar_data.disable_d2d = true;
    m_taskbar_data.enable_colorful_emoji = ini.GetBool(L"task_bar", L"enable_colorful_emoji", true);

    //其他设置
    //m_cfg_data.m_show_internet_ip = ini.GetBool(L"connection_details", L"show_internet_ip", false);
    m_cfg_data.m_use_log_scale = ini.GetBool(_T("histroy_traffic"), _T("use_log_scale"), true);
    m_cfg_data.m_sunday_first = ini.GetBool(_T("histroy_traffic"), _T("sunday_first"), true);
    m_cfg_data.m_view_type = static_cast<HistoryTrafficViewType>(ini.GetInt(_T("histroy_traffic"), _T("view_type"), static_cast<int>(HistoryTrafficViewType::HV_DAY)));

    m_notify_interval = ini.GetInt(_T("other"), _T("notify_interval"), 60);
    m_exit_when_start_by_restart_manager = ini.GetBool(_T("other"), _T("exit_when_start_by_restart_manager"), true);
    m_debug_log = ini.GetBool(_T("other"), _T("debug_log"), false);
    //由于Win7系统中设置任务栏窗口透明色会导致任务栏窗口不可见，因此默认在Win7中禁用透明色的设定
    m_taksbar_transparent_color_enable = ini.GetBool(L"other", L"taksbar_transparent_color_enable", !m_win_version.IsWindows7());
    m_last_light_mode = ini.GetBool(L"other", L"last_light_mode", CWindowsSettingHelper::IsWindows10LightTheme());
    m_show_mouse_panetrate_tip = ini.GetBool(L"other", L"show_mouse_panetrate_tip", true);
    m_show_dot_net_notinstalled_tip = ini.GetBool(L"other", L"show_dot_net_notinstalled_tip", true);

    //TaskBarPlusPlus: 模块开关（默认：监控开启，提示词库与高级传感器关闭）
    m_module_data.monitor_enabled = ini.GetBool(L"modules", L"monitor_enabled", true);
    m_module_data.prompt_library_enabled = ini.GetBool(L"modules", L"prompt_library_enabled", false);
    m_module_data.advanced_sensors_enabled = ini.GetBool(L"modules", L"advanced_sensors_enabled", false);
    m_module_data.gpu_counters_enabled = ini.GetBool(L"modules", L"gpu_counters_enabled", false);
    // Old explicit opt-outs stay off. New installs opt in to the protected
    // load-only path through default_config.ini. A conflict never grants All.
    m_module_data.gpu_auto_enabled = ini.GetBool(L"modules", L"gpu_auto_enabled", false);
    if (m_module_data.gpu_auto_enabled) m_module_data.gpu_counters_enabled = false;
    m_module_data.hwinfo_shared_enabled = ini.GetBool(L"modules", L"hwinfo_shared_enabled", false);
    m_module_data.click_opens_prompts = ini.GetBool(L"modules", L"click_opens_prompts", false);
    m_module_data.portable_prompts = ini.GetBool(L"modules", L"portable_prompts", false);
    m_taskbar_data.usage_alert = std::clamp(ini.GetInt(L"task_bar", L"usage_alert", 0), 0, 100);
    m_taskbar_data.temperature_alert = std::clamp(ini.GetInt(L"task_bar", L"temperature_alert", 0), 0, 150);
    if (!m_module_data.monitor_enabled) m_general_data.show_notify_icon = true;
    m_module_data.prompt_library_hotkey = ini.GetString(L"modules", L"prompt_library_hotkey", L"Ctrl+Alt+P");
}

void CTrafficMonitorApp::SaveConfig()
{
    CSettingsHelper ini;

    //常规设置
    ini.WriteBool(_T("general"), _T("check_update_when_start"), false);
    //ini.WriteBool(_T("general"), _T("allow_skin_cover_font"), m_general_data.allow_skin_cover_font);
    //ini.WriteBool(_T("general"), _T("allow_skin_cover_text"), m_general_data.allow_skin_cover_text);
    ini.WriteString(_T("general"), _T("language"), m_general_data.language.toConfigString());
    ini.WriteInt(L"general", L"update_source", m_general_data.update_source);
    ini.WriteBool(L"general", L"show_all_interface", m_general_data.show_all_interface);
    ini.WriteInt(L"general", L"cpu_usage_acquire_method", m_general_data.cpu_usage_acquire_method);
    ini.WriteInt(L"general", L"monitor_time_span", m_general_data.monitor_time_span);
    ini.WriteString(L"general", L"hard_disk_name", m_general_data.hard_disk_name);
    ini.WriteString(L"general", L"cpu_core_name", m_general_data.cpu_core_name);
    ini.WriteString(L"general", L"gpu_name", m_general_data.gpu_name);
    ini.WriteInt(L"general", L"hardware_monitor_item", m_general_data.hardware_monitor_item);
    ini.WriteStringList(L"general", L"connections_hide", m_general_data.connections_hide.ToVector());

    //主窗口设置
    ini.WriteInt(L"config", L"transparency", m_cfg_data.m_transparency);
    ini.WriteBool(L"config", L"always_on_top", m_main_wnd_data.m_always_on_top);
    ini.WriteBool(L"config", L"lock_window_pos", m_main_wnd_data.m_lock_window_pos);
    ini.WriteBool(L"config", L"show_notify_icon", m_general_data.show_notify_icon);
    ini.WriteBool(L"config", L"show_cpu_memory", m_cfg_data.m_show_more_info);
    ini.WriteBool(L"config", L"mouse_penetrate", m_main_wnd_data.m_mouse_penetrate);
    ini.WriteBool(L"config", L"show_task_bar_wnd", m_cfg_data.m_show_task_bar_wnd);
    ini.WriteInt(L"config", L"position_x", m_cfg_data.m_position_x);
    ini.WriteInt(L"config", L"position_y", m_cfg_data.m_position_y);
    ini.WriteBool(L"connection", L"auto_select", m_cfg_data.m_auto_select);
    ini.WriteBool(L"connection", L"select_all", m_cfg_data.m_select_all);
    //ini.SaveMainWndColors(L"config", L"text_color", m_main_wnd_data.text_colors);
    //ini.WriteBool(_T("config"), _T("specify_each_item_color"), m_main_wnd_data.specify_each_item_color);
    ini.WriteInt(L"config", L"hide_main_window", m_cfg_data.m_hide_main_window);
    ini.WriteString(L"connection", L"connection_name", CCommon::StrToUnicode(m_cfg_data.m_connection_name.c_str()));
    ini.WriteString(_T("config"), _T("skin_selected"), m_cfg_data.m_skin_name.c_str());

    ini.WriteBool(L"skins", L"skin_auto_adapt", m_cfg_data.skin_auto_adapt);
    ini.WriteString(L"skins", L"skin_name_dark_mode", m_cfg_data.skin_name_dark_mode);
    ini.WriteString(L"skins", L"skin_name_light_mode", m_cfg_data.skin_name_light_mode);

    ini.WriteInt(L"config", L"notify_icon_selected", m_cfg_data.m_notify_icon_selected);
    ini.WriteBool(L"config", L"notify_icon_auto_adapt", m_cfg_data.m_notify_icon_auto_adapt);

    //ini.SaveFontData(L"config", m_main_wnd_data.font);

    ini.WriteBool(L"config", L"swap_up_down", m_main_wnd_data.swap_up_down);
    ini.WriteBool(L"config", L"hide_main_wnd_when_fullscreen", m_main_wnd_data.hide_main_wnd_when_fullscreen);

    //ini.SaveDisplayStr(L"config", m_main_wnd_data.disp_str);
    //ini.SavePluginDisplayStr(L"plugin_display_str_main_window", m_main_wnd_data.disp_str);

    ini.WriteBool(L"config", L"speed_short_mode", m_main_wnd_data.speed_short_mode);
    ini.WriteBool(L"config", L"separate_value_unit_with_space", m_main_wnd_data.separate_value_unit_with_space);
    ini.WriteBool(L"config", L"show_tool_tip", m_main_wnd_data.show_tool_tip);
    ini.WriteInt(L"config", L"memory_display", static_cast<int>(m_main_wnd_data.memory_display));
    ini.WriteBool(L"config", L"unit_byte", m_main_wnd_data.unit_byte);
    ini.WriteInt(L"config", L"speed_unit", static_cast<int>(m_main_wnd_data.speed_unit));
    ini.WriteBool(L"config", L"hide_unit", m_main_wnd_data.hide_unit);
    ini.WriteBool(L"config", L"hide_percent", m_main_wnd_data.hide_percent);
    ini.WriteInt(L"config", L"double_click_action", static_cast<int>(m_main_wnd_data.double_click_action));
    ini.WriteString(L"config", L"double_click_exe", m_main_wnd_data.double_click_exe);

    ini.WriteInt(L"config", L"alow_out_of_border", m_main_wnd_data.m_alow_out_of_border);

    ini.WriteBool(L"notify_tip", L"traffic_tip_enable", m_general_data.traffic_tip_enable);
    ini.WriteInt(L"notify_tip", L"traffic_tip_value", m_general_data.traffic_tip_value);
    ini.WriteInt(L"notify_tip", L"traffic_tip_unit", m_general_data.traffic_tip_unit);
    ini.WriteBool(L"notify_tip", L"memory_usage_tip_enable", m_general_data.memory_usage_tip.enable);
    ini.WriteInt(L"notify_tip", L"memory_tip_value", m_general_data.memory_usage_tip.tip_value);
    ini.WriteBool(L"notify_tip", L"cpu_temperature_tip_enable", m_general_data.cpu_temp_tip.enable);
    ini.WriteInt(L"notify_tip", L"cpu_temperature_tip_value", m_general_data.cpu_temp_tip.tip_value);
    ini.WriteBool(L"notify_tip", L"gpu_temperature_tip_enable", m_general_data.gpu_temp_tip.enable);
    ini.WriteInt(L"notify_tip", L"gpu_temperature_tip_value", m_general_data.gpu_temp_tip.tip_value);
    ini.WriteBool(L"notify_tip", L"hdd_temperature_tip_enable", m_general_data.hdd_temp_tip.enable);
    ini.WriteInt(L"notify_tip", L"hdd_temperature_tip_value", m_general_data.hdd_temp_tip.tip_value);
    ini.WriteBool(L"notify_tip", L"mainboard_temperature_tip_enable", m_general_data.mainboard_temp_tip.enable);
    ini.WriteInt(L"notify_tip", L"mainboard_temperature_tip_value", m_general_data.mainboard_temp_tip.tip_value);

    //任务栏窗口设置
    ini.WriteInt(L"task_bar", L"task_bar_back_color", m_taskbar_data.back_color);
    ini.WriteInt(L"task_bar", L"transparent_color", m_taskbar_data.transparent_color);
    ini.WriteInt(L"task_bar", L"status_bar_color", m_taskbar_data.status_bar_color);
    ini.SaveTaskbarWndColors(L"task_bar", L"task_bar_text_color", m_taskbar_data.text_colors);
    ini.WriteBool(L"task_bar", L"specify_each_item_color", m_taskbar_data.specify_each_item_color);
    //ini.WriteBool(L"task_bar", L"task_bar_show_cpu_memory", m_cfg_data.m_tbar_show_cpu_memory);
    ini.WriteInt(L"task_bar", L"tbar_display_item", m_taskbar_data.display_item.ToInt());
    ini.SaveFontData(L"task_bar", m_taskbar_data.font);
    //ini.WriteBool(L"task_bar", L"task_bar_swap_up_down", m_taskbar_data.swap_up_down);
    ini.WriteBool(L"task_bar", L"show_taskbar_wnd_in_secondary_display", m_taskbar_data.show_taskbar_wnd_in_secondary_display);
    ini.WriteInt(L"task_bar", L"secondary_display_index", m_taskbar_data.secondary_display_index);

    ini.SaveDisplayStr(L"task_bar", m_taskbar_data.disp_str);
    ini.SavePluginDisplayStr(L"plugin_display_str_taskbar_window", m_taskbar_data.disp_str);

    ini.WriteBool(L"task_bar", L"task_bar_wnd_on_left", m_taskbar_data.tbar_wnd_on_left);
    ini.WriteBool(L"task_bar", L"task_bar_wnd_snap", m_taskbar_data.tbar_wnd_snap);
    ini.WriteBool(L"task_bar", L"task_bar_speed_short_mode", m_taskbar_data.speed_short_mode);
    ini.WriteBool(L"task_bar", L"unit_byte", m_taskbar_data.unit_byte);
    ini.WriteInt(L"task_bar", L"task_bar_speed_unit", static_cast<int>(m_taskbar_data.speed_unit));
    ini.WriteBool(L"task_bar", L"task_bar_hide_unit", m_taskbar_data.hide_unit);
    ini.WriteBool(L"task_bar", L"task_bar_hide_percent", m_taskbar_data.hide_percent);
    ini.WriteBool(L"task_bar", L"value_right_align", m_taskbar_data.value_right_align);
    ini.WriteBool(L"task_bar", L"horizontal_arrange", m_taskbar_data.horizontal_arrange);
    ini.WriteBool(L"task_bar", L"show_status_bar", m_taskbar_data.show_status_bar);
    ini.WriteBool(L"task_bar", L"separate_value_unit_with_space", m_taskbar_data.separate_value_unit_with_space);
    ini.WriteBool(L"task_bar", L"show_tool_tip", m_taskbar_data.show_tool_tip);
    ini.WriteInt(L"task_bar", L"digits_number", m_taskbar_data.digits_number);
    ini.WriteInt(L"task_bar", L"memory_display", static_cast<int>(m_taskbar_data.memory_display));
    ini.WriteInt(L"task_bar", L"double_click_action", static_cast<int>(m_taskbar_data.double_click_action));
    ini.WriteString(L"task_bar", L"double_click_exe", m_taskbar_data.double_click_exe);
    ini.WriteBool(L"task_bar", L"cm_graph_type", m_taskbar_data.cm_graph_type);
    ini.WriteBool(L"task_bar", L"show_graph_dashed_box", m_taskbar_data.show_graph_dashed_box);
    ini.WriteInt(L"task_bar", L"item_space", m_taskbar_data.item_space);
    ini.WriteInt(L"task_bar", L"vertical_margin", m_taskbar_data.vertical_margin);
    ini.WriteInt(L"task_bar", L"window_offset_top", m_taskbar_data.window_offset_top);
    ini.WriteInt(L"task_bar", L"window_offset_left", m_taskbar_data.window_offset_left);
    ini.WriteBool(L"task_bar", L"avoid_overlap_with_widgets", m_taskbar_data.avoid_overlap_with_widgets);
    ini.WriteInt(L"task_bar", L"taskbar_left_space_win11", m_taskbar_data.taskbar_left_space_win11);
    ini.WriteInt(L"task_bar", L"taskbar_right_space_win11", m_taskbar_data.taskbar_right_space_win11);
    ini.WriteBool(L"task_bar", L"taskbar_layout_engine", m_taskbar_data.taskbar_layout_engine);
    ini.WriteBool(L"task_bar", L"taskbar_compress_spacing", m_taskbar_data.taskbar_compress_spacing);
    ini.WriteInt(L"task_bar", L"taskbar_max_rows", m_taskbar_data.taskbar_max_rows);
    ini.WriteInt(L"task_bar", L"taskbar_min_items", m_taskbar_data.taskbar_min_items);
    ini.WriteInt(L"task_bar", L"taskbar_show_stable_ticks", m_taskbar_data.taskbar_show_stable_ticks);
    ini.WriteInt(L"task_bar", L"taskbar_probe_ttl_ms", m_taskbar_data.taskbar_probe_ttl_ms);
    ini.WriteInt(L"task_bar", L"taskbar_probe_max_stale_ms", m_taskbar_data.taskbar_probe_max_stale_ms);
    ini.WriteInt(L"task_bar", L"taskbar_retry_base_ms", m_taskbar_data.taskbar_retry_base_ms);
    ini.WriteInt(L"task_bar", L"taskbar_retry_max_ms", m_taskbar_data.taskbar_retry_max_ms);

    ini.WriteBool(L"task_bar", L"auto_adapt_light_theme", m_taskbar_data.auto_adapt_light_theme);
    ini.WriteInt(L"task_bar", L"dark_default_style", m_taskbar_data.dark_default_style);
    ini.WriteInt(L"task_bar", L"light_default_style", m_taskbar_data.light_default_style);
    ini.WriteBool(L"task_bar", L"auto_set_background_color", m_taskbar_data.auto_set_background_color);

    ini.WriteString(L"task_bar", L"item_order", m_taskbar_data.item_order.ToString());
    ini.WriteString(L"task_bar", L"plugin_display_item", m_taskbar_data.plugin_display_item.ToString());
    ini.WriteBool(L"task_bar", L"auto_save_taskbar_color_settings_to_preset", m_taskbar_data.auto_save_taskbar_color_settings_to_preset);

    ini.WriteBool(L"task_bar", L"show_netspeed_figure", m_taskbar_data.show_netspeed_figure);
    ini.WriteInt(L"task_bar", L"netspeed_figure_max_value", m_taskbar_data.netspeed_figure_max_value);
    ini.WriteInt(L"task_bar", L"netspeed_figure_max_value_unit", m_taskbar_data.netspeed_figure_max_value_unit);
    ini.WriteBool(L"task_bar", L"graph_color_following_system", m_taskbar_data.graph_color_following_system);

    ini.WriteBool(L"task_bar", L"disable_d2d", m_taskbar_data.disable_d2d);
    ini.WriteBool(L"task_bar", L"enable_colorful_emoji", m_taskbar_data.enable_colorful_emoji);

    //其他设置
    //ini.WriteBool(L"connection_details", L"show_internet_ip", m_cfg_data.m_show_internet_ip);
    ini.WriteBool(L"histroy_traffic", L"use_log_scale", m_cfg_data.m_use_log_scale);
    ini.WriteBool(L"histroy_traffic", L"sunday_first", m_cfg_data.m_sunday_first);
    ini.WriteInt(L"histroy_traffic", L"view_type", static_cast<int>(m_cfg_data.m_view_type));

    ini.WriteBool(_T("other"), _T("no_multistart_warning"), m_no_multistart_warning);
    ini.WriteBool(_T("other"), _T("exit_when_start_by_restart_manager"), m_exit_when_start_by_restart_manager);
    ini.WriteBool(_T("other"), _T("debug_log"), m_debug_log);
    ini.WriteInt(_T("other"), _T("notify_interval"), m_notify_interval);
    ini.WriteBool(_T("other"), _T("taksbar_transparent_color_enable"), m_taksbar_transparent_color_enable);
    ini.WriteBool(_T("other"), _T("last_light_mode"), m_last_light_mode);
    ini.WriteBool(_T("other"), _T("show_mouse_panetrate_tip"), m_show_mouse_panetrate_tip);
    ini.WriteBool(_T("other"), _T("show_dot_net_notinstalled_tip"), m_show_dot_net_notinstalled_tip);

    ini.WriteString(L"config", L"plugin_disabled", m_cfg_data.plugin_disabled.ToString());

    //TaskBarPlusPlus: 模块开关
    ini.WriteBool(L"modules", L"monitor_enabled", m_module_data.monitor_enabled);
    ini.WriteBool(L"modules", L"prompt_library_enabled", m_module_data.prompt_library_enabled);
    ini.WriteBool(L"modules", L"advanced_sensors_enabled", m_module_data.advanced_sensors_enabled);
    ini.WriteBool(L"modules", L"gpu_counters_enabled", m_module_data.gpu_counters_enabled);
    ini.WriteBool(L"modules", L"gpu_auto_enabled", m_module_data.gpu_auto_enabled);
    ini.WriteBool(L"modules", L"hwinfo_shared_enabled", m_module_data.hwinfo_shared_enabled);
    ini.WriteBool(L"modules", L"click_opens_prompts", m_module_data.click_opens_prompts);
    ini.WriteBool(L"modules", L"portable_prompts", m_module_data.portable_prompts);
    ini.WriteString(L"modules", L"trusted_inprocess_plugins", m_module_data.trusted_inprocess_plugins);
    ini.WriteInt(L"task_bar", L"usage_alert", m_taskbar_data.usage_alert);
    ini.WriteInt(L"task_bar", L"temperature_alert", m_taskbar_data.temperature_alert);
    ini.WriteString(L"modules", L"prompt_library_hotkey", m_module_data.prompt_library_hotkey);

    ini.WriteString(L"app", L"version", VERSION);

    //检查是否保存成功
    if (!ini.Save())
    {
        if (m_cannot_save_config_warning)
        {
            CString info = CCommon::LoadText(IDS_CONNOT_SAVE_CONFIG_WARNING);
            info.Replace(_T("<%file_path%>"), m_config_path.c_str());
            AfxMessageBox(info, MB_ICONWARNING);
        }
        m_cannot_save_config_warning = false;
        return;
    }
}

std::wstring CTrafficMonitorApp::GetPromptLibraryExePath() const
{
    std::wstring dir = m_module_dir;
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/')
        dir.push_back(L'\\');
    return dir + L"PromptLibrary.exe";
}

void CTrafficMonitorApp::UnregisterPromptLibraryHotkey()
{
    CWnd* host = (m_pMainWnd && ::IsWindow(m_pMainWnd->GetSafeHwnd())) ? m_pMainWnd : nullptr;
    if (m_prompt_hotkey_registered && host != nullptr)
        ::UnregisterHotKey(host->GetSafeHwnd(), HOTKEY_ID_PROMPT_LIBRARY);
    m_prompt_hotkey_registered = false;
    if (m_capture_hotkey_registered && host)
        ::UnregisterHotKey(host->GetSafeHwnd(), HOTKEY_ID_PROMPT_CAPTURE);
    m_capture_hotkey_registered = false;
    if (m_focus_hook) ::UnhookWinEvent(m_focus_hook);
    m_focus_hook = nullptr;
    m_prompt_target = nullptr;
    m_prompt_target_pid = 0;
}

void CTrafficMonitorApp::RememberPromptTarget(bool reset)
{
    HWND window = ::GetForegroundWindow();
    if (reset || window == ::GetDesktopWindow() || window == ::GetShellWindow())
    {
        m_prompt_target = nullptr;
        m_prompt_target_pid = 0;
    }
    if (!window || !::IsWindowVisible(window) || window == ::GetShellWindow() || window == ::GetDesktopWindow()) return;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return;
    wchar_t cls[128]{};
    ::GetClassNameW(window, cls, _countof(cls));
    for (auto ignore : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"TBPPPromptLibraryWnd",
                        L"Progman", L"WorkerW", L"#32768", L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland"})
        if (!_wcsicmp(cls, ignore)) return;
    m_prompt_target = window;
    m_prompt_target_pid = pid;
}

static void CALLBACK OnPromptForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    if (theApp.m_module_data.prompt_library_enabled)
        theApp.RememberPromptTarget();
}

bool CTrafficMonitorApp::RegisterPromptLibraryHotkey(bool notify_on_failure)
{
    UnregisterPromptLibraryHotkey();
    CWnd* host = (m_pMainWnd && ::IsWindow(m_pMainWnd->GetSafeHwnd())) ? m_pMainWnd : AfxGetMainWnd();
    if (host == nullptr || !::IsWindow(host->GetSafeHwnd()))
        return false;
    UINT mods = 0, vk = 0;
    const bool parsed = ParseHotkeyString(m_module_data.prompt_library_hotkey, mods, vk);
    bool ok = false;
    if (parsed)
        ok = ::RegisterHotKey(host->GetSafeHwnd(), HOTKEY_ID_PROMPT_LIBRARY, mods, vk) != FALSE;
    m_prompt_hotkey_registered = ok;
    if (!ok && notify_on_failure)
    {
        auto* dlg = dynamic_cast<CTrafficMonitorDlg*>(m_pMainWnd);
        if (dlg != nullptr)
        {
            if (!parsed)
                dlg->ShowNotifyTip(L"提示词库", L"全局热键格式无效（示例：Ctrl+Alt+P）。仍可通过菜单打开提示词库，请检查配置项 prompt_library_hotkey。");
            else if (::GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED)
                dlg->ShowNotifyTip(L"提示词库", L"全局热键已被其他程序占用，已保留菜单入口；可在菜单“提示词库热键”中更换。");
            else
                dlg->ShowNotifyTip(L"提示词库", L"全局热键注册失败，已保留菜单入口；可在菜单“提示词库热键”中更换。");
        }
    }
    m_capture_hotkey_registered = ::RegisterHotKey(host->GetSafeHwnd(), HOTKEY_ID_PROMPT_CAPTURE,
        MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'P') != FALSE;
    m_focus_hook = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        OnPromptForeground, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    RememberPromptTarget();
    return ok;
}

void CTrafficMonitorApp::ClosePromptLibraryPanel()
{
    HWND hwnd = nullptr;
    while ((hwnd = ::FindWindowExW(nullptr, hwnd, L"TBPPPromptLibraryWnd", nullptr)) != nullptr)
        if (m_pMainWnd && ::GetPropW(hwnd, L"TBPP.Controller") == m_pMainWnd->GetSafeHwnd())
            ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void CTrafficMonitorApp::OpenPromptLibrary(bool quick_capture, bool create)
{
    RememberPromptTarget();
    const std::wstring path = GetPromptLibraryExePath();
    auto notify = [this](const wchar_t* msg) {
        auto* dlg = dynamic_cast<CTrafficMonitorDlg*>(m_pMainWnd);
        if (dlg != nullptr)
            dlg->ShowNotifyTip(L"提示词库", msg);
    };
    if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        notify(L"未找到同目录的 PromptLibrary.exe，请重新构建或把它放在 TrafficMonitor.exe 旁边。");
        return;
    }
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring dir = (slash == std::wstring::npos) ? std::wstring() : path.substr(0, slash);
    std::wstring args = quick_capture ? L"--quick-capture" : (create ? L"--new" : L"");
    if (m_pMainWnd)
        args += L" --controller " + std::to_wstring(reinterpret_cast<UINT_PTR>(m_pMainWnd->GetSafeHwnd()));
    if (m_module_data.portable_prompts)
        args += L" --db \"" + m_config_dir + L"prompts.sqlite3\"";
    DWORD current = 0;
    if (m_prompt_target && ::GetWindowThreadProcessId(m_prompt_target, &current) && current == m_prompt_target_pid)
    {
        args += L" --target " + std::to_wstring(reinterpret_cast<UINT_PTR>(m_prompt_target)) + L" " + std::to_wstring(current);
    }
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = m_pMainWnd ? m_pMainWnd->GetSafeHwnd() : nullptr;
    launch.lpFile = path.c_str();
    launch.lpDirectory = dir.c_str();
    launch.lpParameters = args.c_str();
    launch.nShow = SW_SHOWNORMAL;
    bool started = ::ShellExecuteExW(&launch) != FALSE;
    if (launch.hProcess)
    {
        DWORD pid = GetProcessId(launch.hProcess);
        if (pid) ::AllowSetForegroundWindow(pid);
        CloseHandle(launch.hProcess);
    }
    if (!m_module_data.prompt_library_enabled) { m_prompt_target = nullptr; m_prompt_target_pid = 0; }
    if (!started)
        notify(L"无法启动 PromptLibrary.exe，请检查文件是否完整以及是否被安全软件拦截。");
}

void CTrafficMonitorApp::ApplyPromptLibraryEnabled(bool enable, bool notify)
{
    m_module_data.prompt_library_enabled = enable;
    if (enable)
    {
        RegisterPromptLibraryHotkey(notify);
    }
    else
    {
        UnregisterPromptLibraryHotkey();
        ClosePromptLibraryPanel();
    }
}

void CTrafficMonitorApp::ApplyAdvancedSensorsEnabled()
{
    RefreshSensorDemand();
    SyncModuleMenuChecks();
}

std::wstring CTrafficMonitorApp::GetSensorsHelperPath() const
{
    return m_module_dir + L"TrafficMonitorSensors.exe";
}

void CTrafficMonitorApp::StartAdvancedSensors(const std::vector<std::string>& metrics, bool share)
{
    const auto path = GetSensorsHelperPath();
    auto client = std::make_unique<tm_sensors::SensorWorkerClient>();
    client->SetIdleTimeoutMs(60000);
    client->SetAllowedQueries(metrics);
    client->SetHwinfoSharedMemoryEnabled(share);
    // A launch failure enters the existing bounded backoff. Never mutate
    // user settings or fall back to querying the provider inside the host.
    client->Start(path);
    m_using_hwinfo = share;
    m_sensor_client = std::move(client);
}

void CTrafficMonitorApp::StopAdvancedSensors()
{
    if (m_pMainWnd && ::IsWindow(m_pMainWnd->GetSafeHwnd()))
        m_pMainWnd->KillTimer(SENSOR_TIMER);
    m_sensor_client.reset();
    m_sensor_values.clear();
    m_requested_metrics.clear();
    m_last_sample_at = m_next_sample_due = 0;
    m_requested_snapshot = 0;
    m_gpu_snapshot = {};
    m_sensor_interval = 0;
}

void CTrafficMonitorApp::SetSensorInspector(bool open)
{
    if (open == m_sensor_inspector) return;
    m_sensor_inspector = open;
    RefreshSensorDemand();
}

void CTrafficMonitorApp::RefreshSensorDemand()
{
    if (!m_pMainWnd || !::IsWindow(m_pMainWnd->GetSafeHwnd())) return;
    const auto* controller = CTrafficMonitorDlg::Instance();
    if (!controller || !controller->PresentationActive())
    {
        m_gpu.Select(tm_gpu::Mode::Idle);
        StopAdvancedSensors();
        return;
    }
    const unsigned visible = controller->VisibleTaskbarItems();
    m_gpu.Select(controller->GpuDemand());
    const auto gpu = m_gpu.Get();
    std::vector<std::string> needed;
    if (gpu.mode == tm_gpu::Mode::All)
        needed.emplace_back("gpu.load_percent");
    else if (gpu.mode == tm_gpu::Mode::Automatic && gpu.value != tm_gpu::Protected && gpu.value != tm_gpu::Battery)
    {
        SYSTEM_POWER_STATUS power{};
        const bool available = GetSystemPowerStatus(&power) != FALSE;
        // A failed power read grants no counter access. The worker can
        // re-check the metadata later without needing a new shell event.
        if (tm_gpu::PowerBlock(available, power.ACLineStatus, power.SystemStatusFlag) == tm_gpu::Battery)
            m_gpu.Publish(gpu, tm_gpu::Battery);
        else
            needed.emplace_back("gpu.active_load_percent");
    }
    bool share = false;
    if (m_module_data.advanced_sensors_enabled)
    {
        for (const auto& field : SensorFields)
        {
            const bool selected = m_module_data.monitor_enabled && m_cfg_data.m_show_task_bar_wnd &&
                                  (visible & (1u << field.item)) != 0;
            if (!selected && !m_sensor_inspector) continue;
            if (field.unit == ReadingUnit::Memory && !m_module_data.gpu_counters_enabled) continue;
            if ((field.unit == ReadingUnit::Power || field.unit == ReadingUnit::Temperature) &&
                field.item != TDI_ACPI_ZONE)
            {
                if (!m_module_data.hwinfo_shared_enabled) continue;
                share = true;
            }
            needed.emplace_back(field.metric);
        }
    }
    // Discard in-flight reads and close the old process when its permissions
    // shrink, or when a display/power event invalidates the original route.
    if (m_sensor_client && (m_requested_metrics != needed || m_using_hwinfo != share ||
                            m_gpu_snapshot.revision != gpu.revision))
        StopAdvancedSensors();
    if (needed.empty()) return;
    const unsigned interval = max(200, m_general_data.monitor_time_span);
    if (!m_sensor_client)
    {
        StartAdvancedSensors(needed, share);
        m_requested_metrics = std::move(needed);
    }
    else if (m_sensor_interval == interval) return;
    m_sensor_interval = interval;
    m_next_sample_due = 0;
    PollAdvancedSensors();
}

void CTrafficMonitorApp::PollAdvancedSensors()
{
    if (!m_sensor_client || !m_pMainWnd) return;
    const auto now = GetTickCount64();
    tm_sensors::SensorResponse response;
    while (m_sensor_client->Poll(response))
    {
        if (response.id != m_requested_snapshot) continue;
        m_sensor_values.clear();
        for (const auto& v : response.results)
            m_sensor_values[v.metric] = v;
        m_last_sample_at = now;
        const bool automatic = m_gpu_snapshot.mode == tm_gpu::Mode::Automatic;
        const char* metric = automatic ? "gpu.active_load_percent" : "gpu.load_percent";
        bool park = false;
        if (m_gpu_snapshot.mode != tm_gpu::Mode::Idle &&
            std::find(m_requested_metrics.begin(), m_requested_metrics.end(), metric) != m_requested_metrics.end())
        {
            int reading = tm_gpu::Unavailable;
            if (const auto found = m_sensor_values.find(metric); response.ok && found != m_sensor_values.end())
            {
                const auto& value = found->second;
                if (value.valid && value.status == "ok" && value.unit == "%" &&
                    std::isfinite(value.value) && value.value >= 0 && value.value <= 100)
                    reading = static_cast<int>(value.value + .5);
                else if (automatic && value.reason == "display_unconfirmed") reading = tm_gpu::Protected;
                else if (automatic && value.reason == "power_saving") reading = tm_gpu::Battery;
                else if (automatic && value.reason == "display_retry") reading = tm_gpu::Retry;
                else if (value.reason == "warming") reading = tm_gpu::Warming;
            }
            const bool published = m_gpu.Publish(m_gpu_snapshot, reading);
            park = published && (reading == tm_gpu::Protected || reading == tm_gpu::Battery);
            if (published && reading == tm_gpu::Retry && m_requested_metrics.size() == 1)
                m_next_sample_due = (std::max)(m_next_sample_due, now + 5000ULL);
            m_pMainWnd->Invalidate(FALSE);
        }
        if (auto* dlg = CTrafficMonitorDlg::Instance())
            if (auto* bar = dlg->GetTaskbarWindow()) bar->Invalidate(FALSE);
        if (park)
        {
            // No dedicated worker or retry timer when protection is active.
            // Power, route and visibility events establish fresh demand.
            RefreshSensorDemand();
            return;
        }
    }

    const auto interval = static_cast<ULONGLONG>(max(200, m_general_data.monitor_time_span));
    if (now >= m_next_sample_due && !m_sensor_client->PendingCount())
    {
        m_gpu_snapshot = m_gpu.Get();
        m_requested_snapshot = m_sensor_client->Request(m_requested_metrics, 3000);
        m_next_sample_due = now + interval;
        if (!m_requested_snapshot)
        {
            m_sensor_values.clear();
            if (m_gpu_snapshot.mode != tm_gpu::Mode::Idle &&
                m_gpu_snapshot.value != tm_gpu::Protected && m_gpu_snapshot.value != tm_gpu::Battery)
                m_gpu.Publish(m_gpu_snapshot, tm_gpu::Unavailable);
        }
    }
    // Only check soon when a response is actually outstanding. When idle, this
    // timer sleeps until the next configured sample, independently of layout.
    UINT delay = static_cast<UINT>(m_next_sample_due > now ? m_next_sample_due - now : 100);
    if (m_sensor_client->PendingCount()) delay = min(delay, 150U);
    m_pMainWnd->SetTimer(SENSOR_TIMER, max(50U, delay), nullptr);
}

double CTrafficMonitorApp::SensorNumber(const SensorField& field) const
{
    auto it = m_sensor_values.find(field.metric);
    if (it == m_sensor_values.end() || !it->second.valid || !std::isfinite(it->second.value) ||
        GetTickCount64() - m_last_sample_at > static_cast<ULONGLONG>(max(5000, m_general_data.monitor_time_span * 3)))
        return -1;
    return it->second.value;
}

CString CTrafficMonitorApp::SensorText(const SensorField& field) const
{
    double reading = SensorNumber(field);
    if (reading < 0) return L"—";
    CString text;
    switch (field.unit)
    {
    case ReadingUnit::Memory: text.Format(L"%.1f GiB", reading / 1024); break;
    case ReadingUnit::Temperature: text.Format(L"%.0f °C", reading); break;
    case ReadingUnit::Power: text.Format(L"%.1f W", reading); break;
    case ReadingUnit::Throughput:
        text = CCommon::DataSizeToString(static_cast<unsigned long long>(reading), true) + L"/s";
        break;
    }
    return text;
}

CString CTrafficMonitorApp::GpuState(bool compact) const
{
    const auto sample = m_gpu.Get();
    const LANGID language = GetLanguageId();
    const bool zh = PRIMARYLANGID(language ? language : ::GetUserDefaultUILanguage()) == LANG_CHINESE;
    if (m_module_data.GpuMode() == tm_gpu::Mode::Idle)
        return compact ? (zh ? L"关闭" : L"Off") : L"已关闭，可在传感器中选择自动保护";
    if (!m_module_data.monitor_enabled || sample.mode == tm_gpu::Mode::Idle)
        return compact ? (zh ? L"暂停" : L"Idle") : L"未显示负载或监控已暂停";
    switch (sample.value)
    {
    case tm_gpu::Battery:
        return compact ? (zh ? L"省电" : L"Eco") : L"电池或节能模式，已暂停";
    case tm_gpu::Protected:
        return compact ? (zh ? L"保护" : L"Safe") : L"未确认唯一显卡正直连屏幕，已暂停";
    case tm_gpu::Warming:
        return compact ? (zh ? L"等待" : L"…") : L"等待下一次采样";
    case tm_gpu::Retry:
        return compact ? (zh ? L"重试" : L"Wait") : L"正在重新确认显示和供电状态";
    case tm_gpu::Unavailable:
        return compact ? (zh ? L"无值" : L"N/A") : L"系统计数器暂无有效读数";
    default:
        CString text;
        text.Format(L"%d%%", static_cast<int>(sample.value));
        return text;
    }
}

CString CTrafficMonitorApp::SensorState(const SensorField& field) const
{
    if (!m_module_data.advanced_sensors_enabled) return L"高级采集已关闭";
    if (field.unit == ReadingUnit::Memory && !m_module_data.gpu_counters_enabled)
        return m_module_data.gpu_auto_enabled ? L"仅采集负载" : L"显卡计数器已关闭";
    if ((field.unit == ReadingUnit::Power || field.unit == ReadingUnit::Temperature) &&
        field.item != TDI_ACPI_ZONE && !m_module_data.hwinfo_shared_enabled)
        return L"未启用共享传感器";
    auto it = m_sensor_values.find(field.metric);
    if (it == m_sensor_values.end())
        return m_sensor_client && m_sensor_client->IsRunning() ? L"等待读数" : L"未采集";
    if (it->second.status == "stale" || (it->second.valid && SensorNumber(field) < 0))
        return L"读数已过期";
    if (it->second.valid) return SensorText(field);
    if (it->second.provider == "hwinfo-shared-memory") return L"未收到共享读数";
    return L"不可用";
}

void CTrafficMonitorApp::ShowAdvancedSensorsStatus()
{
    if (auto* dlg = CTrafficMonitorDlg::Instance())
        dlg->ShowNativeSettings(1);
}

void CTrafficMonitorApp::LoadPluginDisabledSettings(CSettingsHelper& ini)
{
    m_cfg_data.plugin_disabled.FromString(ini.GetString(L"config", L"plugin_disabled", L""));
    m_module_data.trusted_inprocess_plugins = ini.GetString(L"modules", L"trusted_inprocess_plugins", L"");
    std::vector<std::wstring> trusted;
    CCommon::StringSplit(m_module_data.trusted_inprocess_plugins, L'|', trusted);
    m_plugins.SetTrustedInProcessPlugins(trusted);
}

bool CTrafficMonitorApp::LoadGlobalConfig()
{
    bool portable_mode_default{ false };
    wstring global_cfg_path{ m_module_dir + L"global_cfg.ini" };
    if (!CCommon::FileExist(global_cfg_path.c_str()))       //如果global_cfg.ini不存在，则根据AppData/Roaming/TrafficMonitor目录下是否存在config.ini来判断配置文件的保存位置
    {
        portable_mode_default = !CCommon::FileExist((m_appdata_dir + L"config.ini").c_str());
    }

    CIniHelper ini{ global_cfg_path };
    if (ini.ReadFailed()) return false;
    m_general_data.portable_mode = ini.GetBool(L"config", L"portable_mode", portable_mode_default);

    // A no-op save is not a write-access test. Check the directory itself
    // without rewriting global_cfg.ini or creating an empty file at startup.
    const HANDLE directory = ::CreateFileW((m_module_dir + L".").c_str(), FILE_ADD_FILE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    m_module_dir_writable = directory != INVALID_HANDLE_VALUE;
    if (m_module_dir_writable) ::CloseHandle(directory);

    if (m_module_dir.find(CCommon::GetTemplateDir()) != wstring::npos)      //如果当前路径是在Temp目录下，则强制将数据保存到Appdata
    {
        m_module_dir_writable = false;
    }

    if (!m_module_dir_writable)              //如果当前目录没有写入权限，则设置配置保存到AppData目录
    {
        m_general_data.portable_mode = false;
    }
    return true;
}

void CTrafficMonitorApp::SaveGlobalConfig()
{
    CIniHelper ini{ m_module_dir + L"global_cfg.ini" };
    ini.WriteBool(L"config", L"portable_mode", m_general_data.portable_mode);

    //检查是否保存成功
    if (!ini.Save())
    {
        //if (m_cannot_save_global_config_warning)
        //{
        //    CString info;
        //    info.LoadString(IDS_CONNOT_SAVE_CONFIG_WARNING);
        //    info.Replace(_T("<%file_path%>"), m_module_dir.c_str());
        //    AfxMessageBox(info, MB_ICONWARNING);
        //}
        //m_cannot_save_global_config_warning = false;
        //return;
    }
}

int CTrafficMonitorApp::DPI(int pixel)
{
    return m_dpi * pixel / 96;
}

void CTrafficMonitorApp::DPI(CRect& rect)
{
    rect.left = DPI(rect.left);
    rect.right = DPI(rect.right);
    rect.top = DPI(rect.top);
    rect.bottom = DPI(rect.bottom);
}

void CTrafficMonitorApp::DPIFromWindow(CWnd* pWnd)
{
    CWindowDC dc(pWnd);
    HDC hDC = dc.GetSafeHdc();
    m_dpi = GetDeviceCaps(hDC, LOGPIXELSY);
}

void CTrafficMonitorApp::CheckUpdate(bool message)
{
    // TaskBarPlusPlus: inherited auto-update is disabled (old fork releases must never be offered/installed).
    if (message)
        AfxMessageBox(L"此构建（TaskBarPlusPlus）不包含自动更新，也不会下载或安装其它项目的版本。", MB_OK | MB_ICONINFORMATION);
    return;
    if (m_checking_update)      //如果还在检查更新，则直接返回
        return;
    CFlagLocker update_locker(m_checking_update);
    CWaitCursor wait_cursor;

    wstring version;        //程序版本
    wstring link;           //下载链接
    wstring contents_zh_cn; //更新内容（简体中文）
    wstring contents_en;    //更新内容（English）
    wstring contents_zh_tw; //更新内容（繁体中文）
    CUpdateHelper update_helper;
    update_helper.SetUpdateSource(static_cast<CUpdateHelper::UpdateSource>(m_general_data.update_source));
    if (!update_helper.CheckForUpdate())
    {
        if (message)
            AfxMessageBox(CCommon::LoadText(IDS_CHECK_UPDATE_FAILD), MB_OK | MB_ICONWARNING);
        return;
    }
    version = update_helper.GetVersion();
#ifdef _M_X64
    link = update_helper.GetLink64();
#elif defined _M_ARM64EC
    link = update_helper.GetLinkArm64ec();
#else
    link = update_helper.GetLink();
#endif
    contents_zh_cn = update_helper.GetContentsZhCn();
    contents_en = update_helper.GetContentsEn();
    contents_zh_tw = update_helper.GetContentsZhTw();
    if (version.empty() || link.empty())
    {
        if (message)
        {
            CString info = CCommon::LoadText(IDS_CHECK_UPDATE_ERROR);
            info += _T("\r\nrow_data=");
            info += std::to_wstring(update_helper.IsRowData()).c_str();

            AfxMessageBox(info, MB_OK | MB_ICONWARNING);
        }
        return;
    }
    if (PluginVersion(std::wstring(VERSION)) < PluginVersion(version))      //numeric compare: 1.86.10 > 1.86.9
    {
        CString info;
        //根据语言设置选择对应语言版本的更新内容
        wstring language_tag = m_str_table.GetLanguageInfo().bcp_47;
        wstring contents_lan;
        if (language_tag == L"zh-CN")
            contents_lan = contents_zh_cn;
        else if (language_tag == L"zh-TW")
            contents_lan = contents_zh_tw;
        else
            contents_lan = contents_en;
        if (contents_lan.empty())
            info.Format(CCommon::LoadText(IDS_UPDATE_AVLIABLE), version.c_str());
        else
            info.Format(CCommon::LoadText(IDS_UPDATE_AVLIABLE2), version.c_str(), contents_lan.c_str());

        if (AfxMessageBox(info, MB_YESNO | MB_ICONQUESTION) == IDYES)
        {
            ShellExecute(NULL, _T("open"), link.c_str(), NULL, NULL, SW_SHOW);      //转到下载链接
        }
    }
    else
    {
        if (message)
            AfxMessageBox(CCommon::LoadText(IDS_ALREADY_UPDATED), MB_OK | MB_ICONINFORMATION);
    }
}

void CTrafficMonitorApp::CheckUpdateInThread(bool message)
{
    // TaskBarPlusPlus: never start the inherited update thread; manual check only explains the policy.
    if (message)
        AfxMessageBox(L"此构建（TaskBarPlusPlus）不包含自动更新，也不会下载或安装其它项目的版本。请从项目仓库手动获取新版本。", MB_OK | MB_ICONINFORMATION);
}

UINT CTrafficMonitorApp::CheckUpdateThreadFunc(LPVOID lpParam)
{
    CCommon::SetThreadLanguage(theApp.m_general_data.language.language_id);     //设置线程语言
#ifndef _DEBUG      //DEBUG下不在启动时检查更新
    theApp.CheckUpdate(lpParam);        //检查更新
#endif
    //检测插件更新
    if (!theApp.m_plugins.GetPlugins().empty())
    {
        theApp.m_plugin_update.CheckForUpdate();
    }
    return 0;
}

UINT CTrafficMonitorApp::InitOpenHardwareMonitorLibThreadFunc(LPVOID lpParam)
{
#ifndef WITHOUT_TEMPERATURE
    CSingleLock sync(&theApp.m_minitor_lib_critical, TRUE);
    theApp.m_pMonitor = OpenHardwareMonitorApi::CreateInstance();
    if (theApp.m_pMonitor == nullptr)
    {
        AfxMessageBox(OpenHardwareMonitorApi::GetErrorMessage().c_str(), MB_ICONERROR | MB_OK);
    }
    //设置硬件监控的启用状态
    theApp.UpdateOpenHardwareMonitorEnableState();
#endif
    return 0;
}

bool  CTrafficMonitorApp::SetAutoRun(bool auto_run, bool task_scheduler)
{
    if (task_scheduler)
    {
        //使用任务计划的方式设置开机自启动
        return SetAutoRunByTaskScheduler(auto_run);
    }
    else
    {
        //使用添加注册表项的方式实现开机自启动
        return SetAutoRunByRegistry(auto_run);
    }
}

bool CTrafficMonitorApp::GetAutoRun(wstring* auto_run_path, bool task_scheduler)
{
    if (auto_run_path != nullptr)
        auto_run_path->clear();

    if (task_scheduler)
    {
        //使用任务计划的方式实现开机自启动
        return is_auto_start_task_active_for_this_user(auto_run_path);
    }
    else
    {
        //使用添加注册表项的方式实现开机自启动
        CRegKey key;
        if (key.Open(HKEY_CURRENT_USER, _T("Software\\Microsoft\\Windows\\CurrentVersion\\Run")) != ERROR_SUCCESS)
        {
            //打开注册表“Software\\Microsoft\\Windows\\CurrentVersion\\Run”失败，则返回false
            return false;
        }
        wchar_t buff[256];
        ULONG size{ 256 };
        if (key.QueryStringValue(APP_NAME, buff, &size) == ERROR_SUCCESS)       //如果找到了“TrafficMonitor”键
        {
            if (auto_run_path != nullptr)
            {
                //保存路径
                *auto_run_path = buff;
                //去掉前后的引号
                if (!auto_run_path->empty() && auto_run_path->front() == L'\"')
                    *auto_run_path = auto_run_path->substr(1);
                if (!auto_run_path->empty() && auto_run_path->back() == L'\"')
                    auto_run_path->pop_back();
            }
            return (m_module_path_reg == buff); //如果“TrafficMonitor”的值是当前程序的路径，就返回true，否则返回false
        }
        else
        {
            return false;       //没有找到“TrafficMonitor”键，返回false
        }
    }
}

bool CTrafficMonitorApp::SetAutoRunByRegistry(bool auto_run)
{
    CRegKey key;
    //打开注册表项
    if (key.Open(HKEY_CURRENT_USER, _T("Software\\Microsoft\\Windows\\CurrentVersion\\Run")) != ERROR_SUCCESS)
    {
        AfxMessageBox(CCommon::LoadText(IDS_AUTORUN_FAILED_NO_KEY), MB_OK | MB_ICONWARNING);
        return false;
    }
    if (auto_run)       //写入注册表项
    {
        //通过注册表设置开机自启动项时删除计划任务中的自启动项
        SetAutoRunByTaskScheduler(false);

        if (key.SetStringValue(APP_NAME, m_module_path_reg.c_str()) != ERROR_SUCCESS)
        {
            AfxMessageBox(CCommon::LoadText(IDS_AUTORUN_FAILED_NO_ACCESS), MB_OK | MB_ICONWARNING);
            return false;
        }
    }
    else        //删除注册表项
    {
        //删除前先检查注册表项是否存在，如果不存在，则直接返回
        wchar_t buff[256];
        ULONG size{ 256 };
        if (key.QueryStringValue(APP_NAME, buff, &size) != ERROR_SUCCESS)
            return false;
        if (key.DeleteValue(APP_NAME) != ERROR_SUCCESS)
        {
            AfxMessageBox(CCommon::LoadText(IDS_AUTORUN_DELETE_FAILED), MB_OK | MB_ICONWARNING);
            return false;
        }
    }
    return true;
}

bool CTrafficMonitorApp::SetAutoRunByTaskScheduler(bool auto_run)
{
    bool succeed = delete_auto_start_task_for_this_user();     //先删除开机自启动
    if (auto_run)
    {
        //通过计划任务设置开机自启动项时删除注册表中的自启动项
        SetAutoRunByRegistry(false);

        succeed = create_auto_start_task_for_this_user(true);
    }
    return succeed;
}

CString CTrafficMonitorApp::GetSystemInfoString()
{
    CString info;
    info += _T("System Info:\r\n");

    CString strTmp;
    strTmp.Format(_T("Windows Version: %d.%d build %d"), m_win_version.GetMajorVersion(),
        m_win_version.GetMinorVersion(), m_win_version.GetBuildNumber());
    info += strTmp;

    if (m_win_version.IsWine())
        info += _T(" (Wine)");

    info += _T("\r\n");

    strTmp.Format(_T("DPI: %d"), m_dpi);
    info += strTmp;
    info += _T("\r\n");

    info += _T("Version: ");
    info += VERSION;
    info += _T(" ");
#ifdef _M_X64
    info += _T("x64");
#elif defined _M_ARM64EC
    info += _T("Arm64EC");
#else
    info += _T("x86");
#endif

#ifdef WITHOUT_TEMPERATURE
    info += _T(" (Lite)");
#endif

    info += _T("\r\nLast compiled date: ");
    info += CCommon::GetLastCompileTime();

    return info;
}


void CTrafficMonitorApp::InitMenuResourse()
{
    //载入菜单
    CCommon::LoadMenuResource(m_main_menu, IDR_MENU1);
    CCommon::LoadMenuResource(m_main_menu_plugin, IDR_MENU1);
    CCommon::LoadMenuResource(m_taskbar_menu, IDR_TASK_BAR_MENU);
    CCommon::LoadMenuResource(m_taskbar_menu_plugin, IDR_TASK_BAR_MENU);

    //为插件菜单添加额外项目
    m_main_menu_plugin_sub_menu.CreatePopupMenu();
    m_main_menu_plugin_sub_menu.AppendMenu(MF_STRING | MF_ENABLED, ID_PLUGIN_OPTIONS, CCommon::LoadText(IDS_PLUGIN_OPTIONS, _T("...")));
    m_main_menu_plugin_sub_menu.AppendMenu(MF_STRING | MF_ENABLED, ID_PLUGIN_DETAIL, CCommon::LoadText(IDS_PLUGIN_INFO, _T("...")));
    CMenuIcon::AddIconToMenuItem(m_main_menu_plugin_sub_menu.GetSafeHmenu(), ID_PLUGIN_OPTIONS, FALSE, GetMenuIcon(IDI_SETTINGS));
    CMenuIcon::AddIconToMenuItem(m_main_menu_plugin_sub_menu.GetSafeHmenu(), ID_PLUGIN_DETAIL, FALSE, GetMenuIcon(IDI_INFO));
    CMenu* main_menu_plugin = m_main_menu_plugin.GetSubMenu(0);
    main_menu_plugin->AppendMenu(MF_SEPARATOR);
    main_menu_plugin->AppendMenu(MF_POPUP | MF_STRING, (UINT)m_main_menu_plugin_sub_menu.m_hMenu, _T("<plugin name>"));

    m_taskbar_menu_plugin_sub_menu.CreatePopupMenu();
    m_taskbar_menu_plugin_sub_menu.AppendMenu(MF_STRING | MF_ENABLED, ID_PLUGIN_OPTIONS_TASKBAR, CCommon::LoadText(IDS_PLUGIN_OPTIONS, _T("...")));
    m_taskbar_menu_plugin_sub_menu.AppendMenu(MF_STRING | MF_ENABLED, ID_PLUGIN_DETAIL_TASKBAR, CCommon::LoadText(IDS_PLUGIN_INFO, _T("...")));
    CMenuIcon::AddIconToMenuItem(m_taskbar_menu_plugin_sub_menu.GetSafeHmenu(), ID_PLUGIN_OPTIONS_TASKBAR, FALSE, GetMenuIcon(IDI_SETTINGS));
    CMenuIcon::AddIconToMenuItem(m_taskbar_menu_plugin_sub_menu.GetSafeHmenu(), ID_PLUGIN_DETAIL_TASKBAR, FALSE, GetMenuIcon(IDI_INFO));
    CMenu* taskbar_menu_plugin = m_taskbar_menu_plugin.GetSubMenu(0);
    taskbar_menu_plugin->AppendMenu(MF_SEPARATOR);
    taskbar_menu_plugin->AppendMenu(MF_POPUP | MF_STRING, (UINT)m_taskbar_menu_plugin_sub_menu.m_hMenu, _T("<plugin name>"));

    //为菜单项添加图标
    auto addIconsForMainWindowMenu = [&](const CMenu& menu)
    {
        CMenuIcon::AddIconToMenuItem(menu.GetSubMenu(0)->GetSafeHmenu(), 0, TRUE, GetMenuIcon(IDI_CONNECTION));
        CMenuIcon::AddIconToMenuItem(menu.GetSubMenu(0)->GetSafeHmenu(), 11, TRUE, GetMenuIcon(IDI_FUNCTION));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_NETWORK_INFO, FALSE, GetMenuIcon(IDI_INFO));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_ALWAYS_ON_TOP, FALSE, GetMenuIcon(IDI_PIN));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_MOUSE_PENETRATE, FALSE, GetMenuIcon(IDI_MOUSE));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_LOCK_WINDOW_POS, FALSE, GetMenuIcon(IDI_LOCK));
        //if (!m_win_version.IsWindows11OrLater())
        //    CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_NOTIFY_ICON, FALSE, GetMenuIcon(IDI_NOTIFY));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_CPU_MEMORY, FALSE, GetMenuIcon(IDI_MORE));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_TASK_BAR_WND, FALSE, GetMenuIcon(IDI_TASKBAR_WINDOW));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_MAIN_WND, FALSE, GetMenuIcon(IDI_MAIN_WINDOW));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_CHANGE_SKIN, FALSE, GetMenuIcon(IDI_SKIN));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_CHANGE_NOTIFY_ICON, FALSE, GetMenuIcon(IDI_NOTIFY));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_TRAFFIC_HISTORY, FALSE, GetMenuIcon(IDI_STATISTICS));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_PLUGIN_MANAGE, FALSE, GetMenuIcon(IDI_PLUGINS));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_OPTIONS, FALSE, GetMenuIcon(IDI_SETTINGS));
        CMenuIcon::AddIconToMenuItem(menu.GetSubMenu(0)->GetSafeHmenu(), 14, TRUE, GetMenuIcon(IDI_HELP));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_HELP, FALSE, GetMenuIcon(IDI_HELP));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_APP_ABOUT, FALSE, GetMenuIcon(IDR_MAINFRAME));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_APP_EXIT, FALSE, GetMenuIcon(IDI_EXIT));
    };
    //主窗口右键菜单
    addIconsForMainWindowMenu(m_main_menu);
    addIconsForMainWindowMenu(m_main_menu_plugin);

    //任务栏窗口右键菜单
    auto addIconsForTaksbarWindowMenu = [&](const CMenu& menu)
    {
        CMenuIcon::AddIconToMenuItem(menu.GetSubMenu(0)->GetSafeHmenu(), 0, TRUE, GetMenuIcon(IDI_CONNECTION));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_NETWORK_INFO, FALSE, GetMenuIcon(IDI_INFO));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_TRAFFIC_HISTORY, FALSE, GetMenuIcon(IDI_STATISTICS));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_DISPLAY_SETTINGS, FALSE, GetMenuIcon(IDI_ITEM));
        //if (!m_win_version.IsWindows11OrLater())
        //    CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_NOTIFY_ICON, FALSE, GetMenuIcon(IDI_NOTIFY));
        if (!m_win_version.IsWindows11OrLater())
            CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_MAIN_WND, FALSE, GetMenuIcon(IDI_MAIN_WINDOW));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_SHOW_TASK_BAR_WND, FALSE, GetMenuIcon(IDI_CLOSE));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_OPEN_TASK_MANAGER, FALSE, GetMenuIcon(IDI_TASK_MANAGER));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_OPTIONS2, FALSE, GetMenuIcon(IDI_SETTINGS));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_PLUGIN_MANAGE, FALSE, GetMenuIcon(IDI_PLUGINS));
        CMenuIcon::AddIconToMenuItem(menu.GetSubMenu(0)->GetSafeHmenu(), 13, TRUE, GetMenuIcon(IDI_HELP));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_HELP, FALSE, GetMenuIcon(IDI_HELP));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_APP_ABOUT, FALSE, GetMenuIcon(IDR_MAINFRAME));
        CMenuIcon::AddIconToMenuItem(menu.GetSafeHmenu(), ID_APP_EXIT, FALSE, GetMenuIcon(IDI_EXIT));
    };
    addIconsForTaksbarWindowMenu(m_taskbar_menu);
    addIconsForTaksbarWindowMenu(m_taskbar_menu_plugin);

    // Keep the connection submenu at index zero and the plugin menu last.
    auto addCommands = [](CMenu& menu)
    {
        CMenu* root = menu.GetSubMenu(0);
        if (!root) return;
        root->InsertMenu(1, MF_BYPOSITION | MF_SEPARATOR);
        root->InsertMenu(2, MF_BYPOSITION | MF_STRING, ID_PROMPT_LIBRARY_OPEN, L"提示词库");
        root->InsertMenu(3, MF_BYPOSITION | MF_STRING, ID_PROMPT_NEW, L"新建提示词");
        root->InsertMenu(4, MF_BYPOSITION | MF_STRING, ID_PROMPT_LIBRARY_QUICK_SAVE, L"保存选中文本");
        root->InsertMenu(5, MF_BYPOSITION | MF_SEPARATOR);
        CMenu modules;
        modules.CreatePopupMenu();
        modules.AppendMenu(MF_STRING, ID_MONITOR_ENABLE, L"监控");
        modules.AppendMenu(MF_STRING, ID_ADVANCED_SENSORS_ENABLE, L"高级传感器");
        modules.AppendMenu(MF_STRING, ID_ADVANCED_SENSORS_STATUS, L"查看传感器…");
        modules.AppendMenu(MF_SEPARATOR);
        modules.AppendMenu(MF_STRING, ID_PROMPT_LIBRARY_ENABLE, L"提示词全局快捷键");
        CMenu keys;
        keys.CreatePopupMenu();
        keys.AppendMenu(MF_STRING, ID_PROMPT_HOTKEY_CTRL_ALT_P, L"Ctrl+Alt+P");
        keys.AppendMenu(MF_STRING, ID_PROMPT_HOTKEY_CTRL_SHIFT_P, L"Ctrl+Shift+P");
        keys.AppendMenu(MF_STRING, ID_PROMPT_HOTKEY_CTRL_ALT_SPACE, L"Ctrl+Alt+空格");
        modules.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(keys.Detach()), L"呼出快捷键");
        modules.AppendMenu(MF_SEPARATOR);
        modules.AppendMenu(MF_STRING, ID_CLASSIC_OPTIONS, L"高级选项…");
        root->InsertMenu(ID_APP_EXIT, MF_BYCOMMAND | MF_POPUP,
                         reinterpret_cast<UINT_PTR>(modules.Detach()), L"模块与快捷键");
        root->InsertMenu(ID_APP_EXIT, MF_BYCOMMAND | MF_SEPARATOR);
    };
    addCommands(m_main_menu);
    addCommands(m_main_menu_plugin);
    addCommands(m_taskbar_menu);
    addCommands(m_taskbar_menu_plugin);
    SyncModuleMenuChecks();
}

void CTrafficMonitorApp::SyncModuleMenuChecks()
{
    auto update = [this](CMenu& menu) {
        CMenu* top = menu.GetSubMenu(0);
        if (!top) return;
        CString open = L"提示词库";
        if (m_prompt_hotkey_registered) open += L"\t" + CString(m_module_data.prompt_library_hotkey.c_str());
        top->ModifyMenu(ID_PROMPT_LIBRARY_OPEN, MF_BYCOMMAND | MF_STRING, ID_PROMPT_LIBRARY_OPEN, open);
        top->ModifyMenu(ID_PROMPT_LIBRARY_QUICK_SAVE, MF_BYCOMMAND | MF_STRING, ID_PROMPT_LIBRARY_QUICK_SAVE,
                        m_capture_hotkey_registered ? L"保存选中文本\tCtrl+Alt+Shift+P" : L"保存选中文本");
        auto check = [top](UINT id, bool checked) {
            top->CheckMenuItem(id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
        };
        check(ID_PROMPT_LIBRARY_ENABLE, m_module_data.prompt_library_enabled);
        check(ID_MONITOR_ENABLE, m_module_data.monitor_enabled);
        check(ID_ADVANCED_SENSORS_ENABLE, m_module_data.advanced_sensors_enabled);
        check(ID_PROMPT_HOTKEY_CTRL_ALT_P, !_wcsicmp(m_module_data.prompt_library_hotkey.c_str(), L"Ctrl+Alt+P"));
        check(ID_PROMPT_HOTKEY_CTRL_SHIFT_P, !_wcsicmp(m_module_data.prompt_library_hotkey.c_str(), L"Ctrl+Shift+P"));
        check(ID_PROMPT_HOTKEY_CTRL_ALT_SPACE, !_wcsicmp(m_module_data.prompt_library_hotkey.c_str(), L"Ctrl+Alt+Space"));
    };
    update(m_main_menu);
    update(m_taskbar_menu);
    update(m_main_menu_plugin);
    update(m_taskbar_menu_plugin);
}

HICON CTrafficMonitorApp::GetMenuIcon(UINT id)
{
    auto iter = m_menu_icons.find(id);
    if (iter != m_menu_icons.end())
    {
        return iter->second;
    }
    else
    {
        HICON hIcon = CCommon::LoadIconResource(id, DPI(16));
        m_menu_icons[id] = hIcon;
        return hIcon;
    }
}

void CTrafficMonitorApp::AutoSelectNotifyIcon()
{
    if (m_win_version.GetMajorVersion() >= 10)
    {
        bool light_mode = CWindowsSettingHelper::IsWindows10LightTheme();
        if (light_mode)     //浅色模式下，如果图标是白色，则改成黑色
        {
            if (m_cfg_data.m_notify_icon_selected == 0)
                m_cfg_data.m_notify_icon_selected = 4;
            if (m_cfg_data.m_notify_icon_selected == 1)
                m_cfg_data.m_notify_icon_selected = 5;
        }
        else     //深色模式下，如果图标是黑色，则改成白色
        {
            if (m_cfg_data.m_notify_icon_selected == 4)
                m_cfg_data.m_notify_icon_selected = 0;
            if (m_cfg_data.m_notify_icon_selected == 5)
                m_cfg_data.m_notify_icon_selected = 1;
        }
    }
}

// 唯一的一个 CTrafficMonitorApp 对象

CTrafficMonitorApp theApp;


// CTrafficMonitorApp 初始化

BOOL CTrafficMonitorApp::InitInstance()
{
    int code = 0;
    if (tbpp_plugins::TryRunWorker(GetCommandLineW(), code))
    {
        m_plugin_worker_exit_code = code;
        return FALSE;
    }
    //替换掉对话框程序的默认类名
    WNDCLASS wc;
    ::GetClassInfo(AfxGetInstanceHandle(), _T("#32770"), &wc);       //MFC默认的所有对话框的类名为#32770
    wc.lpszClassName = APP_CLASS_NAME;      //将对话框的类名修改为新类名
    AfxRegisterClass(&wc);

    //设置配置文件的路径
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    m_module_path = path;
    if (m_module_path.find(L' ') != wstring::npos)
    {
        //如果路径中有空格，则在程序路径前后添加双引号
        m_module_path_reg = L'\"';
        m_module_path_reg += m_module_path;
        m_module_path_reg += L'\"';
    }
    else
    {
        m_module_path_reg = m_module_path;
    }
    m_module_dir = CCommon::GetModuleDir();
    m_system_dir = CCommon::GetSystemDir();
    m_appdata_dir = CCommon::GetAppDataConfigDir();

    if (!LoadGlobalConfig())
    {
        ::MessageBoxW(nullptr, L"无法读取 global_cfg.ini。请检查文件是否被占用，确认编码正确后再打开。原文件已保留。",
                      L"TaskBarPlusPlus", MB_OK | MB_ICONWARNING);
        return FALSE;
    }

#ifdef _DEBUG
    m_config_dir = L".\\";
    m_skin_path = L".\\skins\\";
#else
    if (m_general_data.portable_mode)
        m_config_dir = m_module_dir;
    else
    {
        m_config_dir = m_appdata_dir;
        CreateDirectoryW(m_config_dir.c_str(), nullptr);
    }
    m_skin_path = m_module_dir + L"skins\\";
#endif
    //AppData里面的程序配置文件路径
    m_config_path = m_config_dir + L"config.ini";
    //First start: begin from the shipped defaults. Fails harmlessly when config.ini exists or no template is shipped.
    CopyFile((m_module_dir + ForkConfig::DEFAULT_CONFIG_FILE_NAME).c_str(), m_config_path.c_str(), TRUE);
    m_history_traffic_path = m_config_dir + L"history_traffic.dat";
    m_log_path = m_config_dir + L"error.log";

    //#ifndef _DEBUG
    //  //原来的、程序所在目录下的配置文件的路径
    //  wstring config_path_old = m_module_dir + L"config.ini";
    //  wstring history_traffic_path_old = m_module_dir + L"history_traffic.dat";
    //  wstring log_path_old = m_module_dir + L"error.log";
    //  //如果程序所在目录下含有配置文件，则将其移动到AppData对应的目录下面
    //  CCommon::MoveAFile(config_path_old.c_str(), m_config_path.c_str());
    //  CCommon::MoveAFile(history_traffic_path_old.c_str(), m_history_traffic_path.c_str());
    //  CCommon::MoveAFile(log_path_old.c_str(), m_log_path.c_str());
    //#endif // !_DEBUG

    // A single immutable input snapshot covers language, disabled/trusted DLLs
    // and the rest of the controller. Never launch with defaults after a failed
    // read: a later SaveConfig could otherwise overwrite the unlocked profile.
    auto profile = std::make_unique<CSettingsHelper>();
    if (profile->ReadFailed())
    {
        ::MessageBoxW(nullptr, L"无法读取 config.ini。请检查文件是否被占用，确认编码正确后再打开。原文件已保留。",
                      L"TaskBarPlusPlus", MB_OK | MB_ICONWARNING);
        return FALSE;
    }
    LoadLanguageConfig(*profile);

    //初始化界面语言
    CCommon::SetThreadLanguage(m_general_data.language.language_id);

    //初始化字符串资源
    m_str_table.Init();

    //检查是否已有实例正在运行
    m_no_multistart_warning = profile->GetBool(_T("other"), _T("no_multistart_warning"), false);
    std::wstring mutex_name;
    bool profile_busy = false;
#ifdef _DEBUG
    mutex_name = _T("TrafficMonitor-e8Ahk24HP6JC8hDy");
#else
    mutex_name = _T("Local\\TaskBarPlusPlus.Monitor");
    // A private Win32 desktop cannot see or activate the controller on
    // Default. Permit its own portable controller only if it has a distinct
    // configuration directory. Aliases of one directory share the same lock.
    if (m_general_data.portable_mode)
    {
        HANDLE dir = ::CreateFileW((m_config_dir + L".").c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        BY_HANDLE_FILE_INFORMATION id{};
        const bool known = dir != INVALID_HANDLE_VALUE && ::GetFileInformationByHandle(dir, &id) &&
            (id.nFileIndexHigh || id.nFileIndexLow);
        if (dir != INVALID_HANDLE_VALUE) ::CloseHandle(dir);
        if (known)
        {
            const auto profile_name = mutex_name + L".Directory." + std::to_wstring(id.dwVolumeSerialNumber) +
                L"." + std::to_wstring(id.nFileIndexHigh) + L"." + std::to_wstring(id.nFileIndexLow);
            m_profile_lock = ::CreateMutexW(nullptr, FALSE, profile_name.c_str());
            profile_busy = !m_profile_lock || ::GetLastError() == ERROR_ALREADY_EXISTS;
            wchar_t desktop[256]{};
            DWORD size{};
            if (::GetUserObjectInformationW(::GetThreadDesktop(::GetCurrentThreadId()), UOI_NAME,
                    desktop, sizeof(desktop), &size) && desktop[0] && _wcsicmp(desktop, L"Default"))
            {
                mutex_name += L".Desktop.";
                mutex_name += desktop;
            }
        }
    }
#endif
    m_controller_lock = ::CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    if (m_controller_lock == nullptr) return FALSE;
    if (profile_busy || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (!m_no_multistart_warning)
        {
            if (HWND existing = ::FindWindow(APP_CLASS_NAME, nullptr))
            {
                CAppAlreadyRuningDlg dlg(existing);
                dlg.DoModal();
            }
            else
                AfxMessageBox(CCommon::LoadText(IDS_AN_INSTANCE_RUNNING));
        }
        return FALSE;
    }

    //初始化GDI+
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    GdiplusStartup(&m_gdiplusToken, &gdiplusStartupInput, NULL);

    //初始时使用屏幕DPI
    DPIFromWindow(nullptr);

    //载入插件
    LoadPluginDisabledSettings(*profile);
    m_plugins.LoadPlugins();

    //从ini文件载入设置
    LoadConfig(*profile);
    profile.reset();

    m_taskbar_default_style.LoadConfig();

    //SaveConfig();

    // 如果一个运行在 Windows XP 上的应用程序清单指定要
    // 使用 ComCtl32.dll 版本 6 或更高版本来启用可视化方式，
    //则需要 InitCommonControlsEx()。  否则，将无法创建窗口。
    INITCOMMONCONTROLSEX InitCtrls;
    InitCtrls.dwSize = sizeof(InitCtrls);
    // 将它设置为包括所有要在应用程序中使用的
    // 公共控件类。
    InitCtrls.dwICC = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&InitCtrls);

    CWinApp::InitInstance();


    AfxEnableControlContainer();

    // 创建 shell 管理器，以防对话框包含
    // 任何 shell 树视图控件或 shell 列表视图控件。
    CShellManager* pShellManager = new CShellManager;

    // 激活“Windows Native”视觉管理器，以便在 MFC 控件中启用主题
    CMFCVisualManager::SetDefaultManager(RUNTIME_CLASS(CMFCVisualManagerWindows));

    // 标准初始化
    // 如果未使用这些功能并希望减小
    // 最终可执行文件的大小，则应移除下列
    // 不需要的特定初始化例程
    // 更改用于存储设置的注册表项
    // TODO: 应适当修改该字符串，
    // 例如修改为公司或组织名
    //SetRegistryKey(_T("应用程序向导生成的本地应用程序"));        //暂不使用注册表保存数据

    //启动时检查更新
    if (m_general_data.check_update_when_start)
    {
        CheckUpdateInThread(false);
    }

#ifndef WITHOUT_TEMPERATURE
    //检测是否安装.net framework 4.5
    if (!CWindowsSettingHelper::IsDotNetFramework4Point5Installed())
    {
        if (theApp.m_show_dot_net_notinstalled_tip)
        {
            if (AfxMessageBox(CCommon::LoadText(IDS_DOTNET_NOT_INSTALLED_TIP), MB_OKCANCEL | MB_ICONWARNING) == IDCANCEL)       //点击“取消”不再提示
            {
                theApp.m_show_dot_net_notinstalled_tip = false;
                SaveConfig();
            }
        }
    }
    else
    {
        //如果没有开启任何一项的硬件监控，则不初始化OpenHardwareMonitor
        if (theApp.m_general_data.IsHardwareEnable(HI_CPU) || theApp.m_general_data.IsHardwareEnable(HI_GPU)
            || theApp.m_general_data.IsHardwareEnable(HI_HDD) || theApp.m_general_data.IsHardwareEnable(HI_MBD))
        {
            //启动初始化OpenHardwareMonitor的线程。由于OpenHardwareMonitor初始化需要一定的时间，为了防止启动时程序卡顿，将其放到后台线程中处理
            InitOpenHardwareLibInThread();
        }
    }
#endif

    //执行测试代码
#ifdef _DEBUG
    CTest::Test();
#endif

    SendSettingsToPlugin();
    if (!m_module_data.monitor_enabled)
        m_plugins.StopIsolatedPlugins();

    CTrafficMonitorDlg dlg;
    m_pMainWnd = &dlg;
    INT_PTR nResponse = dlg.DoModal();
    if (nResponse == IDOK)
    {
        // TODO: 在此放置处理何时用
        //  “确定”来关闭对话框的代码
    }
    else if (nResponse == IDCANCEL)
    {
        // TODO: 在此放置处理何时用
        //  “取消”来关闭对话框的代码
    }
    else if (nResponse == -1)
    {
        TRACE(traceAppMsg, 0, "警告: 对话框创建失败，应用程序将意外终止。\n");
        TRACE(traceAppMsg, 0, "警告: 如果您在对话框上使用 MFC 控件，则无法 #define _AFX_NO_MFC_CONTROLS_IN_DIALOGS。\n");
    }

    // 删除上面创建的 shell 管理器。
    if (pShellManager != NULL)
    {
        delete pShellManager;
    }

#ifndef _AFXDLL
    ControlBarCleanUp();
#endif

    // 由于对话框已关闭，所以将返回 FALSE 以便退出应用程序，
    //  而不是启动应用程序的消息泵。
    return FALSE;
}

void CTrafficMonitorApp::InitOpenHardwareLibInThread()
{
#ifndef WITHOUT_TEMPERATURE
    AfxBeginThread(InitOpenHardwareMonitorLibThreadFunc, NULL);
#endif
}


void CTrafficMonitorApp::UpdateOpenHardwareMonitorEnableState()
{
#ifndef WITHOUT_TEMPERATURE
    m_is_on_battery_power = CCommon::IsSystemOnBatteryPower();
    if (m_pMonitor != nullptr)
    {
        CSingleLock sync(&theApp.m_minitor_lib_critical, TRUE);
        m_pMonitor->SetCpuEnable(m_general_data.IsHardwareEnable(HI_CPU));
        //电池供电时暂停独显监控（释放NVML/ADL句柄并停止NVAPI轮询），让独立显卡能够正常休眠/下线
        m_pMonitor->SetGpuEnable(m_module_data.gpu_counters_enabled &&
                                 m_general_data.IsHardwareEnable(HI_GPU) && !m_is_on_battery_power);
        m_pMonitor->SetHddEnable(m_general_data.IsHardwareEnable(HI_HDD));
        m_pMonitor->SetMainboardEnable(m_general_data.IsHardwareEnable(HI_MBD));
    }
#endif
}

//void CTrafficMonitorApp::UpdateTaskbarWndMenu()
//{
//    //获取“显示设置”子菜单
//    CMenu* pMenu = m_taskbar_menu.GetSubMenu(0)->GetSubMenu(5);
//    ASSERT(pMenu != nullptr);
//    if (pMenu != nullptr)
//    {
//        //将ID_SHOW_MEMORY_USAGE后面的所有菜单项删除
//        if (pMenu->GetMenuItemCount() > 4)
//        {
//            int start_pos = CCommon::GetMenuItemPosition(pMenu, ID_SHOW_MEMORY_USAGE) + 1;
//            while (pMenu->GetMenuItemCount() > start_pos)
//            {
//                pMenu->DeleteMenu(start_pos, MF_BYPOSITION);
//            }
//        }
//
//        //添加温度相关菜单项
//#ifndef WITHOUT_TEMPERATURE
//        if (m_general_data.IsHardwareEnable(HI_GPU))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_GPU, CCommon::LoadText(IDS_GPU_USAGE));
//        if (m_general_data.IsHardwareEnable(HI_CPU))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_CPU_TEMPERATURE, CCommon::LoadText(IDS_CPU_TEMPERATURE));
//        if (m_general_data.IsHardwareEnable(HI_GPU))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_GPU_TEMPERATURE, CCommon::LoadText(IDS_GPU_TEMPERATURE));
//        if (m_general_data.IsHardwareEnable(HI_HDD))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_HDD_TEMPERATURE, CCommon::LoadText(IDS_HDD_TEMPERATURE));
//        if (m_general_data.IsHardwareEnable(HI_MBD))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_MAIN_BOARD_TEMPERATURE, CCommon::LoadText(IDS_MAINBOARD_TEMPERATURE));
//        if (m_general_data.IsHardwareEnable(HI_HDD))
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_HDD, CCommon::LoadText(IDS_HDD_USAGE));
//#endif
//
//        pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_TOTAL_SPEED, CCommon::LoadText(IDS_TOTAL_NET_SPEED));
//
//        //添加插件菜单项
//        if (!m_plugins.GetPluginItems().empty())
//            pMenu->AppendMenu(MF_SEPARATOR);
//        int plugin_index = 0;
//        for (const auto& plugin_item : m_plugins.GetPluginItems())
//        {
//            pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_SHOW_PLUGIN_ITEM_START + plugin_index, plugin_item->GetItemName());
//            plugin_index++;
//        }
//    }
//}

bool CTrafficMonitorApp::IsForceShowNotifyIcon()
{
    return !m_module_data.monitor_enabled || ((!m_cfg_data.m_show_task_bar_wnd)
        && (m_cfg_data.m_hide_main_window || m_main_wnd_data.m_mouse_penetrate));    //如果没有显示任务栏窗口，且隐藏了主窗口或设置了鼠标穿透，则禁用“显示通知区图标”菜单项
}

std::wstring CTrafficMonitorApp::GetPlauginTooltipInfo() const
{
    std::wstring tip_info;
    for (const auto& item : m_plugins.GetPlugins())
    {
        if (item.plugin != nullptr && item.plugin->GetAPIVersion() >= 2)
        {
            std::wstring plugin_tooltip = item.plugin->GetTooltipInfo();
            CCommon::StringNormalize(plugin_tooltip);
            if (!plugin_tooltip.empty())
            {
                tip_info += L"\r\n";
                tip_info += plugin_tooltip.c_str();
            }
        }
    }
    return tip_info;
}

bool CTrafficMonitorApp::IsTaksbarItemDisplayed(CommonDisplayItem item) const
{
    if (item.IsPlugin())
    {
        if (item.PluginItem() != nullptr)
            return m_taskbar_data.plugin_display_item.Contains(item.PluginItem()->GetItemId());
    }
    else
    {
        return m_taskbar_data.display_item.Contains(item.ItemType());
    }
    return false;
}

void CTrafficMonitorApp::SendSettingsToPlugin()
{
    for (const auto& plugin_info : m_plugins.GetPlugins())
    {
        if (plugin_info.plugin != nullptr && plugin_info.plugin->GetAPIVersion() >= 2)
        {
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_NAIN_WND_NET_SPEED_SHORT_MODE, std::to_wstring(m_main_wnd_data.speed_short_mode).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_MAIN_WND_SPERATE_WITH_SPACE, std::to_wstring(m_main_wnd_data.separate_value_unit_with_space).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_MAIN_WND_UNIT_BYTE, std::to_wstring(m_main_wnd_data.unit_byte).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_MAIN_WND_UNIT_SELECT, std::to_wstring(static_cast<int>(m_main_wnd_data.speed_unit)).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_MAIN_WND_NOT_SHOW_UNIT, std::to_wstring(m_main_wnd_data.hide_unit).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_MAIN_WND_NOT_SHOW_PERCENT, std::to_wstring(m_main_wnd_data.hide_percent).c_str());

            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_NET_SPEED_SHORT_MODE, std::to_wstring(m_taskbar_data.speed_short_mode).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_SPERATE_WITH_SPACE, std::to_wstring(m_taskbar_data.separate_value_unit_with_space).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_VALUE_RIGHT_ALIGN, std::to_wstring(m_taskbar_data.value_right_align).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_NET_SPEED_WIDTH, std::to_wstring(m_taskbar_data.digits_number).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_UNIT_BYTE, std::to_wstring(m_taskbar_data.unit_byte).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_UNIT_SELECT, std::to_wstring(static_cast<int>(m_taskbar_data.speed_unit)).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_NOT_SHOW_UNIT, std::to_wstring(m_taskbar_data.hide_unit).c_str());
            plugin_info.plugin->OnExtenedInfo(ITMPlugin::EI_TASKBAR_WND_NOT_SHOW_PERCENT, std::to_wstring(m_taskbar_data.hide_percent).c_str());
        }
    }
}

void CTrafficMonitorApp::UpdatePluginMenu(CMenu* pMenu, ITMPlugin* plugin, int plugin_cmd_start_index)
{
    if (pMenu != nullptr)
    {
        //删除菜单已经存在的插件命令
        while (pMenu->GetMenuItemCount() > plugin_cmd_start_index)
        {
            if (!pMenu->DeleteMenu(pMenu->GetMenuItemCount() - 1, MF_BYPOSITION))
                break;
        }
        //添加插件命令
        if (plugin != nullptr && plugin->GetAPIVersion() >= 5)
        {
            int plugin_cmd_count = plugin->GetCommandCount();
            //添加分隔符
            if (plugin_cmd_count > 0)
                pMenu->AppendMenu(MF_SEPARATOR);
            for (int i = 0; i < plugin_cmd_count; i++)
            {
                const wchar_t* cmd_name = plugin->GetCommandName(i);
                if (cmd_name != nullptr)
                {
                    pMenu->AppendMenu(MF_STRING | MF_ENABLED, ID_PLUGIN_COMMAND_START + i, cmd_name);
                    //添加命令图标
                    HICON cmd_icon = (HICON)plugin->GetCommandIcon(i);
                    CMenuIcon::AddIconToMenuItem(pMenu->GetSafeHmenu(), ID_PLUGIN_COMMAND_START + i, FALSE, cmd_icon);
                }
            }
        }
    }
}

void CTrafficMonitorApp::CheckWindows11Taskbar()
{
    // Windows 11 creates the XAML bridge after its top-level taskbar. A
    // transiently missing bridge must not switch to classic rebar resizing.
    m_is_windows11_taskbar = m_win_version.IsWindows11OrLater() && !m_win_version.IsWine();
}

bool CTrafficMonitorApp::DPIFromRect(const RECT& rect, UINT* out_dpi_x, UINT* out_dpi_y)
{
    HMONITOR h_current_monitor = ::MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    HRESULT hr = m_dll_functions.GetDpiForMonitor(h_current_monitor, MDT_EFFECTIVE_DPI, out_dpi_x, out_dpi_y);
    return hr == S_OK;
}

unsigned int CTrafficMonitorApp::GetThemeColor() const
{
    return m_theme_color;
}

void CTrafficMonitorApp::SetThemeColor(COLORREF color)
{
    m_theme_color = color;
}

void CTrafficMonitorApp::OnHelp()
{
    // TODO: 在此添加命令处理程序代码
    CString help_url;
    if (m_str_table.IsSimplifiedChinese())
        help_url = _T("https://github.com/zhongyang219/TrafficMonitor/wiki");
    else
        help_url = _T("https://github.com/zhongyang219/TrafficMonitor/wiki/Home_en");
    ShellExecute(NULL, _T("open"), help_url, NULL, NULL, SW_SHOW);
}


void CTrafficMonitorApp::OnFrequentyAskedQuestions()
{
    ShellExecute(NULL, _T("open"), ForkConfig::FAQ_URL, NULL, NULL, SW_SHOW);
}


void CTrafficMonitorApp::OnUpdateLog()
{
    //The fork's changes are in its release notes
    ShellExecute(NULL, _T("open"), ForkConfig::RELEASES_URL, NULL, NULL, SW_SHOW);
}


int CTrafficMonitorApp::ExitInstance()
{
    if (m_plugin_worker_exit_code != -1) return m_plugin_worker_exit_code;
    m_plugins.StopIsolatedPlugins();
    StopAdvancedSensors();
    UnregisterPromptLibraryHotkey();

    // 释放GDI+
    if (m_gdiplusToken)
        Gdiplus::GdiplusShutdown(m_gdiplusToken);
    if (m_controller_lock) ::CloseHandle(m_controller_lock);
    if (m_profile_lock) ::CloseHandle(m_profile_lock);

    return CWinApp::ExitInstance();
}

int CTrafficMonitorApp::GetAPIVersion()
{
    return 1;
}

const wchar_t* CTrafficMonitorApp::GetVersion()
{
    return VERSION;
}

double CTrafficMonitorApp::GetMonitorValue(MonitorItem item)
{
    switch (item)
    {
    case MI_UP: return m_out_speed;
    case MI_DOWN: return m_in_speed;
    case MI_CPU: return m_cpu_usage;
    case MI_MEMORY: return m_memory_usage;
    case MI_GPU_USAGE: return m_gpu.Value();
    case MI_CPU_TEMP: return m_cpu_temperature;
    case MI_GPU_TEMP: return m_gpu_temperature;
    case MI_HDD_TEMP: return m_hdd_temperature;
    case MI_MAIN_BOARD_TEMP: return m_main_board_temperature;
    case MI_HDD_USAGE: return m_hdd_usage;
    case MI_CPU_FREQ: return m_cpu_freq;
    case MI_TODAY_UP_TRAFFIC: return m_today_up_traffic;
    case MI_TODAY_DOWN_TRAFFIC: return m_today_down_traffic;
    }
    return 0.0;
}

const wchar_t* CTrafficMonitorApp::GetMonitorValueString(MonitorItem item, int is_main_window)
{
    static thread_local CString str_value;
    if (item == MI_TODAY_UP_TRAFFIC)
    {
        str_value = CCommon::KBytesToString(theApp.m_today_up_traffic / 1024u);
    }
    else if (item == MI_TODAY_DOWN_TRAFFIC)
    {
        str_value = CCommon::KBytesToString(theApp.m_today_down_traffic / 1024u);
    }
    else
    {
        DisplayItem display_item{};
        switch (item)
        {
        case MI_UP: display_item = DisplayItem::TDI_UP; break;
        case MI_DOWN: display_item = DisplayItem::TDI_DOWN; break;
        case MI_CPU: display_item = DisplayItem::TDI_CPU; break;
        case MI_MEMORY: display_item = DisplayItem::TDI_MEMORY; break;
        case MI_GPU_USAGE: display_item = DisplayItem::TDI_GPU_USAGE; break;
        case MI_CPU_TEMP: display_item = DisplayItem::TDI_CPU_TEMP; break;
        case MI_GPU_TEMP: display_item = DisplayItem::TDI_GPU_TEMP; break;
        case MI_HDD_TEMP: display_item = DisplayItem::TDI_HDD_TEMP; break;
        case MI_MAIN_BOARD_TEMP: display_item = DisplayItem::TDI_MAIN_BOARD_TEMP; break;
        case MI_HDD_USAGE: display_item = DisplayItem::TDI_HDD_USAGE; break;
        case MI_CPU_FREQ: display_item = DisplayItem::TDI_CPU_FREQ; break;
        }
        str_value = CommonDisplayItem(display_item).GetItemValueText(is_main_window);
    }
    return str_value.GetString();
}

void CTrafficMonitorApp::ShowNotifyMessage(const wchar_t* strMsg)
{
    CTrafficMonitorDlg* pMainWnd = dynamic_cast<CTrafficMonitorDlg*>(m_pMainWnd);
    if (pMainWnd != nullptr)
    {
        pMainWnd->ShowNotifyTip(CCommon::LoadText(IDS_TRAFFICMONITOR_PLUGIN_NITIFICATION), strMsg);
    }
}

unsigned short CTrafficMonitorApp::GetLanguageId() const
{
    return m_general_data.language.language_id;
}

const wchar_t* CTrafficMonitorApp::GetPluginConfigDir() const
{
    static thread_local std::wstring config_dir;
    config_dir = m_config_dir;
    config_dir += L"plugins\\";
    return config_dir.c_str();
}

int CTrafficMonitorApp::GetDPI(DPIType type) const
{
    switch (type)
    {
    case DPI_MAIN_WND:
        return m_dpi;
    case DPI_TASKBAR:
    {
        const int cached = m_cached_taskbar_dpi.load();
        return cached > 0 ? cached : m_dpi;
    }
    }
    return 0;
}

void* CTrafficMonitorApp::GetMainWindowHwnd()
{
    return m_pMainWnd ? m_pMainWnd->GetSafeHwnd() : nullptr;
}

void* CTrafficMonitorApp::GetTaskbarWindowHwnd()
{
    auto* dlg = CTrafficMonitorDlg::Instance();
    auto* bar = dlg ? dlg->GetTaskbarWindow() : nullptr;
    return bar ? bar->GetSafeHwnd() : nullptr;
}

const wchar_t* CTrafficMonitorApp::GetStringRes(const wchar_t* key, const wchar_t* section)
{
    return m_str_table.LoadText(key, section).c_str();
}
