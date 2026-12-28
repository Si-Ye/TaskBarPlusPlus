#define NOMINMAX
#include "PanelActions.h"
#include "TextUtil.h"
#include "resource.h"
#include <commctrl.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace tbpp
{
using Microsoft::WRL::ComPtr;

int showChoices(HWND owner, const wchar_t *heading, const std::wstring &body, const wchar_t *first,
                const wchar_t *second, const wchar_t *third)
{
    TASKDIALOG_BUTTON options[] = {{101, first}, {102, second}, {103, third}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = owner;
    config.pszWindowTitle = L"提示词库";
    config.pszMainInstruction = heading;
    config.pszContent = body.c_str();
    config.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pButtons = options;
    config.cButtons = third ? 3 : (second ? 2 : 1);
    config.nDefaultButton = IDCANCEL;
    int choice = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&config, &choice, nullptr, nullptr)))
    {
        MessageBoxW(owner, L"无法打开操作对话框。", L"提示词库", MB_OK | MB_ICONERROR);
    }
    return choice;
}

static std::wstring chooseFile(HWND owner, bool save, bool sqlite)
{
    ComPtr<IFileDialog> dialog;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog))))
    {
        MessageBoxW(owner, L"无法打开系统文件选择器。", L"提示词库", MB_OK | MB_ICONERROR);
        return {};
    }
    const COMDLG_FILTERSPEC types[] = {
        {sqlite ? L"SQLite 备份" : L"提示词 JSON", sqlite ? L"*.sqlite3;*.db;*.sqlite" : L"*.json"},
        {L"所有文件", L"*.*"}};
    dialog->SetFileTypes(2, types);
    dialog->SetDefaultExtension(sqlite ? L"sqlite3" : L"json");
    dialog->SetTitle(sqlite ? (save ? L"备份提示词库" : L"选择要恢复的备份") : (save ? L"导出提示词" : L"导入提示词"));
    FILEOPENDIALOGOPTIONS options{};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR |
                       (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    if (save)
    {
        const auto name = L"提示词-" + formatFileStampNow() + (sqlite ? L".sqlite3" : L".json");
        dialog->SetFileName(name.c_str());
    }
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)))
        return {};
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return {};
    std::wstring value = path;
    CoTaskMemFree(path);
    return value;
}

bool manageLibrary(HWND owner, PromptStore &store, const std::wstring &db, int command, std::wstring &feedback)
{
    const bool save = command == IDM_EXPORT || command == IDM_BACKUP;
    const auto path = chooseFile(owner, save, command == IDM_RESTORE || command == IDM_BACKUP);
    if (path.empty())
        return false;
    std::wstring error;
    bool success = false;
    if (command == IDM_IMPORT)
    {
        int choice = showChoices(owner, L"遇到相同标题和正文时",
                                 L"选择重复项的处理方式。标题相同、正文不同的提示词将作为新条目导入。", L"跳过已有条目",
                                 L"更新分类、标签和收藏", L"保留两个副本");
        if (choice == IDCANCEL)
            return false;
        ImportStats stats;
        auto policy = choice == 102 ? ImportConflict::Overwrite
                                    : (choice == 103 ? ImportConflict::Duplicate : ImportConflict::Skip);
        success = store.importJsonFile(path, policy, stats, &error);
        feedback = L"新增 " + std::to_wstring(stats.inserted) + L" · 更新 " + std::to_wstring(stats.updated) +
                   L" · 跳过 " + std::to_wstring(stats.skipped);
    }
    else if (command == IDM_EXPORT)
    {
        int count = 0;
        success = store.exportJsonFile(path, &count, &error);
        feedback = L"已导出 " + std::to_wstring(count) + L" 条提示词";
    }
    else if (command == IDM_BACKUP)
    {
        success = store.backupToFile(path, &error);
        feedback = L"已创建并核验备份";
    }
    else if (command == IDM_RESTORE)
    {
        if (showChoices(owner, L"从备份恢复提示词库？", L"所选备份将替换当前库。恢复前会自动保留原库副本。\n\n" + path,
                        L"恢复并保留原库副本") != 101)
            return false;
        store.close();
        RestoreResult result;
        success = PromptStore::restoreDatabaseFile(db, path, &result, &error);
        std::wstring reopen;
        if (!store.open(db, &reopen))
        {
            success = false;
            error += L"\n无法重新打开提示词库。\n" + reopen;
        }
        if (success)
        {
            feedback = L"已恢复 " + std::to_wstring(result.promptsAfter) + L" 条提示词";
            const auto detail = result.rollbackPath.empty() ? L"" : L"原库副本保存于\n" + result.rollbackPath;
            TaskDialog(owner, nullptr, L"提示词库", feedback.c_str(), detail.c_str(), TDCBF_OK_BUTTON,
                       TD_INFORMATION_ICON, nullptr);
        }
    }
    if (!success)
    {
        feedback = L"操作未完成";
        MessageBoxW(owner, error.c_str(), L"提示词库", MB_ICONERROR | MB_OK);
    }
    return success;
}

bool recoverLibrary(HWND owner, PromptStore &store, const std::wstring &db, const std::wstring &error)
{
    if (showChoices(owner, L"暂时无法打开提示词库", error + L"\n\n" + db, L"选择已有备份恢复…") != 101)
        return false;
    std::wstring feedback;
    return manageLibrary(owner, store, db, IDM_RESTORE, feedback) && store.isOpen();
}

} // namespace tbpp
