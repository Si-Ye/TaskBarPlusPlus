// Program.cpp - entry point, CLI dispatch, built-in self test and capture probe.
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "PromptStore.h"
#include "TextUtil.h"
#include "SelfTest.h"
#include "QuickCapture.h"
#include "Gui.h"
#include "AppMessages.h"

using namespace tbpp;

namespace {

// Writes UTF-16 text to a console (WriteConsoleW) or to a redirected pipe/file (UTF-8 bytes).
// For a GUI-subsystem process started from a console without inherited handles, attaches to
// the parent console so --help/--selftest remain readable.
class ConsoleOut {
public:
    explicit ConsoleOut(DWORD which) : which_(which) {}
    void write(const std::wstring& s) {
        if (!ready_) init();
        if (!h_ || h_ == INVALID_HANDLE_VALUE || s.empty()) return;
        DWORD mode = 0;
        if (GetConsoleMode(h_, &mode)) {
            DWORD written = 0;
            WriteConsoleW(h_, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
            return;
        }
        std::string u = wideToUtf8(s);
        DWORD written = 0;
        WriteFile(h_, u.data(), static_cast<DWORD>(u.size()), &written, nullptr);
    }

private:
    HANDLE h_ = nullptr;
    bool ready_ = false;
    DWORD which_;

    void init() {
        ready_ = true;
        static bool attachedTried = false;
        static bool attached = false;
        h_ = GetStdHandle(which_);
        if (h_ && h_ != INVALID_HANDLE_VALUE) return;
        if (!attachedTried) {
            attachedTried = true;
            attached = AttachConsole(ATTACH_PARENT_PROCESS) != 0;
        }
        if (attached) {
            h_ = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }
};

std::wstring num(long long v) { return std::to_wstring(v); }

void printUsage(ConsoleOut& out) {
    out.write(
        L"PromptLibrary 提示词库 — 独立离线提示词库\n"
        L"\n"
        L"用法:\n"
        L"  PromptLibrary.exe [--db <path>] [--new]             打开快捷面板或新建提示词\n"
        L"  PromptLibrary.exe --quick-capture [--db <path>]     捕获前台窗口选中文本并打开快速保存\n"
        L"  PromptLibrary.exe --capture-probe [--uia-off]       仅探测捕获结果（不输出正文）\n"
        L"  PromptLibrary.exe --import <file.json> [--on-conflict skip|overwrite|duplicate] [--db <path>]\n"
        L"  PromptLibrary.exe --export <file.json> [--db <path>]\n"
        L"  PromptLibrary.exe --backup <file.sqlite3> [--db <path>]\n"
        L"  PromptLibrary.exe --restore <file.sqlite3> [--db <path>]\n"
        L"  PromptLibrary.exe --selftest                        运行内置自检（临时目录）\n"
        L"  PromptLibrary.exe --help\n"
        L"\n"
        L"--on-conflict 默认 skip；skip=跳过已存在，overwrite=覆盖已存在，duplicate=一律新副本。\n"
        L"默认数据库: %APPDATA%\\TaskBarPlusPlus\\prompts.sqlite3\n"
        L"退出码: 0 成功, 1 操作失败, 2 参数错误, 3 未捕获到选中文本\n");
}

struct CliOptions {
    bool help = false;
    bool selftest = false;
    bool quickCapture = false;
    bool newDraft = false;
    HWND target = nullptr;
    HWND controller = nullptr;
    DWORD targetPid = 0;
    bool captureProbe = false;
    bool uiaOff = false;
    std::wstring importFile;
    std::wstring exportFile;
    std::wstring backupFile;
    std::wstring restoreFile;
    std::wstring conflict; // empty = skip
    std::wstring db;       // empty = default
};

bool parseArgs(int argc, LPWSTR* argv, CliOptions& o, std::wstring& err) {
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto needValue = [&](std::wstring& dst) -> bool {
            if (i + 1 >= argc) {
                err = L"选项缺少参数: " + a;
                return false;
            }
            dst = argv[++i];
            return true;
        };
        if (a == L"--help" || a == L"-h" || a == L"/?") {
            o.help = true;
        } else if (a == L"--selftest") {
            o.selftest = true;
        } else if (a == L"--quick-capture") {
            o.quickCapture = true;
        } else if (a == L"--new") {
            o.newDraft = true;
        } else if (a == L"--controller") {
            std::wstring value;
            if (!needValue(value)) return false;
            wchar_t* end = nullptr;
            auto handle = wcstoull(value.c_str(), &end, 10);
            if (!handle || *end) { err = L"无效的宿主窗口"; return false; }
            o.controller = reinterpret_cast<HWND>(handle);
        } else if (a == L"--target") {
            std::wstring window, pid;
            if (!needValue(window) || !needValue(pid)) return false;
            wchar_t* end = nullptr;
            auto handle = wcstoull(window.c_str(), &end, 10);
            if (!handle || *end) { err = L"无效的目标窗口"; return false; }
            auto process = wcstoull(pid.c_str(), &end, 10);
            if (!process || *end || process > MAXDWORD) { err = L"无效的目标进程"; return false; }
            o.target = reinterpret_cast<HWND>(handle);
            o.targetPid = static_cast<DWORD>(process);
        } else if (a == L"--capture-probe") {
            o.captureProbe = true;
        } else if (a == L"--uia-off") {
            o.uiaOff = true;
        } else if (a == L"--import") {
            if (!needValue(o.importFile)) return false;
        } else if (a == L"--export") {
            if (!needValue(o.exportFile)) return false;
        } else if (a == L"--backup") {
            if (!needValue(o.backupFile)) return false;
        } else if (a == L"--restore") {
            if (!needValue(o.restoreFile)) return false;
        } else if (a == L"--on-conflict") {
            if (!needValue(o.conflict)) return false;
        } else if (a == L"--db") {
            if (!needValue(o.db)) return false;
        } else {
            err = L"未知参数: " + a;
            return false;
        }
    }
    int commands = (o.help ? 1 : 0) + (o.selftest ? 1 : 0) + (o.captureProbe ? 1 : 0) +
                   (!o.importFile.empty() ? 1 : 0) + (!o.exportFile.empty() ? 1 : 0) +
                   (!o.backupFile.empty() ? 1 : 0) + (!o.restoreFile.empty() ? 1 : 0);
    if (commands > 1) {
        err = L"一次只能执行一个命令";
        return false;
    }
    if ((o.quickCapture && o.newDraft) || ((o.quickCapture || o.newDraft || o.target) && commands > 0)) {
        err = L"窗口操作不能与其它命令同时使用";
        return false;
    }
    if (o.uiaOff && !o.captureProbe) {
        err = L"--uia-off 只能与 --capture-probe 一起使用";
        return false;
    }
    if (!o.conflict.empty()) {
        if (o.importFile.empty()) {
            err = L"--on-conflict 只能与 --import 一起使用";
            return false;
        }
        ImportConflict policy;
        if (!PromptStore::parseConflictPolicy(o.conflict, policy)) {
            err = L"无效的冲突策略: " + o.conflict + L"（可选 skip|overwrite|duplicate）";
            return false;
        }
    }
    return true;
}

std::wstring resolveDb(const CliOptions& o) {
    return o.db.empty() ? defaultDbPath() : fullPathOf(o.db);
}

int runExport(const std::wstring& db, const std::wstring& file) {
    ConsoleOut out(STD_OUTPUT_HANDLE), errOut(STD_ERROR_HANDLE);
    if (!pathExists(db)) {
        errOut.write(L"错误：数据库不存在: " + db + L"\n");
        return 1;
    }
    PromptStore s;
    std::wstring err;
    if (!s.open(db, &err)) {
        errOut.write(L"错误：无法打开数据库: " + err + L"\n");
        return 1;
    }
    int count = 0;
    if (!s.exportJsonFile(file, &count, &err)) {
        errOut.write(L"错误：导出失败: " + err + L"\n");
        return 1;
    }
    out.write(L"exported=" + num(count) + L" path=" + fullPathOf(file) + L"\n");
    return 0;
}

int runImport(const std::wstring& db, const std::wstring& file, const std::wstring& conflict) {
    ConsoleOut out(STD_OUTPUT_HANDLE), errOut(STD_ERROR_HANDLE);
    WriterGuard guard(db);
    if (!guard.acquired()) {
        errOut.write(L"错误：库正在使用。请从面板导入，或关闭面板再试。\n");
        return 1;
    }
    ImportConflict policy = ImportConflict::Skip;
    if (!conflict.empty() && !PromptStore::parseConflictPolicy(conflict, policy)) policy = ImportConflict::Skip;
    PromptStore s;
    std::wstring err;
    if (!s.open(db, &err)) {
        errOut.write(L"错误：无法打开数据库: " + err + L"\n");
        return 1;
    }
    ImportStats st;
    if (!s.importJsonFile(file, policy, st, &err)) {
        errOut.write(L"错误：" + err + L"\n");
        return 1;
    }
    std::wstring pol = policy == ImportConflict::Skip ? L"skip"
                        : policy == ImportConflict::Overwrite ? L"overwrite" : L"duplicate";
    out.write(L"imported total=" + num(st.total) + L" inserted=" + num(st.inserted) +
              L" updated=" + num(st.updated) + L" skipped=" + num(st.skipped) + L" policy=" + pol + L"\n");
    return 0;
}

int runBackup(const std::wstring& db, const std::wstring& file) {
    ConsoleOut out(STD_OUTPUT_HANDLE), errOut(STD_ERROR_HANDLE);
    if (!pathExists(db)) {
        errOut.write(L"错误：数据库不存在: " + db + L"\n");
        return 1;
    }
    PromptStore s;
    std::wstring err;
    if (!s.open(db, &err)) {
        errOut.write(L"错误：无法打开数据库: " + err + L"\n");
        return 1;
    }
    if (!s.backupToFile(file, &err)) {
        errOut.write(L"错误：备份失败: " + err + L"\n");
        return 1;
    }
    out.write(L"backup=ok path=" + fullPathOf(file) + L"\n");
    return 0;
}

int runRestore(const std::wstring& db, const std::wstring& file) {
    ConsoleOut out(STD_OUTPUT_HANDLE), errOut(STD_ERROR_HANDLE);
    WriterGuard guard(db);
    if (!guard.acquired()) {
        errOut.write(L"错误：库正在使用。请从面板恢复，或关闭面板再试。\n");
        return 1;
    }
    std::wstring err;
    RestoreResult rr;
    if (!PromptStore::restoreDatabaseFile(db, file, &rr, &err)) {
        errOut.write(L"错误：恢复失败: " + err + L"\n");
        if (!rr.rollbackPath.empty()) errOut.write(L"回退副本: " + rr.rollbackPath + L"\n");
        return 1;
    }
    out.write(L"restore=ok promptsAfter=" + num(rr.promptsAfter) + L" rollback=" + rr.rollbackPath + L"\n");
    return 0;
}

int runCaptureProbe(bool enableUia) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CaptureResult r = captureSelectionText(identifyDestination(GetForegroundWindow()), enableUia);
    if (SUCCEEDED(hr)) CoUninitialize();
    ConsoleOut out(STD_OUTPUT_HANDLE);
    std::wstring method = r.method == CaptureMethod::Uia ? L"uia"
                          : r.method == CaptureMethod::NativeEdit ? L"edit" : L"none";
    out.write(L"method=" + method + L" length=" + num(static_cast<long long>(r.text.size())) +
              L" truncated=" + (r.truncated ? L"1" : L"0") +
              L" sourceApp=" + (r.sourceApp.empty() ? L"-" : r.sourceApp) +
              L" pid=" + num(static_cast<long long>(r.sourcePid)) +
              L" detail=" + (r.detail.empty() ? L"-" : r.detail) + L"\n");
    return r.text.empty() ? 3 : 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    CliOptions opt;
    std::wstring perr;
    bool ok = argv != nullptr && parseArgs(argc, argv, opt, perr);
    if (argv) LocalFree(argv);
    if (!ok) {
        ConsoleOut errOut(STD_ERROR_HANDLE);
        errOut.write(L"错误：" + (perr.empty() ? std::wstring(L"无法解析命令行") : perr) + L"\n");
        ConsoleOut out(STD_ERROR_HANDLE);
        printUsage(out);
        return 2;
    }

    if (opt.help) {
        ConsoleOut out(STD_OUTPUT_HANDLE);
        printUsage(out);
        return 0;
    }
    if (opt.selftest) return runSelfTest() == 0 ? 0 : 1;
    if (opt.captureProbe) return runCaptureProbe(!opt.uiaOff);

    const std::wstring db = resolveDb(opt);
    if (!opt.importFile.empty()) return runImport(db, fullPathOf(opt.importFile), opt.conflict);
    if (!opt.exportFile.empty()) return runExport(db, fullPathOf(opt.exportFile));
    if (!opt.backupFile.empty()) return runBackup(db, fullPathOf(opt.backupFile));
    if (!opt.restoreFile.empty()) return runRestore(db, fullPathOf(opt.restoreFile));

    Destination dest = identifyDestination(opt.target ? opt.target : GetForegroundWindow(), opt.targetPid);
    HRESULT hr = OleInitialize(nullptr);
    CaptureResult cap;
    if (opt.quickCapture) {
        cap = captureSelectionText(dest);
    }
    OpenMode mode = opt.quickCapture ? OpenMode::Capture : (opt.newDraft ? OpenMode::New : OpenMode::Browse);
    int rc = runGuiApp(hInstance, db, opt.controller, mode, dest, cap);
    if (SUCCEEDED(hr)) OleUninitialize();
    return rc;
}
