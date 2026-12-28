// SelfTest.cpp - built-in --selftest smoke suite (temp dir only; never touches the user DB).
#include "SelfTest.h"
#include "PromptStore.h"
#include "Template.h"
#include "Json.h"
#include "TextUtil.h"

#include <cstdio>
#include <string>
#include <vector>

namespace tbpp {
namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const char* name) {
    if (ok) {
        ++g_pass;
        std::printf("ok - %s\n", name);
    } else {
        ++g_fail;
        std::printf("not ok - %s\n", name);
    }
}

std::wstring makeTempDir() {
    wchar_t base[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH, base);
    if (!n || n >= MAX_PATH) return {};
    std::wstring dir(base, n);
    dir += L"tbpp_prompt_selftest_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
           std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return {};
    return dir;
}

void removeTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            std::wstring child = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                removeTree(child);
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

void testTemplate() {
    TemplateContext ctx;
    ctx.now.wYear = 2026;
    ctx.now.wMonth = 7;
    ctx.now.wDay = 8;
    ctx.now.wHour = 9;
    ctx.now.wMinute = 5;
    ctx.now.wSecond = 7;
    ctx.selection = L"选中文本";
    ctx.hasSelection = true;
    check(renderTemplate(L"{{date}}", ctx) == L"2026-07-08", "template date");
    check(renderTemplate(L"{{time}}", ctx) == L"09:05:07", "template time");
    check(renderTemplate(L"{{datetime}}", ctx) == L"2026-07-08 09:05:07", "template datetime");
    check(renderTemplate(L"A{{selection}}B", ctx) == L"A选中文本B", "template selection");
    check(renderTemplate(L"\\{{date}}", ctx) == L"{{date}}", "template escaped variable");
    check(renderTemplate(LR"(\\server\share\目录 {{date}})", ctx) == LR"(\\server\share\目录 2026-07-08)", "template UNC paths");
    check(renderTemplate(LR"(\\{{time}})", ctx) == LR"(\09:05:07)", "escaped slash before variable");
    {
        TemplateContext wide = ctx;
        wide.selection = std::wstring(700000, L'文');
        bool overflow = false;
        std::wstring repeated;
        for (int i = 0; i < 8; ++i) repeated += L"{{selection}}";
        check(renderTemplate(repeated, wide, &overflow).empty() && overflow, "template rejects excess expansion");
    }
    check(renderTemplate(L"{{date}} {{unknown}} {{", ctx) == L"2026-07-08 {{unknown}} {{", "template unknown literal");
    TemplateContext noSel;
    noSel.now = ctx.now;
    check(renderTemplate(L"[{{selection}}]", noSel) == L"[]", "template no selection empty");
    // Selection text is inserted verbatim and never re-scanned for variables.
    TemplateContext raw;
    raw.now = ctx.now;
    raw.hasSelection = true;
    raw.selection = L"{{date}}";
    check(renderTemplate(L"{{selection}}", raw) == L"{{date}}", "template selection not re-expanded");
}

void testJson() {
    JsonValue v;
    std::wstring err;
    check(parseJsonText(L"{\"a\":[1,\"x\",true,null]}", v, err), "json basic parse");
    check(!parseJsonText(L"{\"a\":1,}", v, err), "json trailing comma rejected");
    check(!parseJsonText(L"{\"a\":1,\"a\":2}", v, err), "json duplicate key rejected");
    check(parseJsonText(L"\"\\u4e2d\\u6587\"", v, err) && v.type == JsonValue::Type::String &&
              v.stringValue == L"中文",
          "json unicode escape");
    check(!parseJsonText(L"\"\\ud800\"", v, err), "json lone surrogate rejected");
}

void testStoreAndFiles(const std::wstring& dir) {
    const std::wstring dbPath = dir + L"提示 库.sqlite3";
    PromptStore s;
    std::wstring err;
    check(s.open(dbPath, &err), "store open with unicode path");

    Prompt p;
    p.title = L"自检标题";
    p.content = L"第一行\r\nSecond line 👩‍👩‍👧‍👦 e\u0301\r\n折扣 100% 完成";
    p.category = L"工作";
    p.tags = {L"重复", L"重复", L"A", L"a"};
    p.sourceApp = L"selftest";
    check(s.addPrompt(p, &err) && p.id > 0, "store addPrompt");
    check(p.tags.size() == 2, "store duplicate tags normalized");

    Prompt q;
    q.title = L"axb under_score";
    q.content = L"a_b 与 axb 区分";
    q.category = L"写作";
    check(s.addPrompt(q, &err), "store addPrompt second");

    std::vector<Prompt> list;
    PromptQuery pq;
    pq.search = L"100%";
    check(s.listPrompts(pq, list, &err) && list.size() == 1 && list[0].id == p.id, "search literal percent");
    pq.search = L"a_b";
    check(s.listPrompts(pq, list, &err) && list.size() == 1 && list[0].id == q.id, "search literal underscore");
    pq.search = L"自检 工作";
    check(s.listPrompts(pq, list, &err) && list.size() == 1 && list[0].id == p.id, "search title and category");
    pq.search.clear();
    pq.filter = PromptFilterKind::Tag;
    pq.filterValue = L"a";
    check(s.listPrompts(pq, list, &err) && list.size() == 1 && list[0].id == p.id, "filter by tag case-insensitive");
    check(s.setFavorite(p.id, true, &err), "store setFavorite");
    p.favorite = true;
    PromptCounts counts;
    check(s.listCounts(counts, &err) && counts.all == 2 && counts.favorites == 1, "store listCounts");

    // Round-trip edit and fetch.
    p.title = L"自检标题改";
    p.content += L"\r\n追加";
    check(s.updatePrompt(p, &err), "store updatePrompt");
    Prompt fetched;
    check(s.getPrompt(p.id, fetched, &err) && fetched.title == L"自检标题改" && fetched.favorite &&
              fetched.content.find(L"追加") != std::wstring::npos,
          "store getPrompt roundtrip");

    // Export / import / conflict policies into a second store.
    const std::wstring expPath = dir + L"导出文件.json";
    int exported = 0;
    check(s.exportJsonFile(expPath, &exported, &err) && exported == 2, "exportJsonFile");
    PromptStore dst;
    const std::wstring dstPath = dir + L"目标库.sqlite3";
    check(dst.open(dstPath, &err), "second store open");
    ImportStats stats;
    check(dst.importJsonFile(expPath, ImportConflict::Duplicate, stats, &err) && stats.inserted == 2 &&
              stats.total == 2,
          "import duplicate");
    check(dst.importJsonFile(expPath, ImportConflict::Duplicate, stats, &err) && stats.inserted == 2,
          "import duplicate copies again");
    check(dst.importJsonFile(expPath, ImportConflict::Skip, stats, &err) && stats.skipped == 2 &&
              stats.inserted == 0,
          "import skip");
    int64_t before = 0;
    check(dst.countPrompts(before, &err) && before == 4, "import skip leaves count");
    const std::wstring badPath = dir + L"坏导入.json";
    {
        HANDLE h = CreateFileW(badPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        const char bad[] = "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"ok\",\"content\":\"x\"},{\"title\":\"bad\"}]}";
        DWORD written = 0;
        if (h != INVALID_HANDLE_VALUE) {
            WriteFile(h, bad, sizeof(bad) - 1, &written, nullptr);
            CloseHandle(h);
        }
    }
    check(!dst.importJsonFile(badPath, ImportConflict::Duplicate, stats, &err), "import bad batch rejected");
    int64_t afterBad = 0;
    check(dst.countPrompts(afterBad, &err) && afterBad == before, "bad import rolled back whole batch");

    // Backup, mutate, restore, and reject a corrupt source.
    const std::wstring bakPath = dir + L"备份 1.sqlite3";
    check(dst.backupToFile(bakPath, &err), "backupToFile");
    Prompt extra;
    extra.title = L"备份后新增";
    extra.content = L"只存在于当前库";
    check(dst.addPrompt(extra, &err), "mutate after backup");
    int64_t mutated = 0;
    check(dst.countPrompts(mutated, &err) && mutated == 5, "mutated count");
    RestoreResult rr;
    check(dst.restoreFromFile(bakPath, &rr, &err) && rr.ok && rr.promptsAfter == 4 && !rr.rollbackPath.empty(),
          "restoreFromFile roundtrip");
    int64_t restored = 0;
    check(dst.countPrompts(restored, &err) && restored == 4, "restored count");
    check(pathExists(rr.rollbackPath), "restore rollback file exists");

    const std::wstring corruptPath = dir + L"损坏备份.sqlite3";
    {
        HANDLE h = CreateFileW(corruptPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        const char junk[] = "not a sqlite database at all";
        DWORD written = 0;
        if (h != INVALID_HANDLE_VALUE) {
            WriteFile(h, junk, sizeof(junk) - 1, &written, nullptr);
            CloseHandle(h);
        }
    }
    RestoreResult badRr;
    check(!dst.restoreFromFile(corruptPath, &badRr, &err), "corrupt restore rejected");
    int64_t stillRestored = 0;
    check(dst.countPrompts(stillRestored, &err) && stillRestored == 4, "corrupt restore leaves live db intact");
    dst.close();
    s.close();

    check(defaultDbPath().find(L"TaskBarPlusPlus") != std::wstring::npos &&
              defaultDbPath().find(L"prompts.sqlite3") != std::wstring::npos,
          "defaultDbPath shape");
    check(pathExists(dbPath), "database file exists on disk");
}

} // namespace

int runSelfTest() {
    g_pass = 0;
    g_fail = 0;
    std::wstring dir = makeTempDir();
    if (dir.empty()) return 1;
    testTemplate();
    testJson();
    testStoreAndFiles(dir + L"\\");
    removeTree(dir);
    std::printf("RESULT selftest pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail;
}

} // namespace tbpp
