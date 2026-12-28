// PromptStoreTests.cpp - storage, import/export, backup/restore tests for PromptLibrary.
#include "PromptStore.h"
#include "Json.h"
#include "TextUtil.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsqlite/winsqlite3.h>

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace tbpp;

namespace {

int g_pass = 0;
int g_fail = 0;
std::wstring g_current;

void emit(const std::wstring& s)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        DWORD written = 0;
        WriteConsoleW(h, s.c_str(), static_cast<DWORD>(s.size()), &written, nullptr);
        return;
    }
    std::string u = wideToUtf8(s);
    DWORD written = 0;
    if (h != INVALID_HANDLE_VALUE) WriteFile(h, u.data(), static_cast<DWORD>(u.size()), &written, nullptr);
}

std::wstring join(const std::vector<std::wstring>& v, const wchar_t* sep = L",")
{
    std::wstring out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

void checkImpl(bool cond, const char* expr, int line, const std::wstring& detail = L"")
{
    if (cond) {
        ++g_pass;
        return;
    }
    ++g_fail;
    std::wstring msg = L"not ok - ";
    msg += g_current;
    msg += L" [line ";
    msg += std::to_wstring(line);
    msg += L"] check failed: ";
    msg += utf8ToWide(expr);
    if (!detail.empty()) { msg += L" | "; msg += detail; }
    msg += L"\n";
    emit(msg);
}

#define CHECK(cond) checkImpl((cond), #cond, __LINE__)
#define CHECK_MSG(cond, detail) checkImpl((cond), #cond, __LINE__, (detail))

void begin(const wchar_t* name)
{
    g_current = name;
    emit(std::wstring(L"# ") + name + L"\n");
}

std::wstring nowMs()
{
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

bool removeTree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(dir.c_str()) != 0;
}

std::string readFileBytes(const std::wstring& path, bool& ok)
{
    ok = false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return {}; }
    std::string data(static_cast<size_t>(sz.QuadPart), '\0');
    DWORD got = 0;
    if (!data.empty() && (!ReadFile(h, &data[0], static_cast<DWORD>(data.size()), &got, nullptr) || got != data.size())) {
        CloseHandle(h);
        return {};
    }
    CloseHandle(h);
    ok = true;
    return data;
}

bool writeFileBytes(const std::wstring& path, const std::string& data)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = data.empty() || (WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &wrote, nullptr) && wrote == data.size());
    CloseHandle(h);
    return ok;
}

std::string w2u(const std::wstring& s) { return wideToUtf8(s); }

// Creates a version-1 schema database at path (for migration tests).
bool createV1Db(const std::wstring& path, const std::vector<std::pair<std::wstring, std::wstring>>& samples)
{
    std::string utf8 = wideToUtf8(path);
    sqlite3* db = nullptr;
    if (sqlite3_open(utf8.c_str(), &db) != SQLITE_OK) { if (db) sqlite3_close(db); return false; }
    const char* schema =
        "CREATE TABLE prompts (id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, content TEXT NOT NULL,"
        " category TEXT NOT NULL DEFAULT '', favorite INTEGER NOT NULL DEFAULT 0 CHECK (favorite IN (0,1)),"
        " created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL);"
        "CREATE TABLE tags (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL UNIQUE COLLATE NOCASE);"
        "CREATE TABLE prompt_tags (prompt_id INTEGER NOT NULL REFERENCES prompts(id) ON DELETE CASCADE,"
        " tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE, PRIMARY KEY (prompt_id, tag_id));"
        "CREATE INDEX idx_prompts_updated ON prompts(updated_at DESC, id DESC);"
        "CREATE INDEX idx_prompts_category ON prompts(category);"
        "CREATE INDEX idx_prompt_tags_tag ON prompt_tags(tag_id);"
        "PRAGMA user_version = 1;";
    bool ok = sqlite3_exec(db, schema, nullptr, nullptr, nullptr) == SQLITE_OK;
    for (size_t i = 0; ok && i < samples.size(); ++i) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db, "INSERT INTO prompts(title,content,category,favorite,created_at,updated_at) VALUES(?1,?2,?3,0,1000,1000);", -1, &st, nullptr) != SQLITE_OK) { ok = false; break; }
        sqlite3_bind_text16(st, 1, samples[i].first.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text16(st, 2, samples[i].second.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text16(st, 3, L"旧分类", -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return ok;
}

Prompt makePrompt(std::wstring title, std::wstring content, std::wstring category,
                  std::vector<std::wstring> tags, bool favorite, std::wstring sourceApp = L"PromptLibrary")
{
    Prompt p;
    p.title = std::move(title);
    p.content = std::move(content);
    p.category = std::move(category);
    p.tags = std::move(tags);
    p.favorite = favorite;
    p.sourceApp = std::move(sourceApp);
    return p;
}

void testOpenAndSchema(const std::wstring& dir)
{
    begin(L"open_creates_database_schema_v2");
    std::wstring dbPath = dir + L"子目录\\新库.sqlite3";
    CHECK(!pathExists(dbPath));
    {
        PromptStore s;
        std::wstring err;
        CHECK_MSG(s.open(dbPath, &err), err);
        CHECK(s.isOpen());
        CHECK(pathExists(dbPath));
        CHECK(s.dbPath() == fullPathOf(dbPath));
        PromptCounts c;
        CHECK(s.listCounts(c));
        CHECK(c.all == 0 && c.favorites == 0);
    }
    {
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(w2u(dbPath).c_str(), &raw) == SQLITE_OK);
        if (raw) {
            sqlite3_stmt* st = nullptr;
            CHECK(sqlite3_prepare_v2(raw, "PRAGMA user_version;", -1, &st, nullptr) == SQLITE_OK);
            CHECK(st && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2);
            sqlite3_finalize(st);
            st = nullptr;
            CHECK(sqlite3_prepare_v2(raw, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN ('prompts','tags','prompt_tags');", -1, &st, nullptr) == SQLITE_OK);
            CHECK(st && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 3);
            sqlite3_finalize(st);
            sqlite3_close(raw);
        }
    }
    {
        PromptStore s;
        CHECK(s.open(dbPath));
        CHECK(s.open(dbPath)); // reopening own connection works
        s.close();
        CHECK(!s.isOpen());
    }
}

void testCrudAndValidation(const std::wstring& dir)
{
    begin(L"crud_validation_and_roundtrip");
    std::wstring dbPath = dir + L"crud.sqlite3";
    PromptStore s;
    std::wstring err;
    CHECK_MSG(s.open(dbPath, &err), err);

    Prompt p = makePrompt(L"  我的标题  ", L"第一行\n第二行 {{date}}", L"  工作  ", { L" Work ", L"work", L"计划", L"WORK" }, true, L"  test-app ");
    CHECK_MSG(s.addPrompt(p, &err), err);
    CHECK(p.id > 0);
    CHECK(p.title == L"我的标题");
    CHECK(p.content == L"第一行\n第二行 {{date}}");
    CHECK(p.category == L"工作");
    CHECK(p.tags.size() == 2 && p.tags[0] == L"Work" && p.tags[1] == L"计划");
    CHECK(p.favorite);
    CHECK(p.sourceApp == L"test-app");
    CHECK(p.createdAt > 1600000000000LL);
    CHECK(p.updatedAt == p.createdAt);

    Prompt got;
    CHECK_MSG(s.getPrompt(p.id, got, &err), err);
    CHECK(got.id == p.id && got.title == p.title && got.content == p.content && got.category == p.category);
    CHECK(got.tags.size() == 2 && got.tags[0] == L"Work" && got.tags[1] == L"计划");
    CHECK(got.favorite && got.sourceApp == L"test-app");
    CHECK(got.createdAt == p.createdAt && got.updatedAt == p.updatedAt);

    // Not found
    Prompt missing;
    CHECK(!s.getPrompt(999999, missing));
    CHECK(!missing.title.size());

    // Validation failures leave row count untouched
    {
        Prompt bad = makePrompt(L"x", L" \n\t ", L"", {}, false);
        CHECK(!s.addPrompt(bad, &err));
        CHECK_MSG(!err.empty(), err);
        bad.content = L"ok"; bad.title = std::wstring(201, L'长');
        CHECK(!s.addPrompt(bad, &err));
        bad.title = L"ok"; bad.category = std::wstring(61, L'类');
        CHECK(!s.addPrompt(bad, &err));
        bad.category = L""; bad.sourceApp.clear(); bad.tags.clear();
        for (int i = 0; i < 21; ++i) bad.tags.push_back(L"t" + std::to_wstring(i));
        CHECK(!s.addPrompt(bad, &err));
        bad.tags.assign(1, std::wstring(41, L'标'));
        CHECK(!s.addPrompt(bad, &err));
        bad.tags.assign({ L"ok" + std::wstring(1, L'\x01') });
        CHECK(!s.addPrompt(bad, &err));
    }
    int64_t cnt = 0;
    CHECK(s.countPrompts(cnt));
    CHECK(cnt == 1);

    // Blank title is derived from the first content line; content itself is kept verbatim.
    {
        Prompt derived = makePrompt(L"   ", L"  \n  首行内容  \n第二行  ", L"", { L"ok", L"", L"  " }, false, std::wstring(300, L'应').c_str());
        CHECK_MSG(s.addPrompt(derived, &err), err);
        CHECK(derived.title == L"首行内容");
        CHECK(derived.content == L"  \n  首行内容  \n第二行  ");
        CHECK(derived.tags == std::vector<std::wstring>({ L"ok" }));
        CHECK(derived.sourceApp.size() == 260);
        Prompt got2;
        CHECK_MSG(s.getPrompt(derived.id, got2, &err), err);
        CHECK(got2.title == L"首行内容" && got2.tags.size() == 1 && got2.tags[0] == L"ok");
        // Remove so later count/tag assertions run against the original single prompt.
        CHECK_MSG(s.deletePrompt(derived.id, &err), err);
        CHECK(s.countPrompts(cnt) && cnt == 1);
    }

    // Update
    int64_t oldCreated = p.createdAt;
    int64_t oldUpdated = p.updatedAt;
    Sleep(5);
    p.title = L"更新后的标题";
    p.content = L"新正文";
    p.category = L" 生活 ";
    p.tags = { L"新标签", L"计划" };
    p.favorite = false;
    p.sourceApp = L"other";
    CHECK_MSG(s.updatePrompt(p, &err), err);
    CHECK(p.category == L"生活");
    CHECK(p.createdAt == oldCreated);
    CHECK(p.updatedAt >= oldUpdated);
    CHECK_MSG(s.getPrompt(p.id, got, &err), err);
    CHECK(got.title == L"更新后的标题" && got.content == L"新正文" && got.category == L"生活");
    CHECK(got.tags == std::vector<std::wstring>({ L"新标签", L"计划" }));
    CHECK(!got.favorite && got.sourceApp == L"other");

    // Old tag "Work" should be gone from tags facet
    std::vector<FacetCount> tags;
    CHECK(s.listTags(tags));
    CHECK(tags.size() == 2);
    bool hasWork = false;
    for (auto& t : tags) if (t.name == L"Work") hasWork = true;
    CHECK(!hasWork);

    // Update missing / invalid
    Prompt ghost = p;
    ghost.id = 424242;
    CHECK(!s.updatePrompt(ghost, &err));
    ghost.id = 0;
    CHECK(!s.updatePrompt(ghost, &err));
    ghost.id = p.id; ghost.title = L""; ghost.content = L" \n\t ";
    CHECK(!s.updatePrompt(ghost, &err));
    CHECK_MSG(s.getPrompt(p.id, got, &err), err);
    CHECK(got.title == L"更新后的标题"); // failed update did not corrupt

    // favorite toggle must not modify updatedAt
    int64_t updBefore = got.updatedAt;
    CHECK_MSG(s.setFavorite(p.id, true, &err), err);
    CHECK_MSG(s.getPrompt(p.id, got, &err), err);
    CHECK(got.favorite);
    CHECK(got.updatedAt == updBefore);
    CHECK(s.setFavorite(p.id, false));
    CHECK(!s.setFavorite(123456, true));
    CHECK(!s.deletePrompt(123456));

    // Delete
    CHECK_MSG(s.deletePrompt(p.id, &err), err);
    CHECK(!s.getPrompt(p.id, got));
    CHECK(s.listTags(tags));
    CHECK(tags.empty());
    PromptCounts c;
    CHECK(s.listCounts(c));
    CHECK(c.all == 0 && c.favorites == 0);

    // Re-add identical title/content after delete works
    Prompt again = makePrompt(L"更新后的标题", L"新正文", L"生活", {}, false);
    CHECK_MSG(s.addPrompt(again, &err), err);
    CHECK(again.id != p.id);

    // Unicode / emoji / controls roundtrip
    std::wstring emoji = L"表情😀与中文\t制表\n换行\r回车\"引号\\反斜杠";
    Prompt u = makePrompt(L"Emoji 😀 \"quote\" \\ slash", emoji, L"", { L"标签😀", L"tag \"x\"" }, false, L"app😀");
    CHECK_MSG(s.addPrompt(u, &err), err);
    CHECK_MSG(s.getPrompt(u.id, got, &err), err);
    CHECK(got.content == emoji);
    CHECK(got.tags.size() == 2 && got.tags[0] == L"tag \"x\"" && got.tags[1] == L"标签😀");
    CHECK(got.sourceApp == L"app😀");
}

void testListingAndSearch(const std::wstring& dir)
{
    begin(L"listing_filters_search_like_escape");
    std::wstring dbPath = dir + L"list.sqlite3";
    PromptStore s;
    CHECK(s.open(dbPath));

    std::vector<Prompt> seeded;
    auto add = [&](const wchar_t* title, const wchar_t* content, const wchar_t* cat, std::vector<std::wstring> tags, bool fav) {
        Prompt p = makePrompt(title, content, cat, std::move(tags), fav, L"seed");
        std::wstring err;
        CHECK_MSG(s.addPrompt(p, &err), err);
        seeded.push_back(p);
        Sleep(2);
    };
    add(L"Alpha 标题", L"内容 one apple", L"工作", { L"常用", L"Beta" }, true);
    add(L"Beta 标题", L"内容 hundred% done", L"工作", { L"常用" }, false);
    add(L"Gamma", L"snake_case and back\\slash", L"生活", { L"私人" }, true);
    add(L"Delta", L"100% 完成", L"", { L"Beta", L"私人" }, false);
    add(L"Epsilon", L"line1\nline2 keyword", L"学习", {}, false);

    auto ids = [](const std::vector<Prompt>& v) {
        std::vector<int64_t> r;
        for (auto& p : v) r.push_back(p.id);
        return r;
    };
    std::vector<Prompt> list;
    std::wstring err;

    // Default order: updated_at DESC -> last added first
    CHECK_MSG(s.listPrompts(PromptQuery{}, list, &err), err);
    CHECK(list.size() == 5);
    CHECK(list[0].id == seeded[4].id && list[4].id == seeded[0].id);
    CHECK(list[0].tags.empty());
    CHECK(list[4].tags.size() == 2 && list[4].tags[0] == L"Beta" && list[4].tags[1] == L"常用");

    // Favorites filter
    PromptQuery q;
    q.favoritesOnly = true;
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2 && list[0].id == seeded[2].id && list[1].id == seeded[0].id);
    q = PromptQuery{};
    q.filter = PromptFilterKind::Favorites;
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2);

    // Category filter (exact match)
    q = PromptQuery{};
    q.filter = PromptFilterKind::Category;
    q.filterValue = L"工作";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2 && list[0].id == seeded[1].id && list[1].id == seeded[0].id);
    q.filterValue = L"工";
    CHECK(s.listPrompts(q, list) && list.empty());
    q.filter = PromptFilterKind::All; // value ignored for All
    q.filterValue = L"工作";
    CHECK(s.listPrompts(q, list) && list.size() == 5);

    // Tag filter (exact, case-insensitive per column collation? our comparison is '=' vs nocase column -> NOCASE applies)
    q = PromptQuery{};
    q.filter = PromptFilterKind::Tag;
    q.filterValue = L"常用";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2);
    q.filterValue = L"beta";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2 && list[0].id == seeded[3].id && list[1].id == seeded[0].id);
    q.filterValue = L"不存在";
    CHECK(s.listPrompts(q, list) && list.empty());

    // Search: single term across title/content/category/tag
    q = PromptQuery{};
    q.search = L"keyword";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[4].id);
    q.search = L"常用";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2);
    q.search = L"生活";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[2].id);
    q.search = L"alpha";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[0].id);
    q.search = L"ALPHA";
    CHECK(s.listPrompts(q, list) && list.size() == 1);

    // Multiple terms: AND semantics
    q.search = L"内容  apple";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[0].id);
    q.search = L"内容  apple 工作";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[0].id);
    q.search = L"alpha 不存在";
    CHECK(s.listPrompts(q, list) && list.empty());
    q.search = L"   ";
    CHECK(s.listPrompts(q, list) && list.size() == 5);

    // LIKE escaping: '%' must be literal
    q.search = L"%";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2);
    q.search = L"100%";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[3].id);
    q.search = L"hundred%";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[1].id);
    q.search = L"d%e"; // literal d%e does not occur; an unescaped % would match "done"
    CHECK(s.listPrompts(q, list) && list.empty());

    // '_' literal
    q.search = L"snake_case";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[2].id);
    q.search = L"a_e"; // literal a_e does not occur; an unescaped _ would match "ake" in snake_case
    CHECK(s.listPrompts(q, list) && list.empty());
    q.search = L"snakeXcase";
    CHECK(s.listPrompts(q, list) && list.empty());

    // '\' literal
    q.search = L"back\\slash";
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[2].id);
    q.search = L"back\\";
    CHECK(s.listPrompts(q, list) && list.size() == 1);

    // Combined filters
    q = PromptQuery{};
    q.search = L"内容";
    q.favoritesOnly = true;
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[0].id);
    q = PromptQuery{};
    q.filter = PromptFilterKind::Tag;
    q.filterValue = L"常用";
    q.favoritesOnly = true;
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 1 && list[0].id == seeded[0].id);

    // Limit
    q = PromptQuery{};
    q.limit = 2;
    CHECK(s.listPrompts(q, list));
    CHECK(list.size() == 2 && list[0].id == seeded[4].id && list[1].id == seeded[3].id);
    q.limit = -5; // treated as unlimited
    CHECK(s.listPrompts(q, list) && list.size() == 5);

    // Facets
    PromptCounts counts;
    CHECK(s.listCounts(counts));
    CHECK(counts.all == 5 && counts.favorites == 2);
    std::vector<FacetCount> cats;
    CHECK(s.listCategories(cats));
    CHECK(cats.size() == 3); // empty category excluded
    bool catOk = cats.size() == 3; // ordered by nocase collation (binary order among CJK)
    std::vector<FacetCount> tags;
    CHECK(s.listTags(tags));
    CHECK(tags.size() == 3);
    for (auto& t : tags) {
        if (t.name == L"常用" && t.count != 2) catOk = false;
        if (t.name == L"Beta" && t.count != 2) catOk = false;
        if (t.name == L"私人" && t.count != 2) catOk = false;
    }
    CHECK(catOk);

    // Persistence across reopen
    s.close();
    PromptStore s2;
    CHECK_MSG(s2.open(dbPath, &err), err);
    CHECK(s2.listPrompts(PromptQuery{}, list) && list.size() == 5);
    bool tagLoaded = false;
    for (auto& p : list) if (p.id == seeded[0].id) tagLoaded = (p.tags.size() == 2 && p.tags[0] == L"Beta" && p.tags[1] == L"常用");
    CHECK(tagLoaded);
}

void testExportImport(const std::wstring& dir)
{
    begin(L"export_json_and_import_policies");
    std::wstring srcDb = dir + L"export-src.sqlite3";
    std::wstring dstDb = dir + L"import-dst.sqlite3";
    PromptStore src;
    CHECK(src.open(srcDb));

    Prompt a = makePrompt(L"标题 \"A\"\n换行", L"正文 \\ \"quoted\" 😀", L"分类1", { L"标签A", L"tag b" }, true, L"winword");
    Prompt b = makePrompt(L"Plain B", L"line1\r\nline2\ttab", L"", {}, false, L"");
    Prompt c = makePrompt(L"标题C", L"内容C", L"分类2", { L"标签C" }, false, L"notepad");
    std::wstring err;
    CHECK_MSG(src.addPrompt(a, &err), err);
    CHECK_MSG(src.addPrompt(b, &err), err);
    CHECK_MSG(src.addPrompt(c, &err), err);

    std::wstring json;
    CHECK(src.exportJson(json, &err));
    CHECK(json.find(L"\"format\": \"tbpp-prompt-library\"") != std::wstring::npos);
    CHECK(json.find(L"\"version\": 1") != std::wstring::npos);
    CHECK(json.find(L"😀") != std::wstring::npos);
    CHECK(json.find(L"\"sourceApp\": \"winword\"") != std::wstring::npos);

    // Reimport exported text with duplicate policy into fresh DB
    PromptStore dst;
    CHECK_MSG(dst.open(dstDb, &err), err);
    ImportStats stats;
    CHECK_MSG(dst.importJson(json, ImportConflict::Duplicate, stats, &err), err);
    CHECK(stats.total == 3 && stats.inserted == 3 && stats.updated == 0 && stats.skipped == 0);
    std::vector<Prompt> list;
    CHECK(dst.listPrompts(PromptQuery{}, list));
    CHECK(list.size() == 3);
    // Export order asc id -> list desc id: c, b, a
    CHECK(list[0].title == L"标题C" && list[2].title == L"标题 \"A\"\n换行");
    Prompt got;
    // find a by title
    Prompt* pa = nullptr;
    for (auto& p : list) if (p.title == L"标题 \"A\"\n换行") pa = &p;
    CHECK(pa != nullptr);
    if (pa) {
        CHECK(pa->content == L"正文 \\ \"quoted\" 😀");
        CHECK(pa->category == L"分类1");
        CHECK(pa->sourceApp == L"winword");
        CHECK(pa->favorite && pa->tags.size() == 2 && pa->tags[0] == L"tag b" && pa->tags[1] == L"标签A");
    }

    // Duplicate policy again -> appends copies
    CHECK_MSG(dst.importJson(json, ImportConflict::Duplicate, stats, &err), err);
    CHECK(stats.total == 3 && stats.inserted == 3);
    int64_t cnt = 0;
    CHECK(dst.countPrompts(cnt) && cnt == 6);

    // Skip policy: nothing new when all match
    CHECK_MSG(dst.importJson(json, ImportConflict::Skip, stats, &err), err);
    CHECK(stats.total == 3 && stats.skipped == 3 && stats.inserted == 0 && stats.updated == 0);
    CHECK(dst.countPrompts(cnt) && cnt == 6);

    // New payload: one matching (updated content same title), one new
    std::wstring payload2 =
        L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":["
        L"{\"title\":\"Plain B\",\"content\":\"line1\\r\\nline2\\ttab\",\"category\":\"改分类\",\"tags\":[\"新标签\",\"标签C\"],\"favorite\":true,\"sourceApp\":\"imported\",\"updatedAt\":1700000000000},"
        L"{\"title\":\"新条目\",\"content\":\"新内容\",\"tags\":[\"新标签\"],\"favorite\":false,\"createdAt\":1700000001000,\"updatedAt\":1700000002000}"
        L"]}";
    CHECK_MSG(dst.importJson(payload2, ImportConflict::Skip, stats, &err), err);
    CHECK(stats.total == 2 && stats.skipped == 1 && stats.inserted == 1);
    CHECK(dst.countPrompts(cnt) && cnt == 7);

    CHECK_MSG(dst.importJson(payload2, ImportConflict::Overwrite, stats, &err), err);
    // Both payload entries now already exist (the new one came from the Skip pass above).
    CHECK(stats.total == 2 && stats.updated == 2 && stats.inserted == 0);
    CHECK(dst.countPrompts(cnt) && cnt == 7);

    // Verify overwrite effects on all "Plain B" copies? Only first by id updated per import call; verify at least one updated.
    CHECK(dst.listPrompts(PromptQuery{}, list));
    int overwritten = 0;
    for (auto& p : list) {
        if (p.title == L"Plain B" && p.category == L"改分类" && p.favorite && p.sourceApp == L"imported" &&
            p.tags == std::vector<std::wstring>({ L"新标签", L"标签C" }) && p.updatedAt == 1700000000000LL && p.createdAt != 1700000000000LL)
            ++overwritten;
    }
    CHECK(overwritten == 1);
    int fresh = 0;
    for (auto& p : list) {
        if (p.title == L"新条目" && p.createdAt == 1700000001000LL && p.updatedAt == 1700000002000LL &&
            p.tags == std::vector<std::wstring>({ L"新标签" })) ++fresh;
    }
    CHECK(fresh == 1);

    // Validation errors - all-or-nothing
    struct Bad { const wchar_t* json; };
    std::vector<Bad> bads = {
        { L"" },
        { L"not json" },
        { L"[]" },
        { L"{\"prompts\":[]}" },
        { L"{\"format\":\"other\",\"version\":1,\"prompts\":[]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":2,\"prompts\":[]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":{}}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[1]}" },
        // first valid, second invalid -> whole batch rolls back
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"缺正文\"}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"  \",\"content\":\"x\"}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"tags\":\"nope\"}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"tags\":[1]}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"favorite\":\"yes\"}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"createdAt\":-1}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"createdAt\":1.5}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\",\"createdAt\":\"123\"}]}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"content\":\"y\"}],\"trailing\":}" },
        { L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"合法新条目\",\"content\":\"ok\"},{\"title\":\"x\",\"title\":\"dup\",\"content\":\"y\"}]}" },
    };
    for (size_t i = 0; i < bads.size(); ++i) {
        std::wstring berr;
        ImportStats bs;
        bool ok = dst.importJson(bads[i].json, ImportConflict::Duplicate, bs, &berr);
        CHECK_MSG(!ok, L"case " + std::to_wstring(i));
        CHECK_MSG(!berr.empty(), L"case " + std::to_wstring(i));
        CHECK_MSG(bs.total == 0 && bs.inserted == 0 && bs.skipped == 0 && bs.updated == 0, L"case " + std::to_wstring(i));
    }
    CHECK(dst.countPrompts(cnt) && cnt == 7); // nothing inserted by bad payloads

    // Import file path variants
    std::wstring expPath = dir + L"导出 目录\\prompts-export.json";
    int expCount = 0;
    CHECK_MSG(src.exportJsonFile(expPath, &expCount, &err), err);
    CHECK(expCount == 3);
    CHECK(pathExists(expPath));
    bool okRead = false;
    std::string bytes = readFileBytes(expPath, okRead);
    CHECK(okRead && bytes.find("\xEF\xBB\xBF") != 0); // no BOM
    CHECK(bytes.find("😀") != std::string::npos);
    src.close();
    // export rejected same as DB
    CHECK(!src.exportJsonFile(srcDb, &expCount, &err));
    CHECK(!src.exportJsonFile(dir, &expCount, &err));
    CHECK(pathExists(srcDb));

    PromptStore dst2;
    CHECK(dst2.open(dir + L"import-file.sqlite3"));
    CHECK_MSG(dst2.importJsonFile(expPath, ImportConflict::Duplicate, stats, &err), err);
    CHECK(stats.total == 3 && stats.inserted == 3);

    // Import file errors
    ImportStats is;
    CHECK(!dst2.importJsonFile(dir + L"不存在.json", ImportConflict::Duplicate, is, &err));
    CHECK(!dst2.importJsonFile(dir, ImportConflict::Duplicate, is, &err));
    std::wstring emptyPath = dir + L"empty.json";
    CHECK(writeFileBytes(emptyPath, ""));
    CHECK(!dst2.importJsonFile(emptyPath, ImportConflict::Duplicate, is, &err));
    std::wstring badUtf8 = dir + L"bad-utf8.json";
    CHECK(writeFileBytes(badUtf8, "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"\xFF\xFE\",\"content\":\"x\"}]}"));
    CHECK(!dst2.importJsonFile(badUtf8, ImportConflict::Duplicate, is, &err));
    std::wstring badEncoding = dir + L"bad-encoding.json";
    CHECK(writeFileBytes(badEncoding, "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"\xC3\x28\",\"content\":\"x\"}]}"));
    CHECK(!dst2.importJsonFile(badEncoding, ImportConflict::Duplicate, is, &err));
    // UTF-8 BOM is tolerated on import.
    std::wstring bomPath = dir + L"bom.json";
    CHECK(writeFileBytes(bomPath, "\xEF\xBB\xBF{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[]}"));
    CHECK_MSG(dst2.importJsonFile(bomPath, ImportConflict::Duplicate, is, &err), err);
    CHECK(is.total == 0);
    // A large whitespace-only file is still invalid JSON (total file size is no longer capped).
    std::wstring bigPath = dir + L"big.json";
    {
        HANDLE h = CreateFileW(bigPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        if (h != INVALID_HANDLE_VALUE) {
            std::string chunk(1 << 20, ' ');
            for (int i = 0; i < 17; ++i) { DWORD w = 0; WriteFile(h, chunk.data(), (DWORD)chunk.size(), &w, nullptr); }
            CloseHandle(h);
        }
        CHECK(!dst2.importJsonFile(bigPath, ImportConflict::Duplicate, is, &err));
        CHECK(!err.empty());
        DeleteFileW(bigPath.c_str());
    }
    // Empty prompts array is valid no-op
    CHECK(dst2.importJson(L"{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[]}", ImportConflict::Duplicate, is, &err));
    CHECK(is.total == 0 && is.inserted == 0);

    // Policy parsing
    ImportConflict pol;
    CHECK(PromptStore::parseConflictPolicy(L" Skip ", pol) && pol == ImportConflict::Skip);
    CHECK(PromptStore::parseConflictPolicy(L"OVERWRITE", pol) && pol == ImportConflict::Overwrite);
    CHECK(PromptStore::parseConflictPolicy(L"duplicate", pol) && pol == ImportConflict::Duplicate);
    CHECK(!PromptStore::parseConflictPolicy(L"replace", pol));
    CHECK(!PromptStore::parseConflictPolicy(L"", pol));
}

void testBackupRestore(const std::wstring& dir)
{
    begin(L"backup_restore_and_rollback");
    std::wstring dbPath = dir + L"backup-src.sqlite3";
    std::wstring bkPath = dir + L"备份目录\\备份 一.sqlite3";
    PromptStore s;
    std::wstring err;
    CHECK_MSG(s.open(dbPath, &err), err);

    Prompt p1 = makePrompt(L"一", L"内容一", L"A", { L"t1" }, true);
    Prompt p2 = makePrompt(L"二", L"内容二", L"B", { L"t2" }, false);
    CHECK_MSG(s.addPrompt(p1, &err), err);
    CHECK_MSG(s.addPrompt(p2, &err), err);

    CHECK_MSG(s.backupToFile(bkPath, &err), err);
    CHECK(pathExists(bkPath));
    CHECK(!pathExists(bkPath + L".tmp-" + std::to_wstring(GetCurrentProcessId())));
    CHECK(!s.backupToFile(dbPath, &err)); // backup onto live db rejected
    CHECK(!s.backupToFile(dir, &err));
    // backup overwrite existing file works
    CHECK_MSG(s.backupToFile(bkPath, &err), err);

    int ver = 0;
    std::wstring verr;
    CHECK_MSG(PromptStore::verifyDatabaseFile(bkPath, true, &ver, &verr), verr);
    CHECK(ver == 2);
    CHECK(!PromptStore::verifyDatabaseFile(dir + L"没有这个文件.sqlite3", true, &ver, &verr));
    CHECK(!PromptStore::verifyDatabaseFile(dir, true, &ver, &verr));

    // Open backup as a normal store
    {
        PromptStore bs;
        CHECK_MSG(bs.open(bkPath, &err), err);
        int64_t n = 0;
        CHECK(bs.countPrompts(n) && n == 2);
    }

    // Mutate live: add two more, update p1
    Prompt p3 = makePrompt(L"三", L"内容三", L"C", {}, false);
    Prompt p4 = makePrompt(L"四", L"内容四", L"D", {}, false);
    CHECK_MSG(s.addPrompt(p3, &err), err);
    CHECK_MSG(s.addPrompt(p4, &err), err);
    p1.title = L"一改";
    CHECK_MSG(s.updatePrompt(p1, &err), err);
    int64_t nowCount = 0;
    CHECK(s.countPrompts(nowCount) && nowCount == 4);

    // Restore backup -> back to 2 prompts, original title
    RestoreResult rr;
    CHECK_MSG(s.restoreFromFile(bkPath, &rr, &err), err);
    CHECK(rr.ok);
    CHECK(rr.promptsAfter == 2);
    CHECK(rr.rollbackPath.find(L".rollback-") != std::wstring::npos);
    CHECK(pathExists(rr.rollbackPath));
    int64_t cnt = 0;
    CHECK(s.countPrompts(cnt) && cnt == 2);
    Prompt got;
    CHECK_MSG(s.getPrompt(p1.id, got, &err), err);
    CHECK(got.title == L"一");
    CHECK(!s.getPrompt(p3.id, got));
    // Live DB still writable after restore
    Prompt p5 = makePrompt(L"五", L"内容五", L"E", { L"t5" }, true);
    CHECK_MSG(s.addPrompt(p5, &err), err);
    CHECK(s.countPrompts(cnt) && cnt == 3);

    // Rollback copy holds the pre-restore (4 prompts) state
    {
        PromptStore rb;
        CHECK_MSG(rb.open(rr.rollbackPath, &err), err);
        int64_t rbCnt = 0;
        CHECK(rb.countPrompts(rbCnt) && rbCnt == 4);
        Prompt gp;
        CHECK_MSG(rb.getPrompt(p1.id, gp, &err), err);
        CHECK(gp.title == L"一改");
    }

    // Restore backups created from bad files must fail and leave live intact
    std::wstring junk = dir + L"junk.sqlite3";
    CHECK(writeFileBytes(junk, std::string(4096, 'A')));
    RestoreResult rr2;
    int64_t before = 0;
    CHECK(s.countPrompts(before));
    CHECK(!s.restoreFromFile(junk, &rr2, &err));
    CHECK(!rr2.ok);
    CHECK_MSG(!err.empty(), err);
    int64_t after = 0;
    CHECK(s.countPrompts(after) && after == before);

    std::wstring missing = dir + L"nope.sqlite3";
    CHECK(!s.restoreFromFile(missing, &rr2, &err));
    CHECK(!s.restoreFromFile(dbPath, &rr2, &err)); // self
    CHECK(!s.restoreFromFile(dir, &rr2, &err));    // directory
    CHECK(s.countPrompts(after) && after == before);

    // A structurally broken SQLite file: valid DB without prompt tables
    std::wstring otherDb = dir + L"other-schema.sqlite3";
    {
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(w2u(otherDb).c_str(), &raw) == SQLITE_OK);
        sqlite3_exec(raw, "CREATE TABLE foo(x); PRAGMA user_version=2;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
    }
    CHECK(!s.restoreFromFile(otherDb, &rr2, &err));
    CHECK(s.countPrompts(after) && after == before);

    // A future schema version must be rejected, not overwritten
    std::wstring futureDb = dir + L"future.sqlite3";
    {
        sqlite3* raw = nullptr;
        sqlite3_open(w2u(futureDb).c_str(), &raw);
        sqlite3_exec(raw, "CREATE TABLE prompts(id INTEGER PRIMARY KEY); PRAGMA user_version=99;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
    }
    CHECK(!s.restoreFromFile(futureDb, &rr2, &err));
    CHECK(err.find(L"高于") != std::wstring::npos);
    CHECK(s.countPrompts(after) && after == before);

    // Restore from a v1 database -> migrates to v2 and adds source_app
    std::wstring v1Path = dir + L"legacy-v1.sqlite3";
    CHECK(createV1Db(v1Path, { { L"旧标题1", L"旧内容1" }, { L"旧标题2", L"旧内容2" } }));
    // verifyDatabaseFile accepts v1 (schema check without source_app)
    int v1ver = 0;
    std::wstring v1err;
    CHECK_MSG(PromptStore::verifyDatabaseFile(v1Path, true, &v1ver, &v1err), v1err);
    CHECK(v1ver == 1);
    RestoreResult rr3;
    CHECK_MSG(s.restoreFromFile(v1Path, &rr3, &err), err);
    CHECK(rr3.ok && rr3.promptsAfter == 2);
    CHECK(pathExists(rr3.rollbackPath));
    std::vector<Prompt> list;
    CHECK(s.listPrompts(PromptQuery{}, list));
    CHECK(list.size() == 2);
    CHECK(list[1].title == L"旧标题1" && list[1].content == L"旧内容1");
    CHECK(list[1].sourceApp.empty() && list[1].category == L"旧分类");
    CHECK(PromptStore::verifyDatabaseFile(dbPath, true, &ver, &verr) && ver == 2);

    // Restoring a file into a *fresh* store with no pre-existing file contents
    std::wstring freshDb = dir + L"fresh-restore.sqlite3";
    PromptStore fresh;
    CHECK(fresh.open(freshDb));
    RestoreResult rr4;
    CHECK_MSG(fresh.restoreFromFile(v1Path, &rr4, &err), err);
    CHECK(rr4.promptsAfter == 2 && pathExists(rr4.rollbackPath));
    CHECK(fresh.countPrompts(cnt) && cnt == 2);
}

void testReliabilityRegressions(const std::wstring& dir)
{
    begin(L"quoted_tag_editor_and_unicode_preview");
    std::vector<std::wstring> special = {L"a,b", L"中文，标签", L"a;b", L"甲；乙", L"甲、乙", L"a\"b", L"normal", L"a\\b"};
    auto ordered = special;
    std::sort(ordered.begin(), ordered.end(), [](const std::wstring& a, const std::wstring& b) { return toLowerAscii(a) < toLowerAscii(b); });
    CHECK(splitTags(joinTags(special)) == special);
    CHECK(splitTags(L"alpha,beta；gamma") == std::vector<std::wstring>({L"alpha",L"beta",L"gamma"}));
    CHECK(splitTags(L"a\"b,c") == std::vector<std::wstring>({L"a\"b",L"c"}));
    CHECK(splitTags(L"\"a,b\", \"a\"\"b\"") == std::vector<std::wstring>({L"a,b",L"a\"b"}));
    {
        PromptStore store;
        CHECK(store.open(dir + L"preview.sqlite3"));
        Prompt p = makePrompt(L"preview", std::wstring(179, L'中') + L"😀" + L"needle-hidden-tail", L"", special, false);
        CHECK(store.addPrompt(p));
        PromptQuery q; q.previewOnly = true; q.search = L"needle-hidden-tail";
        std::vector<Prompt> rows;
        CHECK(store.listPrompts(q, rows));
        CHECK(rows.size() == 1 && rows[0].content == std::wstring(179, L'中') + L"😀");
        CHECK(rows.size() == 1 && rows[0].tags.size() == special.size());
        Prompt full;
        CHECK(store.getPrompt(p.id, full) && full.content == p.content);
        full.tags = splitTags(joinTags(full.tags)); full.favorite = true;
        CHECK(store.updatePrompt(full));
        CHECK(store.getPrompt(p.id, full) && full.tags == ordered);
        q.previewOnly = false;
        CHECK(store.listPrompts(q, rows) && rows.size() == 1 && rows[0].content == p.content);
    }

    begin(L"streaming_export_over_16MiB_and_atomic_import");
    const std::wstring largeDb = dir + L"large-src.sqlite3", largeJson = dir + L"large.json";
    {
        PromptStore source, target;
        CHECK(source.open(largeDb));
        for (int i = 0; i < 6; ++i) {
            Prompt p = makePrompt(L"大文本" + std::to_wstring(i), std::wstring(990000, L'汉'), L"分类", special, false);
            CHECK(source.addPrompt(p));
        }
        int count = 0; std::wstring err;
        CHECK_MSG(source.exportJsonFile(largeJson, &count, &err), err);
        CHECK(count == 6);
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        CHECK(GetFileAttributesExW(largeJson.c_str(), GetFileExInfoStandard, &attrs) != FALSE);
        CHECK(attrs.nFileSizeHigh || attrs.nFileSizeLow > kMaxImportBytes);
        emit(L"large export bytes=" + std::to_wstring(attrs.nFileSizeLow) + L"\n");
        CHECK(target.open(dir + L"large-dst.sqlite3"));
        ImportStats stats;
        CHECK_MSG(target.importJsonFile(largeJson, ImportConflict::Duplicate, stats, &err), err);
        CHECK(stats.total == 6 && stats.inserted == 6);
        for (int64_t id = 1; id <= 6; ++id) {
            Prompt p;
            CHECK(target.getPrompt(id, p));
            CHECK(p.content == std::wstring(990000, L'汉') && p.tags == ordered);
        }
        // A valid batch followed by garbage must roll back every inserted row.
        HANDLE append = CreateFileW(largeJson.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(append != INVALID_HANDLE_VALUE);
        if (append != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(append, "x", 1, &n, nullptr); CloseHandle(append); }
        CHECK(!target.importJsonFile(largeJson, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"多余内容") != std::wstring::npos);
        int64_t after = 0;
        CHECK(target.countPrompts(after) && after == 6 && stats.total == 0);
        CHECK(source.exportJsonFile(largeJson));
        // Failure to replace an existing export leaves that export byte-for-byte intact.
        const std::wstring blocked = dir + L"blocked-export.json";
        CHECK(writeFileBytes(blocked, "old-export"));
        HANDLE held = CreateFileW(blocked.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        CHECK(!source.exportJsonFile(blocked, &count, &err));
        if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
        bool read = false;
        CHECK(readFileBytes(blocked, read) == "old-export" && read);
        const std::wstring invalid = dir + L"late-invalid.json";
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"导入文件不存在") != std::wstring::npos);
        CHECK(writeFileBytes(invalid, "[] trailing"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"多余内容") != std::wstring::npos);
        CHECK(writeFileBytes(invalid, "{bad json"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"不是有效的 JSON") != std::wstring::npos);
        CHECK(writeFileBytes(invalid, "[]"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"格式错误") != std::wstring::npos);
        CHECK(target.countPrompts(after) && after == 6 && stats.total == 0);
        CHECK(writeFileBytes(invalid, "{\"prompts\":[{\"title\":\"x\",\"content\":\"y\"}],\"format\":\"wrong\",\"version\":1}"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(target.countPrompts(after) && after == 6);
        // Values have their own size cap even though total documents may be larger.
        CHECK(writeFileBytes(invalid, "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[{\"title\":\"x\",\"content\":\"" + std::string(kMaxImportBytes + 1, 'a') + "\"}]}"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"过大") != std::wstring::npos);
        CHECK(target.countPrompts(after) && after == 6);
        CHECK(writeFileBytes(invalid, "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[],\"extra\":[" + std::string(20000, ' ') + "0" + std::string(20000, ' ') + "]}"));
        CHECK(target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        std::string complex = "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"prompts\":[],\"extra\":[0";
        for (int n = 0; n < 5000; ++n) complex += ",0";
        CHECK(writeFileBytes(invalid, complex + "]}"));
        CHECK(!target.importJsonFile(invalid, ImportConflict::Duplicate, stats, &err));
        CHECK(err.find(L"复杂") != std::wstring::npos);
        CHECK(target.countPrompts(after) && after == 6);
        // Lock/busy errors preserve all existing data and zero the result counters.
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(w2u(largeDb).c_str(), &raw) == SQLITE_OK);
        CHECK(sqlite3_exec(raw, "BEGIN EXCLUSIVE;", nullptr, nullptr, nullptr) == SQLITE_OK);
        source.setBusyTimeoutMs(20);
        CHECK(!source.importJsonFile(largeJson, ImportConflict::Duplicate, stats, &err));
        CHECK(stats.total == 0);
        sqlite3_exec(raw, "ROLLBACK;", nullptr, nullptr, nullptr); sqlite3_close(raw);
        CHECK(source.countPrompts(after) && after == 6);
    }

    begin(L"closed_database_restore_corruption_and_concurrency");
    const std::wstring healthy = dir + L"healthy.sqlite3", damaged = dir + L"damaged.sqlite3";
    {
        PromptStore source; CHECK(source.open(healthy));
        Prompt p = makePrompt(L"健康", L"备份内容", L"分类", {L"标签"}, true);
        CHECK(source.addPrompt(p));
    }
    std::wstring err; RestoreResult rr;
    const std::string broken(8192, 'Z');
    CHECK(writeFileBytes(damaged, broken));
    CHECK_MSG(PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err), err);
    CHECK(rr.ok && rr.promptsAfter == 1 && !rr.rollbackPath.empty());
    bool read = false;
    CHECK(readFileBytes(rr.rollbackPath, read) == broken && read);
    {
        PromptStore opened; CHECK_MSG(opened.open(damaged, &err), err);
        Prompt p; CHECK_MSG(opened.getPrompt(1, p, &err) && p.content == L"备份内容", err);
        CHECK(!PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err));
        CHECK(!rr.ok && !err.empty());
    }
    CHECK_MSG(PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err), err);
    CHECK(pathExists(rr.rollbackPath));
    // A non-cooperating SQLite connection also prevents replacement.
    sqlite3* raw = nullptr;
    CHECK(sqlite3_open(w2u(damaged).c_str(), &raw) == SQLITE_OK);
    CHECK(!PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err));
    sqlite3_close(raw);
    const std::wstring absent = dir + L"restored-new.sqlite3";
    CHECK_MSG(PromptStore::restoreDatabaseFile(absent, healthy, &rr, &err), err);
    CHECK(rr.ok && rr.rollbackPath.empty());
    CHECK(SetFileAttributesW(damaged.c_str(), FILE_ATTRIBUTE_READONLY));
    CHECK(!PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err));
    CHECK(SetFileAttributesW(damaged.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK(writeFileBytes(damaged, broken));
    CHECK(writeFileBytes(damaged + L"-journal", "old-journal"));
    CHECK_MSG(PromptStore::restoreDatabaseFile(damaged, healthy, &rr, &err), err);
    CHECK(readFileBytes(rr.rollbackPath, read) == broken && read);
    CHECK(readFileBytes(rr.rollbackPath + L"-journal", read) == "old-journal" && read);
    CHECK(!pathExists(damaged + L"-journal"));
    const std::wstring legacy = dir + L"restore-legacy-v1.sqlite3";
    CHECK(createV1Db(legacy, {{L"旧标题",L"旧正文"}}));
    CHECK_MSG(PromptStore::restoreDatabaseFile(damaged, legacy, &rr, &err), err);
    int version = 0;
    CHECK(PromptStore::verifyDatabaseFile(damaged, true, &version, &err) && version == 2);
    CHECK(PromptStore::verifyDatabaseFile(legacy, true, &version, &err) && version == 1);

    begin(L"schema_constraints_must_match_before_restore");
    const std::string canonical =
        "CREATE TABLE prompts(id INTEGER PRIMARY KEY AUTOINCREMENT,title TEXT NOT NULL,content TEXT NOT NULL,category TEXT NOT NULL DEFAULT '',favorite INTEGER NOT NULL DEFAULT 0 CHECK(favorite IN (0,1)),created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,source_app TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE tags(id INTEGER PRIMARY KEY AUTOINCREMENT,name TEXT NOT NULL UNIQUE COLLATE NOCASE);"
        "CREATE TABLE prompt_tags(prompt_id INTEGER NOT NULL REFERENCES prompts(id) ON DELETE CASCADE,tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE,PRIMARY KEY(prompt_id,tag_id));PRAGMA user_version=2;";
    const std::vector<std::pair<std::string,std::string>> changes = {
        {"id INTEGER PRIMARY KEY AUTOINCREMENT,title", "id INTEGER,title"},
        {"content TEXT NOT NULL", "content TEXT"},
        {"UNIQUE COLLATE NOCASE", "UNIQUE COLLATE BINARY"},
        {"UNIQUE COLLATE NOCASE", "COLLATE NOCASE"},
        {"REFERENCES prompts(id) ON DELETE CASCADE", ""},
        {"REFERENCES tags(id) ON DELETE CASCADE", "REFERENCES tags(id) ON DELETE RESTRICT"},
        {"CHECK(favorite IN (0,1))", ""},
        {"PRIMARY KEY(prompt_id,tag_id)", "PRIMARY KEY(tag_id,prompt_id)"},
        {"content TEXT NOT NULL", "content INTEGER NOT NULL"}
    };
    int variant = 0;
    for (const auto& change : changes) {
        std::string sql = canonical;
        sql.replace(sql.find(change.first), change.first.size(), change.second);
        std::wstring path = dir + L"bad-schema-" + std::to_wstring(++variant) + L".sqlite3";
        sqlite3* db = nullptr;
        CHECK(sqlite3_open(w2u(path).c_str(), &db) == SQLITE_OK);
        CHECK(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(db);
        CHECK(!PromptStore::verifyDatabaseFile(path, true, nullptr, &err));
        CHECK(!PromptStore::restoreDatabaseFile(damaged, path, &rr, &err));
        PromptStore intact; CHECK(intact.open(damaged));
        Prompt p; CHECK_MSG(intact.getPrompt(1, p, &err) && p.content == L"旧正文", err + L" length=" + std::to_wstring(p.content.size()));
    }
    const std::wstring triggered = dir + L"triggered.sqlite3";
    CHECK(sqlite3_open(w2u(triggered).c_str(), &raw) == SQLITE_OK);
    CHECK(sqlite3_exec(raw, (canonical + "CREATE TRIGGER dangerous AFTER INSERT ON prompts BEGIN DELETE FROM prompts; END;").c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    CHECK(!PromptStore::verifyDatabaseFile(triggered, true, nullptr, &err));
}

void testMigrationAndErrors(const std::wstring& dir)
{
    begin(L"migration_v1_to_v2_and_error_paths");
    std::wstring v1Path = dir + L"migrate.sqlite3";
    CHECK(createV1Db(v1Path, { { L"迁移一", L"正文一" } }));

    // Opening v1 through normal open() must auto-migrate
    {
        PromptStore s;
        std::wstring err;
        CHECK_MSG(s.open(v1Path, &err), err);
        Prompt p = makePrompt(L"新增", L"新正文", L"分类", { L"标签" }, true, L"app-x");
        CHECK_MSG(s.addPrompt(p, &err), err);
        Prompt got;
        CHECK_MSG(s.getPrompt(p.id, got, &err), err);
        CHECK(got.sourceApp == L"app-x");
    }
    {
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(w2u(v1Path).c_str(), &raw) == SQLITE_OK);
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(raw, "PRAGMA user_version;", -1, &st, nullptr);
        CHECK(st && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2);
        sqlite3_finalize(st);
        st = nullptr;
        // idempotent reopen
        sqlite3_prepare_v2(raw, "SELECT count(*) FROM pragma_table_info('prompts') WHERE name='source_app';", -1, &st, nullptr);
        CHECK(st && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 1);
        sqlite3_finalize(st);
        sqlite3_close(raw);
    }
    {
        PromptStore s;
        CHECK(s.open(v1Path));
        std::vector<Prompt> list;
        CHECK(s.listPrompts(PromptQuery{}, list));
        CHECK(list.size() == 2);
        Prompt legacy;
        bool foundLegacy = false;
        for (auto& p : list) if (p.title == L"迁移一") { legacy = p; foundLegacy = true; }
        CHECK(foundLegacy && legacy.content == L"正文一" && legacy.category == L"旧分类" && legacy.sourceApp.empty());
    }

    // Error: unknown non-empty DB with user_version 0
    std::wstring weird = dir + L"weird.sqlite3";
    {
        sqlite3* raw = nullptr;
        sqlite3_open(w2u(weird).c_str(), &raw);
        sqlite3_exec(raw, "CREATE TABLE foo(x);", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
    }
    {
        PromptStore s;
        std::wstring err;
        CHECK(!s.open(weird, &err));
        CHECK(!err.empty());
        CHECK(!s.isOpen());
        CHECK_MSG(err.find(L"user_version") != std::wstring::npos, err);
    }

    // Error: future version
    std::wstring future = dir + L"future.sqlite3";
    {
        sqlite3* raw = nullptr;
        sqlite3_open(w2u(future).c_str(), &raw);
        sqlite3_exec(raw, "CREATE TABLE prompts(x); PRAGMA user_version=7;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
    }
    {
        PromptStore s;
        std::wstring err;
        CHECK(!s.open(future, &err));
        CHECK(err.find(L"高于") != std::wstring::npos);
    }

    // Error: corrupt database file
    std::wstring corrupt = dir + L"corrupt.sqlite3";
    CHECK(writeFileBytes(corrupt, std::string(8192, 'Z')));
    {
        PromptStore s;
        std::wstring err;
        CHECK(!s.open(corrupt, &err));
        CHECK(!err.empty());
    }
    {
        int ver = 0;
        std::wstring err;
        CHECK(!PromptStore::verifyDatabaseFile(corrupt, true, &ver, &err));
        CHECK(!err.empty());
    }

    // Error: path is a directory / parent is a file
    {
        PromptStore s;
        std::wstring err;
        CHECK(!s.open(dir, &err));
        CHECK(!err.empty());
    }
    {
        std::wstring fileAsDir = dir + L"not-a-dir";
        CHECK(writeFileBytes(fileAsDir, "x"));
        PromptStore s;
        std::wstring err;
        CHECK(!s.open(fileAsDir + L"\\db.sqlite3", &err));
        CHECK(!err.empty());
    }

    // Operations without an open DB fail gracefully
    {
        PromptStore s;
        // open a DB then close, then call operations
        CHECK(s.open(dir + L"closed.sqlite3"));
        s.close();
        std::wstring err;
        Prompt p = makePrompt(L"t", L"c", L"", {}, false);
        CHECK(!s.addPrompt(p, &err));
        Prompt got;
        CHECK(!s.getPrompt(1, got, &err));
        CHECK(!s.deletePrompt(1, &err));
        CHECK(!s.setFavorite(1, true, &err));
        CHECK(!s.updatePrompt(p, &err));
        std::vector<Prompt> list;
        CHECK(!s.listPrompts(PromptQuery{}, list, &err));
        PromptCounts c;
        CHECK(!s.listCounts(c, &err));
        std::wstring j;
        CHECK(!s.exportJson(j, &err));
        ImportStats is;
        CHECK(!s.importJson(L"{}", ImportConflict::Skip, is, &err));
        CHECK(!s.backupToFile(dir + L"x.sqlite3", &err));
        RestoreResult rr;
        CHECK(!s.restoreFromFile(dir + L"x.sqlite3", &rr, &err));
    }

    // Locked database honours busy timeout and reports a clear error
    {
        std::wstring lockPath = dir + L"locked.sqlite3";
        PromptStore s;
        CHECK(s.open(lockPath));
        Prompt first = makePrompt(L"占位", L"内容", L"", {}, false);
        CHECK(s.addPrompt(first));
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(w2u(lockPath).c_str(), &raw) == SQLITE_OK);
        CHECK(sqlite3_exec(raw, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr) == SQLITE_OK);
        s.setBusyTimeoutMs(150);
        CHECK(s.busyTimeoutMs() == 150);
        std::wstring err;
        Prompt blocked = makePrompt(L"被阻塞", L"内容", L"", {}, false);
        auto t0 = GetTickCount64();
        bool ok = s.addPrompt(blocked, &err);
        auto elapsed = GetTickCount64() - t0;
        CHECK(!ok);
        CHECK_MSG(elapsed >= 120, L"elapsed=" + std::to_wstring(elapsed));
        CHECK_MSG(!err.empty(), err);
        CHECK(s.isOpen());
        CHECK(sqlite3_exec(raw, "ROLLBACK;", nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
        // After unlock, writes succeed again on the same connection
        Prompt unlocked = makePrompt(L"解锁后", L"内容", L"", {}, false);
        CHECK_MSG(s.addPrompt(unlocked, &err), err);
        CHECK(unlocked.id > 0);
    }

    // defaultDbPath shape (does not create or open the real profile DB)
    {
        std::wstring def = defaultDbPath();
        CHECK(def.find(L"TaskBarPlusPlus") != std::wstring::npos);
        CHECK(def.size() >= 15 && def.compare(def.size() - 15, 15, L"prompts.sqlite3") == 0);
    }
}

} // namespace

int main(int argc, char** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    std::wstring dir;
    bool keep = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--keep") keep = true;
        else if (a == "--dir" && i + 1 < argc) { std::string d = argv[++i]; dir = utf8ToWide(d); }
        else { std::string usage = "usage: PromptStoreTests [--dir <empty dir>] [--keep]\n"; DWORD w; WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), usage.data(), (DWORD)usage.size(), &w, nullptr); return 2; }
    }
    bool createdDir = false;
    if (dir.empty()) {
        wchar_t temp[MAX_PATH];
        DWORD n = GetTempPathW(MAX_PATH, temp);
        std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(temp, n) : L".";
        dir = base + L"tbpp prompt 测试 " + std::to_wstring(GetCurrentProcessId());
        createdDir = true;
        if (!CreateDirectoryW(dir.c_str(), nullptr)) {
            emit(L"cannot create test dir: " + dir + L"\n");
            return 2;
        }
    } else {
        std::wstring we = dir;
        while (!we.empty() && (we.back() == L'\\' || we.back() == L'/')) we.pop_back();
        dir = we;
        if (!isDirectoryPath(dir)) {
            emit(L"test dir must be an existing directory: " + dir + L"\n");
            return 2;
        }
    }
    emit(L"test dir: " + dir + L"\n");

    const std::wstring files = dir + L"\\";
    testOpenAndSchema(files);
    testCrudAndValidation(files);
    testListingAndSearch(files);
    testExportImport(files);
    testBackupRestore(files);
    testMigrationAndErrors(files);
    testReliabilityRegressions(files);

    std::wstring summary = L"RESULT pass=" + std::to_wstring(g_pass) + L" fail=" + std::to_wstring(g_fail) + L"\n";
    emit(summary);
    if (createdDir && !keep) removeTree(dir);
    return g_fail == 0 ? 0 : 1;
}
