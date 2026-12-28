// PromptStore.cpp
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
#include <shlobj.h>
#include <winsqlite/winsqlite3.h>

#include <algorithm>
#include <cstdio>
#include <unordered_map>
#include <set>
#include <functional>

namespace tbpp {

// ============================================================================
// Path helpers
// ============================================================================

std::wstring fullPathOf(const std::wstring& path)
{
    if (path.empty()) return std::wstring();
    DWORD need = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (need == 0) return path;
    std::wstring out(need, L'\0');
    DWORD got = GetFullPathNameW(path.c_str(), need, &out[0], nullptr);
    if (got == 0 || got >= need) return path;
    out.resize(got);
    return out;
}

static bool samePath(const std::wstring& a, const std::wstring& b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool pathExists(const std::wstring& path)
{
    if (path.empty()) return false;
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool isDirectoryPath(const std::wstring& path)
{
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static std::wstring parentDirOf(const std::wstring& fullPath)
{
    size_t pos = fullPath.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return std::wstring();
    if (pos == 2 && fullPath.size() > 2 && fullPath[1] == L':') return fullPath.substr(0, 3); // "D:\"
    return fullPath.substr(0, pos);
}

bool ensureParentDir(const std::wstring& filePath, std::wstring* err)
{
    std::wstring full = fullPathOf(filePath);
    std::wstring dir = parentDirOf(full);
    if (dir.empty()) {
        if (err) *err = L"路径无效";
        return false;
    }
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        if (attr & FILE_ATTRIBUTE_DIRECTORY) return true;
        if (err) *err = L"父路径已存在但不是目录：" + dir;
        return false;
    }
    int rc = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS) {
        if (isDirectoryPath(dir)) return true;
    }
    if (err) {
        wchar_t buf[64];
        swprintf_s(buf, L"无法创建目录（错误 %d）：", rc);
        *err = std::wstring(buf) + dir;
    }
    return false;
}

std::wstring defaultDbPath()
{
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
        std::wstring base = p;
        CoTaskMemFree(p);
        return base + L"\\TaskBarPlusPlus\\prompts.sqlite3";
    }
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, 1024);
    if (n > 0 && n < 1024) {
        std::wstring base(buf, n);
        return base + L"\\TaskBarPlusPlus\\prompts.sqlite3";
    }
    wchar_t exe[MAX_PATH];
    DWORD m = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (m > 0 && m < MAX_PATH) {
        std::wstring dir(exe, m);
        size_t pos = dir.find_last_of(L"\\/");
        if (pos != std::wstring::npos) dir.resize(pos);
        return dir + L"\\prompts.sqlite3";
    }
    return L"prompts.sqlite3";
}

// ============================================================================
// SQLite helpers
// ============================================================================

namespace {

class FileHandle {
public:
    HANDLE h = INVALID_HANDLE_VALUE;
    FileHandle() = default;
    explicit FileHandle(HANDLE value) : h(value) {}
    ~FileHandle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
};

bool replaceProtectedFile(const std::wstring& source, const std::wstring& target)
{
    // Win11 supports POSIX replacement: the old target can remain open with
    // FILE_SHARE_DELETE while the new file atomically acquires its name. Ordinary
    // MoveFileEx rejects that protected-open target, forcing an unsafe close gap.
    FileHandle stage(CreateFileW(source.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (stage.h == INVALID_HANDLE_VALUE) return false;
    const size_t bytes = offsetof(FILE_RENAME_INFO, FileName) + (target.size() + 1) * sizeof(wchar_t);
    std::vector<BYTE> storage(bytes, 0);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
    rename->Flags = 0x1 | 0x2; // REPLACE_IF_EXISTS | POSIX_SEMANTICS
    rename->FileNameLength = static_cast<DWORD>(target.size() * sizeof(wchar_t));
    memcpy(rename->FileName, target.data(), rename->FileNameLength);
    return SetFileInformationByHandle(stage.h, FileRenameInfoEx, rename, static_cast<DWORD>(bytes)) != FALSE;
}

HANDLE databaseLease(const std::wstring& path, bool exclusive)
{
    // Keep this sidecar permanently: deleting a lock file introduces inode/name races.
    return CreateFileW((path + L".tbpp-lock").c_str(),
        exclusive ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
        exclusive ? 0 : FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

class Stmt {
public:
    Stmt() = default;
    ~Stmt() { reset(); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    bool prepare(sqlite3* db, const char* sql)
    {
        reset();
        return sqlite3_prepare_v2(db, sql, -1, &s_, nullptr) == SQLITE_OK;
    }
    void reset()
    {
        if (s_) {
            sqlite3_finalize(s_);
            s_ = nullptr;
        }
    }
    sqlite3_stmt* get() const { return s_; }

private:
    sqlite3_stmt* s_ = nullptr;
};

std::wstring colText(sqlite3_stmt* st, int col)
{
    const void* p = sqlite3_column_text16(st, col);
    int bytes = sqlite3_column_bytes16(st, col);
    if (!p || bytes <= 0) return std::wstring();
    return std::wstring(reinterpret_cast<const wchar_t*>(p), static_cast<size_t>(bytes) / sizeof(wchar_t));
}

void bindText(sqlite3_stmt* st, int idx, const std::wstring& s)
{
    sqlite3_bind_text16(st, idx, s.empty() ? L"" : s.c_str(),
                        static_cast<int>(s.size() * sizeof(wchar_t)), SQLITE_TRANSIENT);
}

std::wstring sqliteMessageOf(sqlite3* db)
{
    if (!db) return L"未知错误";
    const char* m = sqlite3_errmsg(db);
    return m ? utf8ToWide(std::string(m)) : L"未知错误";
}

const char* kSelectPromptCols =
    "SELECT p.id, p.title, p.content, p.category, p.favorite, p.source_app, p.created_at, p.updated_at FROM prompts p ";

void fillPromptFromRow(sqlite3_stmt* st, Prompt& p)
{
    p.id = sqlite3_column_int64(st, 0);
    p.title = colText(st, 1);
    p.content = colText(st, 2);
    p.category = colText(st, 3);
    p.favorite = sqlite3_column_int(st, 4) != 0;
    p.sourceApp = colText(st, 5);
    p.createdAt = sqlite3_column_int64(st, 6);
    p.updatedAt = sqlite3_column_int64(st, 7);
}

bool loadTagMap(sqlite3* db, std::unordered_map<int64_t, std::vector<std::wstring>>& map)
{
    Stmt st;
    if (!st.prepare(db, "SELECT pt.prompt_id, t.name FROM prompt_tags pt JOIN tags t ON t.id = pt.tag_id ORDER BY pt.prompt_id, t.name COLLATE NOCASE, t.name;"))
        return false;
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        int64_t pid = sqlite3_column_int64(st.get(), 0);
        map[pid].push_back(colText(st.get(), 1));
    }
    return rc == SQLITE_DONE;
}

bool readPragmaInt(sqlite3* db, const char* sql, int& out)
{
    Stmt st;
    if (!st.prepare(db, sql)) return false;
    if (sqlite3_step(st.get()) != SQLITE_ROW) return false;
    out = sqlite3_column_int(st.get(), 0);
    return true;
}

bool tableExists(sqlite3* db, const wchar_t* name, bool& exists)
{
    Stmt st;
    if (!st.prepare(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name = ?1;")) return false;
    bindText(st.get(), 1, name);
    if (sqlite3_step(st.get()) != SQLITE_ROW) return false;
    exists = sqlite3_column_int(st.get(), 0) > 0;
    return true;
}

bool tableHasColumns(sqlite3* db, const char* table, const std::vector<std::wstring>& required, std::wstring& missing)
{
    std::string sql = std::string("PRAGMA table_info(") + table + ");";
    Stmt st;
    if (!st.prepare(db, sql.c_str())) {
        missing = L"无法读取表结构";
        return false;
    }
    std::vector<std::wstring> cols;
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        cols.push_back(toLowerAscii(colText(st.get(), 1)));
    }
    if (rc != SQLITE_DONE) {
        missing = L"无法读取表结构";
        return false;
    }
    for (const auto& r : required) {
        bool found = false;
        for (const auto& c : cols) {
            if (c == r) { found = true; break; }
        }
        if (!found) {
            if (!missing.empty()) missing += L"、";
            missing += utf8ToWide(table);
            missing += L".";
            missing += r;
        }
    }
    return missing.empty();
}

// Validate the constraints used by CRUD, not merely a compatible set of names.
bool checkColumns(sqlite3* db, const char* table,
                  const std::vector<std::pair<std::wstring, int>>& columns,
                  std::wstring& detail)
{
    Stmt st;
    std::string sql = std::string("PRAGMA table_info(") + table + ");";
    if (!st.prepare(db, sql.c_str())) return false;
    std::set<std::wstring> found;
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        const std::wstring name = toLowerAscii(colText(st.get(), 1));
        for (const auto& col : columns) {
            if (name != col.first) continue;
            found.insert(name);
            bool integer = name == L"id" || name == L"favorite" || name == L"created_at" ||
                name == L"updated_at" || name == L"prompt_id" || name == L"tag_id";
            if (toLowerAscii(colText(st.get(), 2)) != (integer ? L"integer" : L"text") ||
                sqlite3_column_int(st.get(), 5) != col.second ||
                (name != L"id" && sqlite3_column_int(st.get(), 3) != 1)) {
                detail = utf8ToWide(table) + L"." + name + L" 的类型、主键或非空约束不匹配";
                return false;
            }
        }
    }
    if (rc != SQLITE_DONE || found.size() != columns.size()) {
        detail = utf8ToWide(table) + L" 缺少必需列";
        return false;
    }
    return true;
}

bool checkTagUniqueness(sqlite3* db, std::wstring& detail)
{
    Stmt indexes;
    if (!indexes.prepare(db, "PRAGMA index_list(tags);")) return false;
    int rc;
    while ((rc = sqlite3_step(indexes.get())) == SQLITE_ROW) {
        if (!sqlite3_column_int(indexes.get(), 2) || sqlite3_column_int(indexes.get(), 4)) continue;
        std::wstring name = colText(indexes.get(), 1), quoted;
        for (wchar_t c : name) { quoted += c; if (c == L'"') quoted += c; }
        Stmt cols;
        std::string sql = wideToUtf8(L"PRAGMA index_xinfo(\"" + quoted + L"\");");
        if (!cols.prepare(db, sql.c_str())) continue;
        int keyCount = 0; bool correct = true; int cr;
        while ((cr = sqlite3_step(cols.get())) == SQLITE_ROW) {
            if (!sqlite3_column_int(cols.get(), 5)) continue;
            ++keyCount;
            if (toLowerAscii(colText(cols.get(), 2)) != L"name" ||
                toLowerAscii(colText(cols.get(), 4)) != L"nocase") correct = false;
        }
        if (cr == SQLITE_DONE && correct && keyCount == 1) return true;
    }
    detail = L"tags.name 缺少 NOCASE 唯一约束";
    return false;
}

bool checkRelationsAndChecks(sqlite3* db, std::wstring& detail)
{
    Stmt st;
    if (!st.prepare(db, "PRAGMA foreign_key_list(prompt_tags);")) return false;
    bool prompt = false, tag = false; int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        if (toLowerAscii(colText(st.get(), 4)) != L"id" ||
            toLowerAscii(colText(st.get(), 6)) != L"cascade") continue;
        if (toLowerAscii(colText(st.get(), 2)) == L"prompts" &&
            toLowerAscii(colText(st.get(), 3)) == L"prompt_id") prompt = true;
        if (toLowerAscii(colText(st.get(), 2)) == L"tags" &&
            toLowerAscii(colText(st.get(), 3)) == L"tag_id") tag = true;
    }
    if (rc != SQLITE_DONE || !prompt || !tag) { detail = L"prompt_tags 外键/级联删除约束不匹配"; return false; }
    Stmt sql;
    if (!sql.prepare(db, "SELECT name,sql FROM sqlite_master WHERE type='table' AND name IN ('prompts','tags');")) return false;
    while ((rc = sqlite3_step(sql.get())) == SQLITE_ROW) {
        std::wstring text;
        for (wchar_t c : toLowerAscii(colText(sql.get(), 1)))
            if (!isSpaceChar(c) && c != L'"' && c != L'`' && c != L'[' && c != L']') text += c;
        if (text.find(L"autoincrement") == std::wstring::npos ||
            (colText(sql.get(), 0) == L"prompts" && text.find(L"check(favoritein(0,1))") == std::wstring::npos)) {
            detail = L"缺少稳定 ID 或 favorite 检查约束";
            return false;
        }
    }
    if (rc != SQLITE_DONE) return false;
    Stmt triggers;
    if (!triggers.prepare(db, "SELECT 1 FROM sqlite_master WHERE type='trigger' AND tbl_name IN ('prompts','tags','prompt_tags') LIMIT 1;")) return false;
    if (sqlite3_step(triggers.get()) != SQLITE_DONE) { detail = L"提示词表包含不支持的触发器"; return false; }
    return true;
}

bool prepareSchemaCheck(sqlite3* db, int version, std::wstring& detail)
{
    const wchar_t* tables[] = { L"prompts", L"tags", L"prompt_tags" };
    for (auto t : tables) {
        bool exists = false;
        if (!tableExists(db, t, exists)) { detail = L"无法读取 sqlite_master"; return false; }
        if (!exists) { detail = std::wstring(L"缺少表 ") + t; return false; }
    }
    std::vector<std::wstring> promptCols = { L"id", L"title", L"content", L"category", L"favorite", L"created_at", L"updated_at" };
    if (version >= 2) promptCols.push_back(L"source_app");
    if (!tableHasColumns(db, "prompts", promptCols, detail)) return false;
    if (!tableHasColumns(db, "tags", { L"id", L"name" }, detail)) return false;
    if (!tableHasColumns(db, "prompt_tags", { L"prompt_id", L"tag_id" }, detail)) return false;
    std::vector<std::pair<std::wstring, int>> pc = {
        {L"id",1}, {L"title",0}, {L"content",0}, {L"category",0},
        {L"favorite",0}, {L"created_at",0}, {L"updated_at",0}};
    if (version >= 2) pc.push_back({L"source_app",0});
    if (!checkColumns(db, "prompts", pc, detail) ||
        !checkColumns(db, "tags", {{L"id",1},{L"name",0}}, detail) ||
        !checkColumns(db, "prompt_tags", {{L"prompt_id",1},{L"tag_id",2}}, detail) ||
        !checkTagUniqueness(db, detail) || !checkRelationsAndChecks(db, detail)) return false;
    return true;
}

bool checkIntegrityConn(sqlite3* db, std::wstring& detail)
{
    Stmt st;
    if (!st.prepare(db, "PRAGMA integrity_check;")) { detail = L"无法执行完整性检查：" + sqliteMessageOf(db); return false; }
    int rc = sqlite3_step(st.get());
    if (rc != SQLITE_ROW) { detail = L"完整性检查失败：" + sqliteMessageOf(db); return false; }
    std::wstring first = colText(st.get(), 0);
    if (first != L"ok") { detail = L"完整性检查失败：" + first; return false; }
    if (sqlite3_step(st.get()) != SQLITE_DONE) { detail = L"完整性检查返回了多条错误"; return false; }
    return true;
}

bool checkForeignKeysConn(sqlite3* db, std::wstring& detail)
{
    Stmt st;
    if (!st.prepare(db, "PRAGMA foreign_key_check;")) { detail = L"无法执行外键检查：" + sqliteMessageOf(db); return false; }
    int rc = sqlite3_step(st.get());
    if (rc == SQLITE_ROW) { detail = L"数据库包含无效的引用关系"; return false; }
    if (rc != SQLITE_DONE) { detail = L"外键检查失败：" + sqliteMessageOf(db); return false; }
    return true;
}

bool flushFileDurably(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BOOL ok = FlushFileBuffers(h);
    CloseHandle(h);
    return ok != FALSE;
}

// 64 KiB file window plus at most one 16 MiB JSON value. The number of
// prompts is capped separately; total document bytes need not fit in memory.
class JsonFileReader {
public:
    FileHandle file;
    std::wstring error;
    explicit JsonFileReader(const std::wstring& path) : file(CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) {
        if (file.h == INVALID_HANDLE_VALUE) {
            const DWORD reason = GetLastError();
            error = (reason == ERROR_FILE_NOT_FOUND || reason == ERROR_PATH_NOT_FOUND)
                ? L"导入文件不存在" : L"无法打开导入文件，请检查权限和文件占用";
        }
    }
    int peek() {
        if (at_ == used_) {
            DWORD n = 0;
            if (file.h == INVALID_HANDLE_VALUE || !error.empty()) return -1;
            if (!ReadFile(file.h, buffer_, sizeof(buffer_), &n, nullptr)) { error = L"读取导入文件失败"; return -1; }
            at_ = 0; used_ = n;
            if (!n) return -1;
        }
        return static_cast<unsigned char>(buffer_[at_]);
    }
    int take() { int c = peek(); if (c >= 0) ++at_; return c; }
    void ws() { while (peek() == ' ' || peek() == '\r' || peek() == '\n' || peek() == '\t') take(); }
    bool expect(int c) { ws(); if (take() == c) return true; error = L"JSON 分隔符无效或文件意外结束"; return false; }
    bool value(std::string& raw) {
        raw.clear(); ws();
        int first = peek();
        if (first < 0) { error = L"JSON 意外结束"; return false; }
        bool string = false, escaped = false;
        size_t tokens = 0;
        std::vector<int> stack;
        bool structured = first == '{' || first == '[';
        bool quoted = first == '"';
        while (true) {
            int c = peek();
            if (c < 0) {
                if (!string && stack.empty() && !raw.empty() && !structured && !quoted && error.empty()) return true;
                error = error.empty() ? L"JSON 值未闭合" : error; return false;
            }
            if (!structured && !quoted && !string && stack.empty() && !raw.empty() &&
                (c == ',' || c == ']' || c == '}' || c == ' ' || c == '\r' || c == '\n' || c == '\t')) return true;
            take(); raw.push_back(static_cast<char>(c));
            if (!string && (c == '{' || c == '[' || c == ',' || c == ':' || c == '"')) {
                if (++tokens > 4096) { error = L"单条 JSON 值结构过于复杂"; return false; }
            }
            if (raw.size() > kMaxImportBytes) { error = L"单条 JSON 值过大（上限 16 MiB）"; return false; }
            if (string) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') { string = false; if (quoted && stack.empty()) return true; }
            } else if (c == '"') string = true;
            else if (c == '{' || c == '[') {
                stack.push_back(c);
                if (stack.size() > 48) { error = L"JSON 嵌套过深"; return false; }
            } else if (c == '}' || c == ']') {
                if (stack.empty() || (c == '}' ? stack.back() != '{' : stack.back() != '[')) {
                    error = L"JSON 括号不匹配"; return false;
                }
                stack.pop_back();
                if (structured && stack.empty()) return true;
            }
        }
    }
private:
    char buffer_[65536];
    DWORD at_ = 0, used_ = 0;
};

bool writeBytes(HANDLE file, const std::string& bytes)
{
    size_t at = 0;
    while (at < bytes.size()) {
        DWORD n = static_cast<DWORD>(std::min<size_t>(65536, bytes.size() - at)), written = 0;
        if (!WriteFile(file, bytes.data() + at, n, &written, nullptr) || !written) return false;
        at += written;
    }
    return true;
}

std::wstring promptJson(const Prompt& p)
{
    std::wstring out = L"{\"id\":" + std::to_wstring(p.id) + L",\"title\":";
    appendJsonString(out, p.title);
    out += L",\"content\":"; appendJsonString(out, p.content);
    out += L",\"category\":"; appendJsonString(out, p.category);
    out += L",\"tags\":[";
    for (size_t i = 0; i < p.tags.size(); ++i) { if (i) out += L","; appendJsonString(out, p.tags[i]); }
    out += L"],\"favorite\":"; out += p.favorite ? L"true" : L"false";
    out += L",\"sourceApp\":"; appendJsonString(out, p.sourceApp);
    out += L",\"createdAt\":" + std::to_wstring(p.createdAt) +
        L",\"updatedAt\":" + std::to_wstring(p.updatedAt) + L"}";
    return out;
}

bool readWholeFileLimited(const std::wstring& path, size_t maxBytes, std::string& out, std::wstring& err)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法读取文件（错误 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) {
        CloseHandle(h);
        err = L"无法获取文件大小";
        return false;
    }
    if (size.QuadPart <= 0) {
        CloseHandle(h);
        err = L"文件为空";
        return false;
    }
    if (static_cast<unsigned long long>(size.QuadPart) > maxBytes) {
        CloseHandle(h);
        err = L"文件过大（上限 16 MB）";
        return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t total = 0;
    while (total < out.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - total, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, &out[total], chunk, &got, nullptr) || got == 0) {
            CloseHandle(h);
            err = L"读取文件失败";
            return false;
        }
        total += got;
    }
    CloseHandle(h);
    return true;
}

bool writeFileAtomic(const std::wstring& path, const std::string& bytes, std::wstring& err)
{
    std::wstring dirErr;
    if (!ensureParentDir(path, &dirErr)) { err = dirErr; return false; }
    std::wstring tmp = path + L".tmp-" + std::to_wstring(GetCurrentProcessId());
    DeleteFileW(tmp.c_str());
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法创建文件（错误 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }
    size_t total = 0;
    bool ok = true;
    while (total < bytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - total, 1u << 20));
        DWORD wrote = 0;
        if (!WriteFile(h, bytes.data() + total, chunk, &wrote, nullptr) || wrote == 0) { ok = false; break; }
        total += wrote;
    }
    if (ok && !FlushFileBuffers(h)) ok = false;
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        err = L"写入文件失败（错误 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        err = L"无法写入目标文件（错误 " + std::to_wstring(GetLastError()) + L"）";
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool makeUniquePath(const std::wstring& base, std::wstring& out)
{
    out = base;
    if (!pathExists(out)) return true;
    for (int i = 2; i < 1000; ++i) {
        out = base + L"-" + std::to_wstring(i);
        if (!pathExists(out)) return true;
    }
    return false;
}

std::wstring rollbackBaseFromDb(const std::wstring& dbPath)
{
    std::wstring base = dbPath;
    std::wstring low = toLowerAscii(base);
    const std::wstring extSqlite = L".sqlite3";
    const std::wstring extDb = L".db";
    if (low.size() > extSqlite.size() && low.compare(low.size() - extSqlite.size(), extSqlite.size(), extSqlite) == 0)
        base.resize(base.size() - extSqlite.size());
    else if (low.size() > extDb.size() && low.compare(low.size() - extDb.size(), extDb.size(), extDb) == 0)
        base.resize(base.size() - extDb.size());
    return base;
}

} // namespace

// ============================================================================
// PromptStore lifecycle
// ============================================================================

PromptStore::PromptStore() = default;

PromptStore::~PromptStore()
{
    close();
}

bool PromptStore::fail(std::wstring* errOut, const std::wstring& msg)
{
    lastError_ = msg;
    if (errOut) *errOut = msg;
    return false;
}

std::wstring PromptStore::sqliteMessage() const
{
    return sqliteMessageOf(db_);
}

bool PromptStore::failSqlite(std::wstring* errOut, const wchar_t* context, int code)
{
    std::wstring msg = context;
    msg += L"：";
    msg += sqliteMessage();
    msg += L"（错误码 ";
    msg += std::to_wstring(code);
    msg += L"）";
    return fail(errOut, msg);
}

bool PromptStore::execSimple(const char* sql)
{
    if (!db_) { lastError_ = L"数据库未打开"; return false; }
    char* errmsg = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        std::wstring m = errmsg ? utf8ToWide(std::string(errmsg)) : sqliteMessage();
        if (errmsg) sqlite3_free(errmsg);
        lastError_ = L"SQLite 错误：" + m;
        return false;
    }
    return true;
}

bool PromptStore::beginImmediate()
{
    return execSimple("BEGIN IMMEDIATE;");
}

bool PromptStore::commit()
{
    return execSimple("COMMIT;");
}

void PromptStore::rollback()
{
    if (db_) sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
}

void PromptStore::setBusyTimeoutMs(int ms)
{
    if (ms < 0) ms = 0;
    busyTimeoutMs_ = ms;
    if (db_) sqlite3_busy_timeout(db_, ms);
}

bool PromptStore::open(const std::wstring& dbPath, std::wstring* errOut)
{
    close();
    lastError_.clear();
    if (dbPath.empty()) return fail(errOut, L"数据库路径为空");
    std::wstring full = fullPathOf(dbPath);
    std::wstring dirErr;
    if (!ensureParentDir(full, &dirErr)) return fail(errOut, dirErr);
    if (isDirectoryPath(full)) return fail(errOut, L"数据库路径是目录：" + full);
    HANDLE lease = databaseLease(full, false);
    if (lease == INVALID_HANDLE_VALUE) return fail(errOut, L"数据库正被恢复维护或锁文件不可访问（错误 " + std::to_wstring(GetLastError()) + L"）");
    fileLease_ = lease;
    std::string utf8Path = wideToUtf8(full);
    sqlite3* db = nullptr;
    int rc = sqlite3_open_v2(utf8Path.c_str(), &db,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        std::wstring msg = db ? sqliteMessageOf(db) : L"无法打开数据库";
        int code = rc;
        if (db) { sqlite3_close(db); db = nullptr; }
        close();
        return fail(errOut, L"无法打开数据库（错误码 " + std::to_wstring(code) + L"）：" + msg);
    }
    db_ = db;
    dbPath_ = full;
    sqlite3_busy_timeout(db_, busyTimeoutMs_);

    if (!execSimple("PRAGMA foreign_keys=ON;")) { std::wstring e = lastError_; close(); return fail(errOut, e); }
    if (!execSimple("PRAGMA synchronous=FULL;")) { std::wstring e = lastError_; close(); return fail(errOut, e); }
    if (!execSimple("PRAGMA journal_mode=DELETE;")) { std::wstring e = lastError_; close(); return fail(errOut, e); }
    if (!migrate()) {
        std::wstring e = lastError_;
        close();
        return fail(errOut, e);
    }
    return true;
}

void PromptStore::close()
{
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    if (fileLease_) { CloseHandle(static_cast<HANDLE>(fileLease_)); fileLease_ = nullptr; }
}

bool PromptStore::readUserVersion(int& out)
{
    return readPragmaInt(db_, "PRAGMA user_version;", out);
}

bool PromptStore::validateSchemaV2(std::wstring* detail)
{
    int v = 0;
    if (!readUserVersion(v)) {
        if (detail) *detail = L"无法读取数据库版本";
        return false;
    }
    if (v != kSchemaVersion) {
        if (detail) *detail = L"数据库版本为 " + std::to_wstring(v) + L"，期望 " + std::to_wstring(kSchemaVersion);
        return false;
    }
    std::wstring d;
    if (!prepareSchemaCheck(db_, kSchemaVersion, d)) {
        if (detail) *detail = d;
        return false;
    }
    return true;
}

bool PromptStore::migrate()
{
    int v = -1;
    if (!readUserVersion(v)) return fail(nullptr, L"无法读取数据库版本：" + sqliteMessage());
    if (v < 0) return fail(nullptr, L"数据库版本无效");
    if (v > kSchemaVersion) {
        return fail(nullptr, L"数据库版本（v" + std::to_wstring(v) + L"）高于当前支持版本（v" +
                                std::to_wstring(kSchemaVersion) + L"），请升级 PromptLibrary");
    }
    if (v == 0) {
        Stmt cnt;
        if (!cnt.prepare(db_, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%';"))
            return fail(nullptr, L"无法检查数据库结构：" + sqliteMessage());
        bool hasTables = false;
        if (sqlite3_step(cnt.get()) == SQLITE_ROW) hasTables = sqlite3_column_int(cnt.get(), 0) > 0;
        if (hasTables) return fail(nullptr, L"无法识别的数据库：user_version=0 但已包含数据表");
        if (!beginImmediate()) return false;
        static const char* kSchemaV1 =
            "CREATE TABLE prompts ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  title TEXT NOT NULL,"
            "  content TEXT NOT NULL,"
            "  category TEXT NOT NULL DEFAULT '',"
            "  favorite INTEGER NOT NULL DEFAULT 0 CHECK (favorite IN (0,1)),"
            "  created_at INTEGER NOT NULL,"
            "  updated_at INTEGER NOT NULL"
            ");"
            "CREATE TABLE tags ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  name TEXT NOT NULL UNIQUE COLLATE NOCASE"
            ");"
            "CREATE TABLE prompt_tags ("
            "  prompt_id INTEGER NOT NULL REFERENCES prompts(id) ON DELETE CASCADE,"
            "  tag_id INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE,"
            "  PRIMARY KEY (prompt_id, tag_id)"
            ");"
            "CREATE INDEX idx_prompts_updated ON prompts(updated_at DESC, id DESC);"
            "CREATE INDEX idx_prompts_category ON prompts(category);"
            "CREATE INDEX idx_prompt_tags_tag ON prompt_tags(tag_id);"
            "PRAGMA user_version = 1;";
        if (!execSimple(kSchemaV1)) { std::wstring e = lastError_; rollback(); return fail(nullptr, e); }
        if (!commit()) { std::wstring e = lastError_; rollback(); return fail(nullptr, e); }
        v = 1;
    }
    if (v == 1) {
        std::wstring detail;
        if (!prepareSchemaCheck(db_, 1, detail)) return fail(nullptr, L"旧数据库结构校验失败：" + detail);
        if (!beginImmediate()) return false;
        if (!execSimple("ALTER TABLE prompts ADD COLUMN source_app TEXT NOT NULL DEFAULT '';") ||
            !execSimple("CREATE INDEX IF NOT EXISTS idx_prompts_favorite ON prompts(favorite, updated_at DESC);") ||
            !execSimple("PRAGMA user_version = 2;")) {
            std::wstring e = lastError_;
            rollback();
            return fail(nullptr, L"数据库迁移（v1→v2）失败：" + e);
        }
        if (!commit()) {
            std::wstring e = lastError_;
            rollback();
            return fail(nullptr, L"数据库迁移（v1→v2）提交失败：" + e);
        }
        v = 2;
    }
    if (v != kSchemaVersion) {
        return fail(nullptr, L"数据库版本不受支持（v" + std::to_wstring(v) + L"）");
    }
    std::wstring detail;
    if (!validateSchemaV2(&detail)) return fail(nullptr, L"数据库结构校验失败：" + detail);
    return true;
}

// ============================================================================
// Tags
// ============================================================================

bool PromptStore::deleteOrphanTags()
{
    Stmt st;
    if (!st.prepare(db_, "DELETE FROM tags WHERE id NOT IN (SELECT DISTINCT tag_id FROM prompt_tags);")) {
        lastError_ = L"清理标签失败：" + sqliteMessage();
        return false;
    }
    int rc = sqlite3_step(st.get());
    if (rc != SQLITE_DONE) {
        lastError_ = L"清理标签失败：" + sqliteMessage();
        return false;
    }
    return true;
}

bool PromptStore::syncTags(int64_t promptId, const std::vector<std::wstring>& tags)
{
    Stmt del;
    if (!del.prepare(db_, "DELETE FROM prompt_tags WHERE prompt_id = ?1;")) {
        lastError_ = L"更新标签失败：" + sqliteMessage();
        return false;
    }
    sqlite3_bind_int64(del.get(), 1, promptId);
    if (sqlite3_step(del.get()) != SQLITE_DONE) {
        lastError_ = L"更新标签失败：" + sqliteMessage();
        return false;
    }
    del.reset();
    for (const auto& tag : tags) {
        Stmt ins;
        if (!ins.prepare(db_, "INSERT OR IGNORE INTO tags(name) VALUES(?1);")) {
            lastError_ = L"保存标签失败：" + sqliteMessage();
            return false;
        }
        bindText(ins.get(), 1, tag);
        if (sqlite3_step(ins.get()) != SQLITE_DONE) {
            lastError_ = L"保存标签失败：" + sqliteMessage();
            return false;
        }
        ins.reset();
        Stmt sel;
        if (!sel.prepare(db_, "SELECT id FROM tags WHERE name = ?1;")) {
            lastError_ = L"读取标签失败：" + sqliteMessage();
            return false;
        }
        bindText(sel.get(), 1, tag);
        if (sqlite3_step(sel.get()) != SQLITE_ROW) {
            lastError_ = L"读取标签失败：" + sqliteMessage();
            return false;
        }
        int64_t tagId = sqlite3_column_int64(sel.get(), 0);
        sel.reset();
        Stmt link;
        if (!link.prepare(db_, "INSERT OR IGNORE INTO prompt_tags(prompt_id, tag_id) VALUES(?1, ?2);")) {
            lastError_ = L"保存标签关联失败：" + sqliteMessage();
            return false;
        }
        sqlite3_bind_int64(link.get(), 1, promptId);
        sqlite3_bind_int64(link.get(), 2, tagId);
        if (sqlite3_step(link.get()) != SQLITE_DONE) {
            lastError_ = L"保存标签关联失败：" + sqliteMessage();
            return false;
        }
    }
    return deleteOrphanTags();
}

// ============================================================================
// CRUD
// ============================================================================

bool PromptStore::addPrompt(Prompt& p, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    std::wstring nerr;
    if (!normalizePromptFields(p.title, p.content, p.category, p.tags, p.sourceApp, true, &nerr))
        return fail(errOut, nerr);
    if (!beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    int64_t now = nowUnixMs();
    Stmt st;
    if (!st.prepare(db_, "INSERT INTO prompts(title, content, category, favorite, source_app, created_at, updated_at) VALUES(?1,?2,?3,?4,?5,?6,?7);")) {
        std::wstring e = L"保存失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    bindText(st.get(), 1, p.title);
    bindText(st.get(), 2, p.content);
    bindText(st.get(), 3, p.category);
    sqlite3_bind_int(st.get(), 4, p.favorite ? 1 : 0);
    bindText(st.get(), 5, p.sourceApp);
    sqlite3_bind_int64(st.get(), 6, now);
    sqlite3_bind_int64(st.get(), 7, now);
    int rc = sqlite3_step(st.get());
    if (rc != SQLITE_DONE) {
        std::wstring e = L"保存失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    int64_t id = sqlite3_last_insert_rowid(db_);
    st.reset();
    if (!syncTags(id, p.tags)) {
        std::wstring e = lastError_;
        rollback();
        return fail(errOut, e);
    }
    if (!commit()) {
        std::wstring e = L"保存提交失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    p.id = id;
    p.createdAt = now;
    p.updatedAt = now;
    lastError_.clear();
    return true;
}

bool PromptStore::updatePrompt(Prompt& p, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    if (p.id <= 0) return fail(errOut, L"无效的提示词编号");
    std::wstring nerr;
    if (!normalizePromptFields(p.title, p.content, p.category, p.tags, p.sourceApp, true, &nerr))
        return fail(errOut, nerr);
    if (!beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    int64_t createdAt = 0;
    {
        Stmt sel;
        if (!sel.prepare(db_, "SELECT created_at FROM prompts WHERE id = ?1;")) {
            std::wstring e = L"保存失败：" + sqliteMessage();
            rollback();
            return fail(errOut, e);
        }
        sqlite3_bind_int64(sel.get(), 1, p.id);
        if (sqlite3_step(sel.get()) != SQLITE_ROW) {
            rollback();
            return fail(errOut, L"提示词不存在（可能已被删除）");
        }
        createdAt = sqlite3_column_int64(sel.get(), 0);
    }
    int64_t now = nowUnixMs();
    Stmt st;
    if (!st.prepare(db_, "UPDATE prompts SET title=?1, content=?2, category=?3, favorite=?4, source_app=?5, updated_at=?6 WHERE id=?7;")) {
        std::wstring e = L"保存失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    bindText(st.get(), 1, p.title);
    bindText(st.get(), 2, p.content);
    bindText(st.get(), 3, p.category);
    sqlite3_bind_int(st.get(), 4, p.favorite ? 1 : 0);
    bindText(st.get(), 5, p.sourceApp);
    sqlite3_bind_int64(st.get(), 6, now);
    sqlite3_bind_int64(st.get(), 7, p.id);
    if (sqlite3_step(st.get()) != SQLITE_DONE) {
        std::wstring e = L"保存失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    st.reset();
    if (!syncTags(p.id, p.tags)) {
        std::wstring e = lastError_;
        rollback();
        return fail(errOut, e);
    }
    if (!commit()) {
        std::wstring e = L"保存提交失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    p.createdAt = createdAt;
    p.updatedAt = now;
    lastError_.clear();
    return true;
}

bool PromptStore::deletePrompt(int64_t id, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    if (!beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    {
        Stmt delLinks;
        if (!delLinks.prepare(db_, "DELETE FROM prompt_tags WHERE prompt_id = ?1;")) {
            std::wstring e = L"删除失败：" + sqliteMessage();
            rollback();
            return fail(errOut, e);
        }
        sqlite3_bind_int64(delLinks.get(), 1, id);
        if (sqlite3_step(delLinks.get()) != SQLITE_DONE) {
            std::wstring e = L"删除失败：" + sqliteMessage();
            rollback();
            return fail(errOut, e);
        }
    }
    Stmt del;
    if (!del.prepare(db_, "DELETE FROM prompts WHERE id = ?1;")) {
        std::wstring e = L"删除失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    sqlite3_bind_int64(del.get(), 1, id);
    if (sqlite3_step(del.get()) != SQLITE_DONE) {
        std::wstring e = L"删除失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    if (sqlite3_changes(db_) == 0) {
        rollback();
        return fail(errOut, L"提示词不存在（可能已被删除）");
    }
    del.reset();
    if (!deleteOrphanTags()) {
        std::wstring e = lastError_;
        rollback();
        return fail(errOut, e);
    }
    if (!commit()) {
        std::wstring e = L"删除提交失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    lastError_.clear();
    return true;
}

bool PromptStore::setFavorite(int64_t id, bool favorite, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    if (!beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    {
        Stmt sel;
        if (!sel.prepare(db_, "SELECT 1 FROM prompts WHERE id = ?1;")) {
            std::wstring e = L"设置收藏失败：" + sqliteMessage();
            rollback();
            return fail(errOut, e);
        }
        sqlite3_bind_int64(sel.get(), 1, id);
        if (sqlite3_step(sel.get()) != SQLITE_ROW) {
            rollback();
            return fail(errOut, L"提示词不存在（可能已被删除）");
        }
    }
    Stmt upd;
    if (!upd.prepare(db_, "UPDATE prompts SET favorite = ?1 WHERE id = ?2;")) {
        std::wstring e = L"设置收藏失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    sqlite3_bind_int(upd.get(), 1, favorite ? 1 : 0);
    sqlite3_bind_int64(upd.get(), 2, id);
    if (sqlite3_step(upd.get()) != SQLITE_DONE) {
        std::wstring e = L"设置收藏失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    if (!commit()) {
        std::wstring e = L"设置收藏提交失败：" + sqliteMessage();
        rollback();
        return fail(errOut, e);
    }
    lastError_.clear();
    return true;
}

bool PromptStore::loadPromptById(int64_t id, Prompt& out, std::wstring* errOut)
{
    Stmt st;
    if (!st.prepare(db_, (std::string(kSelectPromptCols) + "WHERE p.id = ?1;").c_str())) {
        return fail(errOut, L"读取失败：" + sqliteMessage());
    }
    sqlite3_bind_int64(st.get(), 1, id);
    int rc = sqlite3_step(st.get());
    if (rc == SQLITE_DONE) return fail(errOut, L"提示词不存在");
    if (rc != SQLITE_ROW) return fail(errOut, L"读取失败：" + sqliteMessage());
    fillPromptFromRow(st.get(), out);
    st.reset();
    std::unordered_map<int64_t, std::vector<std::wstring>> tags;
    if (!loadTagMap(db_, tags)) return fail(errOut, L"读取标签失败：" + sqliteMessage());
    auto it = tags.find(id);
    if (it != tags.end()) out.tags = it->second;
    lastError_.clear();
    return true;
}

bool PromptStore::getPrompt(int64_t id, Prompt& out, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    out = Prompt{};
    return loadPromptById(id, out, errOut);
}

bool PromptStore::queryPrompts(const std::string& whereSql, const std::vector<std::wstring>& textBinds, int limit,
                               const std::string& orderSql, std::vector<Prompt>& out, bool previewOnly)
{
    out.clear();
    std::string sql = previewOnly ?
        "SELECT p.id,p.title,substr(p.content,1,180),p.category,p.favorite,p.source_app,p.created_at,p.updated_at FROM prompts p " : kSelectPromptCols;
    sql += "WHERE ";
    sql += whereSql;
    sql += orderSql;
    bool hasLimit = limit > 0;
    if (hasLimit) sql += " LIMIT ?";
    sql += ";";
    Stmt st;
    if (!st.prepare(db_, sql.c_str())) {
        lastError_ = L"查询失败：" + sqliteMessage();
        return false;
    }
    int idx = 1;
    for (const auto& b : textBinds) bindText(st.get(), idx++, b);
    if (hasLimit) sqlite3_bind_int(st.get(), idx, limit);
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        Prompt p;
        fillPromptFromRow(st.get(), p);
        out.push_back(std::move(p));
    }
    if (rc != SQLITE_DONE) {
        lastError_ = L"查询失败：" + sqliteMessage();
        out.clear();
        return false;
    }
    st.reset();
    if (!out.empty()) {
        std::unordered_map<int64_t, std::vector<std::wstring>> tags;
        if (!loadTagMap(db_, tags)) {
            lastError_ = L"读取标签失败：" + sqliteMessage();
            return false;
        }
        for (auto& p : out) {
            auto it = tags.find(p.id);
            if (it != tags.end()) p.tags = it->second;
        }
    }
    return true;
}

bool PromptStore::listPrompts(const PromptQuery& q, std::vector<Prompt>& out, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    std::string where = "1=1";
    std::vector<std::wstring> binds;
    if (q.favoritesOnly || q.filter == PromptFilterKind::Favorites) where += " AND p.favorite = 1";
    if (q.filter == PromptFilterKind::Category) {
        where += " AND p.category = ?";
        binds.push_back(q.filterValue);
    } else if (q.filter == PromptFilterKind::Tag) {
        where += " AND EXISTS (SELECT 1 FROM prompt_tags pt JOIN tags t ON t.id = pt.tag_id WHERE pt.prompt_id = p.id AND t.name = ?)";
        binds.push_back(q.filterValue);
    }
    auto terms = splitWhitespace(q.search);
    for (const auto& term : terms) {
        std::wstring pat = L"%" + escapeLikePattern(term) + L"%";
        where += " AND (p.title LIKE ? ESCAPE '\\' OR p.content LIKE ? ESCAPE '\\' OR p.category LIKE ? ESCAPE '\\'"
                 " OR EXISTS (SELECT 1 FROM prompt_tags pt JOIN tags t ON t.id = pt.tag_id WHERE pt.prompt_id = p.id AND t.name LIKE ? ESCAPE '\\'))";
        binds.push_back(pat);
        binds.push_back(pat);
        binds.push_back(pat);
        binds.push_back(pat);
    }
    if (!queryPrompts(where, binds, q.limit, " ORDER BY p.updated_at DESC, p.id DESC", out, q.previewOnly)) {
        if (errOut) *errOut = lastError_;
        return false;
    }
    return true;
}

bool PromptStore::listCounts(PromptCounts& out, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    Stmt st;
    if (!st.prepare(db_, "SELECT count(*), COALESCE(sum(favorite), 0) FROM prompts;")) {
        return fail(errOut, L"统计失败：" + sqliteMessage());
    }
    if (sqlite3_step(st.get()) != SQLITE_ROW) return fail(errOut, L"统计失败：" + sqliteMessage());
    out.all = sqlite3_column_int64(st.get(), 0);
    out.favorites = sqlite3_column_int64(st.get(), 1);
    return true;
}

bool PromptStore::countPrompts(int64_t& out, std::wstring* errOut)
{
    PromptCounts c;
    if (!listCounts(c, errOut)) return false;
    out = c.all;
    return true;
}

bool PromptStore::listCategories(std::vector<FacetCount>& out, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    out.clear();
    Stmt st;
    if (!st.prepare(db_, "SELECT category, count(*) FROM prompts WHERE category <> '' GROUP BY category ORDER BY category COLLATE NOCASE, category;")) {
        return fail(errOut, L"读取分类失败：" + sqliteMessage());
    }
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        FacetCount f;
        f.name = colText(st.get(), 0);
        f.count = sqlite3_column_int(st.get(), 1);
        out.push_back(std::move(f));
    }
    if (rc != SQLITE_DONE) return fail(errOut, L"读取分类失败：" + sqliteMessage());
    return true;
}

bool PromptStore::listTags(std::vector<FacetCount>& out, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    out.clear();
    Stmt st;
    if (!st.prepare(db_, "SELECT t.name, count(pt.prompt_id) FROM tags t LEFT JOIN prompt_tags pt ON pt.tag_id = t.id GROUP BY t.id HAVING count(pt.prompt_id) > 0 ORDER BY t.name COLLATE NOCASE, t.name;")) {
        return fail(errOut, L"读取标签失败：" + sqliteMessage());
    }
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {
        FacetCount f;
        f.name = colText(st.get(), 0);
        f.count = sqlite3_column_int(st.get(), 1);
        out.push_back(std::move(f));
    }
    if (rc != SQLITE_DONE) return fail(errOut, L"读取标签失败：" + sqliteMessage());
    return true;
}

// ============================================================================
// JSON export / import
// ============================================================================

bool PromptStore::exportJson(std::wstring& outJson, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    std::vector<Prompt> prompts;
    if (!queryPrompts("1=1", {}, 0, " ORDER BY p.id ASC", prompts)) {
        if (errOut) *errOut = lastError_;
        return false;
    }
    std::wstring j;
    j.reserve(512 + prompts.size() * 256);
    j += L"{\n  \"format\": \"tbpp-prompt-library\",\n  \"version\": 1,\n  \"exportedAt\": ";
    j += std::to_wstring(nowUnixMs());
    j += L",\n  \"prompts\": [";
    for (size_t i = 0; i < prompts.size(); ++i) {
        const Prompt& p = prompts[i];
        j += (i == 0) ? L"\n    {" : L",\n    {";
        j += L"\"id\": ";
        j += std::to_wstring(p.id);
        j += L", \"title\": ";
        appendJsonString(j, p.title);
        j += L", \"content\": ";
        appendJsonString(j, p.content);
        j += L", \"category\": ";
        appendJsonString(j, p.category);
        j += L", \"tags\": [";
        for (size_t k = 0; k < p.tags.size(); ++k) {
            if (k) j += L", ";
            appendJsonString(j, p.tags[k]);
        }
        j += L"], \"favorite\": ";
        j += p.favorite ? L"true" : L"false";
        j += L", \"sourceApp\": ";
        appendJsonString(j, p.sourceApp);
        j += L", \"createdAt\": ";
        j += std::to_wstring(p.createdAt);
        j += L", \"updatedAt\": ";
        j += std::to_wstring(p.updatedAt);
        j += L"}";
    }
    j += prompts.empty() ? L"]\n}\n" : L"\n  ]\n}\n";
    outJson = std::move(j);
    return true;
}

bool PromptStore::exportJsonFile(const std::wstring& path, int* exportedCount, std::wstring* errOut)
{
    if (exportedCount) *exportedCount = 0;
    if (!db_) return fail(errOut, L"数据库未打开");
    const std::wstring full = fullPathOf(path);
    if (full.empty() || samePath(full, dbPath_) || isDirectoryPath(full)) return fail(errOut, L"导出路径无效或是当前数据库");
    std::wstring err;
    if (!ensureParentDir(full, &err)) return fail(errOut, err);
    const std::wstring temporary = full + L".tmp-" + std::to_wstring(GetCurrentProcessId());
    FileHandle output(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (output.h == INVALID_HANDLE_VALUE) return fail(errOut, L"无法创建导出暂存文件");
    bool ownsTransaction = sqlite3_get_autocommit(db_) != 0;
    auto abortExport = [&](const std::wstring& message) {
        if (ownsTransaction) rollback();
        if (output.h != INVALID_HANDLE_VALUE) { CloseHandle(output.h); output.h = INVALID_HANDLE_VALUE; }
        DeleteFileW(temporary.c_str());
        return fail(errOut, message);
    };
    if (ownsTransaction && !execSimple("BEGIN;")) return abortExport(lastError_);
    Stmt rows, tags;
    if (!rows.prepare(db_, (std::string(kSelectPromptCols) + "ORDER BY p.id;").c_str()) ||
        !tags.prepare(db_, "SELECT t.name FROM prompt_tags pt JOIN tags t ON t.id=pt.tag_id WHERE pt.prompt_id=?1 ORDER BY t.name COLLATE NOCASE;"))
        return abortExport(L"导出查询失败：" + sqliteMessage());
    std::string header = "{\"format\":\"tbpp-prompt-library\",\"version\":1,\"exportedAt\":" +
        std::to_string(nowUnixMs()) + ",\"prompts\":[\n";
    if (!writeBytes(output.h, header)) return abortExport(L"写入导出文件失败");
    int count = 0, rc;
    while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) {
        if (count >= 100000) return abortExport(L"导出条目过多（上限 100000 条，请先拆分数据库）");
        Prompt p; fillPromptFromRow(rows.get(), p);
        sqlite3_reset(tags.get()); sqlite3_clear_bindings(tags.get()); sqlite3_bind_int64(tags.get(), 1, p.id);
        int tr;
        while ((tr = sqlite3_step(tags.get())) == SQLITE_ROW) p.tags.push_back(colText(tags.get(), 0));
        if (tr != SQLITE_DONE) return abortExport(L"导出标签失败：" + sqliteMessage());
        std::string bytes;
        if (!wideToUtf8Strict(promptJson(p), bytes) || bytes.size() > kMaxImportBytes)
            return abortExport(L"单条导出数据过大或包含无效 Unicode");
        if (count && !writeBytes(output.h, ",\n")) return abortExport(L"写入导出文件失败");
        if (!writeBytes(output.h, bytes)) return abortExport(L"写入导出文件失败");
        ++count;
    }
    rows.reset(); tags.reset();
    if (rc != SQLITE_DONE) return abortExport(L"导出读取失败：" + sqliteMessage());
    if (ownsTransaction && !commit()) return abortExport(lastError_);
    if (!writeBytes(output.h, "\n]}\n") || !FlushFileBuffers(output.h)) return abortExport(L"无法完整持久化导出文件");
    CloseHandle(output.h); output.h = INVALID_HANDLE_VALUE;
    if (!MoveFileExW(temporary.c_str(), full.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return abortExport(L"无法发布导出文件（错误 " + std::to_wstring(GetLastError()) + L"）");
    if (exportedCount) *exportedCount = count;
    lastError_.clear();
    return true;
}

namespace {

struct ImportEntry {
    std::wstring title;
    std::wstring content;
    std::wstring category;
    std::vector<std::wstring> tags;
    bool favorite = false;
    std::wstring sourceApp;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

bool getOptString(const JsonValue& obj, const wchar_t* key, bool required, std::wstring& out, std::wstring& err, const wchar_t* ctx)
{
    const JsonValue* v = obj.find(key);
    if (!v) {
        if (required) {
            err = std::wstring(ctx) + L"缺少字符串字段 \"" + key + L"\"";
            return false;
        }
        out.clear();
        return true;
    }
    if (v->type != JsonValue::Type::String) {
        err = std::wstring(ctx) + L"字段 \"" + key + L"\" 必须是字符串";
        return false;
    }
    out = v->stringValue;
    return true;
}

bool getOptInt(const JsonValue& obj, const wchar_t* key, bool& present, int64_t& out, std::wstring& err, const wchar_t* ctx)
{
    present = false;
    const JsonValue* v = obj.find(key);
    if (!v) return true;
    if (v->type != JsonValue::Type::Number || !v->isInteger) {
        err = std::wstring(ctx) + L"字段 \"" + key + L"\" 必须是整数";
        return false;
    }
    present = true;
    out = v->intValue;
    return true;
}

} // namespace

bool PromptStore::importParsed(const JsonValue& root, ImportConflict policy, ImportStats& stats, std::wstring* errOut)
{
    stats = ImportStats{};
    if (!db_) return fail(errOut, L"数据库未打开");
    if (root.type != JsonValue::Type::Object) return fail(errOut, L"导入文件格式错误：顶层必须是 JSON 对象");
    const JsonValue* fmt = root.find(L"format");
    if (!fmt || fmt->type != JsonValue::Type::String || fmt->stringValue != L"tbpp-prompt-library")
        return fail(errOut, L"导入文件格式错误：format 字段不匹配");
    const JsonValue* ver = root.find(L"version");
    if (!ver || ver->type != JsonValue::Type::Number || !ver->isInteger)
        return fail(errOut, L"导入文件格式错误：缺少 version 字段");
    if (ver->intValue != 1)
        return fail(errOut, L"不支持的导入文件版本（仅支持 version 1）");
    const JsonValue* arr = root.find(L"prompts");
    if (!arr || arr->type != JsonValue::Type::Array)
        return fail(errOut, L"导入文件格式错误：缺少 prompts 数组");
    if (arr->arrayValue.size() > 100000)
        return fail(errOut, L"导入条目过多（上限 100000 条）");

    std::vector<ImportEntry> entries;
    entries.reserve(arr->arrayValue.size());
    for (size_t i = 0; i < arr->arrayValue.size(); ++i) {
        const JsonValue& item = arr->arrayValue[i];
        std::wstring ctx = L"第 " + std::to_wstring(i + 1) + L" 条提示词：";
        if (item.type != JsonValue::Type::Object) {
            return fail(errOut, L"导入校验失败：" + ctx + L"必须是对象");
        }
        ImportEntry e;
        std::wstring perr;
        if (!getOptString(item, L"title", true, e.title, perr, ctx.c_str()) ||
            !getOptString(item, L"content", true, e.content, perr, ctx.c_str()) ||
            !getOptString(item, L"category", false, e.category, perr, ctx.c_str()) ||
            !getOptString(item, L"sourceApp", false, e.sourceApp, perr, ctx.c_str())) {
            return fail(errOut, L"导入校验失败：" + perr);
        }
        const JsonValue* fav = item.find(L"favorite");
        if (fav) {
            if (fav->type != JsonValue::Type::Bool) return fail(errOut, L"导入校验失败：" + ctx + L"favorite 必须是布尔值");
            e.favorite = fav->boolValue;
        }
        const JsonValue* tags = item.find(L"tags");
        if (tags) {
            if (tags->type != JsonValue::Type::Array) return fail(errOut, L"导入校验失败：" + ctx + L"tags 必须是字符串数组");
            for (const auto& t : tags->arrayValue) {
                if (t.type != JsonValue::Type::String) return fail(errOut, L"导入校验失败：" + ctx + L"tags 只能包含字符串");
                e.tags.push_back(t.stringValue);
            }
        }
        bool present = false;
        int64_t num = 0;
        if (!getOptInt(item, L"id", present, num, perr, ctx.c_str())) return fail(errOut, L"导入校验失败：" + perr);
        if (!getOptInt(item, L"createdAt", present, num, perr, ctx.c_str())) return fail(errOut, L"导入校验失败：" + perr);
        if (present) {
            if (num < 0) return fail(errOut, L"导入校验失败：" + ctx + L"createdAt 不能为负数");
            e.createdAt = num;
        }
        if (!getOptInt(item, L"updatedAt", present, num, perr, ctx.c_str())) return fail(errOut, L"导入校验失败：" + perr);
        if (present) {
            if (num < 0) return fail(errOut, L"导入校验失败：" + ctx + L"updatedAt 不能为负数");
            e.updatedAt = num;
        }
        std::wstring nerr;
        if (!normalizePromptFields(e.title, e.content, e.category, e.tags, e.sourceApp, false, &nerr)) {
            return fail(errOut, L"导入校验失败：" + ctx + nerr);
        }
        entries.push_back(std::move(e));
    }

    const bool ownsTransaction = sqlite3_get_autocommit(db_) != 0;
    if (ownsTransaction && !beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    auto abortImport = [&](const std::wstring& msg) {
        rollback();
        stats = ImportStats{};
        return fail(errOut, msg);
    };

    for (const auto& e : entries) {
        int64_t existingId = 0;
        {
            Stmt sel;
            if (!sel.prepare(db_, "SELECT id FROM prompts WHERE title = ?1 AND content = ?2 ORDER BY id LIMIT 1;"))
                return abortImport(L"导入失败：" + sqliteMessage());
            bindText(sel.get(), 1, e.title);
            bindText(sel.get(), 2, e.content);
            int rc = sqlite3_step(sel.get());
            if (rc == SQLITE_ROW) existingId = sqlite3_column_int64(sel.get(), 0);
            else if (rc != SQLITE_DONE) return abortImport(L"导入失败：" + sqliteMessage());
        }
        if (existingId != 0) {
            if (policy == ImportConflict::Skip) {
                stats.skipped++;
                continue;
            }
            if (policy == ImportConflict::Overwrite) {
                int64_t updAt = e.updatedAt > 0 ? e.updatedAt : nowUnixMs();
                Stmt upd;
                if (!upd.prepare(db_, "UPDATE prompts SET category=?1, favorite=?2, source_app=?3, updated_at=?4 WHERE id=?5;"))
                    return abortImport(L"导入失败：" + sqliteMessage());
                bindText(upd.get(), 1, e.category);
                sqlite3_bind_int(upd.get(), 2, e.favorite ? 1 : 0);
                bindText(upd.get(), 3, e.sourceApp);
                sqlite3_bind_int64(upd.get(), 4, updAt);
                sqlite3_bind_int64(upd.get(), 5, existingId);
                if (sqlite3_step(upd.get()) != SQLITE_DONE) return abortImport(L"导入失败：" + sqliteMessage());
                upd.reset();
                if (!syncTags(existingId, e.tags)) return abortImport(L"导入失败：" + lastError_);
                stats.updated++;
                continue;
            }
            // Duplicate: fall through to INSERT.
        }
        // INSERT
        int64_t now = nowUnixMs();
        int64_t created = e.createdAt > 0 ? e.createdAt : now;
        int64_t updated = e.updatedAt > 0 ? e.updatedAt : created;
        Stmt ins;
        if (!ins.prepare(db_, "INSERT INTO prompts(title, content, category, favorite, source_app, created_at, updated_at) VALUES(?1,?2,?3,?4,?5,?6,?7);"))
            return abortImport(L"导入失败：" + sqliteMessage());
        bindText(ins.get(), 1, e.title);
        bindText(ins.get(), 2, e.content);
        bindText(ins.get(), 3, e.category);
        sqlite3_bind_int(ins.get(), 4, e.favorite ? 1 : 0);
        bindText(ins.get(), 5, e.sourceApp);
        sqlite3_bind_int64(ins.get(), 6, created);
        sqlite3_bind_int64(ins.get(), 7, updated);
        if (sqlite3_step(ins.get()) != SQLITE_DONE) return abortImport(L"导入失败：" + sqliteMessage());
        int64_t newId = sqlite3_last_insert_rowid(db_);
        ins.reset();
        if (!syncTags(newId, e.tags)) return abortImport(L"导入失败：" + lastError_);
        stats.inserted++;
    }
    if (ownsTransaction && !commit()) {
        std::wstring e = L"导入提交失败：" + sqliteMessage();
        return abortImport(e);
    }
    stats.total = static_cast<int>(entries.size());
    lastError_.clear();
    return true;
}

bool PromptStore::importJson(const std::wstring& jsonText, ImportConflict policy, ImportStats& stats, std::wstring* errOut)
{
    stats = ImportStats{};
    if (!db_) return fail(errOut, L"数据库未打开");
    JsonValue root;
    std::wstring perr;
    const std::wstring* text = &jsonText;
    std::wstring stripped;
    if (!jsonText.empty() && jsonText[0] == 0xFEFF) {
        stripped = jsonText.substr(1);
        text = &stripped;
    }
    if (!parseJsonText(*text, root, perr)) return fail(errOut, L"导入文件不是有效的 JSON：" + perr);
    return importParsed(root, policy, stats, errOut);
}

bool PromptStore::importJsonFile(const std::wstring& path, ImportConflict policy, ImportStats& stats, std::wstring* errOut)
{
    stats = ImportStats{};
    if (!db_) return fail(errOut, L"数据库未打开");
    const std::wstring full = fullPathOf(path);
    if (full.empty() || isDirectoryPath(full)) return fail(errOut, L"导入路径无效");
    JsonFileReader reader(full);
    if (!reader.error.empty()) return fail(errOut, reader.error);
    if (reader.peek() == 0xEF) {
        if (reader.take() != 0xEF || reader.take() != 0xBB || reader.take() != 0xBF)
            return fail(errOut, L"文件不是有效的 UTF-8 编码");
    }
    if (!beginImmediate()) { if (errOut) *errOut = lastError_; return false; }
    auto abortImport = [&](const std::wstring& message) {
        rollback(); stats = ImportStats{};
        return fail(errOut, message);
    };
    auto parseValue = [&](JsonValue& value) {
        std::string bytes;
        if (reader.value(bytes) && parseJsonUtf8(bytes, value, reader.error)) return true;
        if (reader.error.find(L"读取导入文件失败") == std::wstring::npos)
            reader.error = L"导入文件不是有效的 JSON：" + reader.error;
        return false;
    };
    reader.ws();
    if (reader.peek() != '{') {
        // A valid JSON array/scalar is not a prompt library. Preserve the
        // precise trailing-data diagnostic for a value followed by garbage.
        JsonValue other;
        if (!parseValue(other)) return abortImport(reader.error);
        reader.ws();
        if (!reader.error.empty()) return abortImport(reader.error);
        if (reader.peek() >= 0) return abortImport(L"JSON 末尾存在多余内容");
        return abortImport(L"导入文件格式错误，请选择提示词库导出的 JSON 对象");
    }
    if (!reader.expect('{')) return abortImport(reader.error);
    bool validFormat = false, validVersion = false, promptsSeen = false;
    std::set<std::wstring> keys;
    reader.ws();
    while (reader.peek() != '}') {
        JsonValue key;
        if (!parseValue(key) || key.type != JsonValue::Type::String || !reader.expect(':'))
            return abortImport(reader.error.empty() ? L"JSON 对象键无效" : reader.error);
        if (key.stringValue.size() > 128) return abortImport(L"JSON 顶层键名过长");
        if (!keys.insert(key.stringValue).second) return abortImport(L"JSON 包含重复的键");
        if (keys.size() > 128) return abortImport(L"JSON 顶层字段过多");
        if (key.stringValue == L"prompts") {
            promptsSeen = true;
            if (!reader.expect('[')) return abortImport(reader.error);
            reader.ws();
            while (reader.peek() != ']') {
                if (stats.total >= 100000) return abortImport(L"导入条目过多（上限 100000 条）");
                JsonValue item;
                if (!parseValue(item)) return abortImport(reader.error);
                JsonValue root, fmt, version, array;
                root.type = JsonValue::Type::Object;
                fmt.type = JsonValue::Type::String; fmt.stringValue = L"tbpp-prompt-library";
                version.type = JsonValue::Type::Number; version.isInteger = true; version.intValue = 1;
                array.type = JsonValue::Type::Array; array.arrayValue.push_back(std::move(item));
                root.objectValue.emplace_back(L"format", std::move(fmt));
                root.objectValue.emplace_back(L"version", std::move(version));
                root.objectValue.emplace_back(L"prompts", std::move(array));
                ImportStats one; std::wstring err;
                if (!importParsed(root, policy, one, &err)) return abortImport(err);
                stats.total += one.total; stats.inserted += one.inserted;
                stats.updated += one.updated; stats.skipped += one.skipped;
                reader.ws();
                if (reader.peek() == ']') break;
                if (!reader.expect(',')) return abortImport(reader.error);
                reader.ws();
                if (reader.peek() == ']') return abortImport(L"JSON 数组含多余逗号");
            }
            if (!reader.expect(']')) return abortImport(reader.error);
        } else {
            JsonValue value;
            if (!parseValue(value)) return abortImport(reader.error);
            if (key.stringValue == L"format") {
                validFormat = value.type == JsonValue::Type::String && value.stringValue == L"tbpp-prompt-library";
                if (!validFormat) return abortImport(L"format 字段不匹配");
            } else if (key.stringValue == L"version") {
                validVersion = value.type == JsonValue::Type::Number && value.isInteger && value.intValue == 1;
                if (!validVersion) return abortImport(L"仅支持 version 1");
            }
        }
        reader.ws();
        if (reader.peek() == '}') break;
        if (!reader.expect(',')) return abortImport(reader.error);
        reader.ws();
        if (reader.peek() == '}') return abortImport(L"JSON 对象含多余逗号");
    }
    if (!reader.expect('}')) return abortImport(reader.error);
    reader.ws();
    if (reader.peek() >= 0) return abortImport(L"JSON 末尾存在多余内容");
    if (!reader.error.empty()) return abortImport(reader.error);
    if (!validFormat || !validVersion || !promptsSeen) return abortImport(L"缺少 format、version 或 prompts 字段");
    if (!commit()) return abortImport(lastError_);
    lastError_.clear();
    return true;
}

bool PromptStore::parseConflictPolicy(const std::wstring& s, ImportConflict& out)
{
    std::wstring t = toLowerAscii(trimWs(s));
    if (t == L"skip") { out = ImportConflict::Skip; return true; }
    if (t == L"overwrite") { out = ImportConflict::Overwrite; return true; }
    if (t == L"duplicate") { out = ImportConflict::Duplicate; return true; }
    return false;
}

// ============================================================================
// Backup / restore
// ============================================================================

bool PromptStore::backupLiveInto(const std::wstring& destPath, std::wstring* errOut)
{
    std::wstring fullDest = fullPathOf(destPath);
    if (fullDest.empty()) return fail(errOut, L"目标路径为空");
    if (samePath(fullDest, dbPath_)) return fail(errOut, L"备份文件不能是当前数据库本身");
    if (isDirectoryPath(fullDest)) return fail(errOut, L"备份路径是目录：" + fullDest);
    std::wstring dirErr;
    if (!ensureParentDir(fullDest, &dirErr)) return fail(errOut, dirErr);

    std::wstring tmp = fullDest + L".tmp-" + std::to_wstring(GetCurrentProcessId());
    DeleteFileW(tmp.c_str());
    sqlite3* destDb = nullptr;
    std::string utf8Tmp = wideToUtf8(tmp);
    int rc = sqlite3_open_v2(utf8Tmp.c_str(), &destDb,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        std::wstring m = destDb ? sqliteMessageOf(destDb) : L"无法创建备份文件";
        if (destDb) sqlite3_close(destDb);
        DeleteFileW(tmp.c_str());
        return fail(errOut, L"无法创建备份文件：" + m);
    }
    sqlite3_exec(destDb, "PRAGMA synchronous=FULL;", nullptr, nullptr, nullptr);

    sqlite3_backup* b = sqlite3_backup_init(destDb, "main", db_, "main");
    if (!b) {
        std::wstring m = sqliteMessageOf(destDb);
        sqlite3_close(destDb);
        DeleteFileW(tmp.c_str());
        return fail(errOut, L"无法启动在线备份：" + m);
    }
    int stepRc = SQLITE_OK;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (true) {
        stepRc = sqlite3_backup_step(b, -1);
        if (stepRc == SQLITE_DONE) break;
        if (stepRc == SQLITE_OK) continue;
        if ((stepRc == SQLITE_BUSY || stepRc == SQLITE_LOCKED) && GetTickCount64() < deadline) {
            Sleep(10);
            continue;
        }
        break;
    }
    int finishRc = sqlite3_backup_finish(b);
    std::wstring errText;
    if (stepRc != SQLITE_DONE || finishRc != SQLITE_OK) {
        errText = L"在线备份失败：" + sqliteMessageOf(destDb);
    }
    sqlite3_close(destDb);
    if (!errText.empty()) {
        DeleteFileW(tmp.c_str());
        return fail(errOut, errText);
    }
    // Verify the produced file before publishing it.
    std::wstring verr;
    if (!verifyDatabaseFile(tmp, true, nullptr, &verr)) {
        DeleteFileW(tmp.c_str());
        return fail(errOut, L"备份文件校验失败：" + verr);
    }
    flushFileDurably(tmp);
    if (!MoveFileExW(tmp.c_str(), fullDest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD e = GetLastError();
        DeleteFileW(tmp.c_str());
        return fail(errOut, L"无法写入备份目标（错误 " + std::to_wstring(e) + L"）");
    }
    lastError_.clear();
    return true;
}

bool PromptStore::backupToFile(const std::wstring& destPath, std::wstring* errOut)
{
    if (!db_) return fail(errOut, L"数据库未打开");
    return backupLiveInto(destPath, errOut);
}

bool PromptStore::restoreSourceIntoLive(const std::wstring& srcPath, std::wstring* errOut)
{
    std::string utf8Src = wideToUtf8(fullPathOf(srcPath));
    sqlite3* srcDb = nullptr;
    int rc = sqlite3_open_v2(utf8Src.c_str(), &srcDb, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        std::wstring m = srcDb ? sqliteMessageOf(srcDb) : L"无法打开备份文件";
        if (srcDb) sqlite3_close(srcDb);
        return fail(errOut, L"恢复失败：" + m);
    }
    sqlite3_busy_timeout(srcDb, 2000);
    sqlite3_backup* b = sqlite3_backup_init(db_, "main", srcDb, "main");
    if (!b) {
        std::wstring m = sqliteMessageOf(db_);
        sqlite3_close(srcDb);
        return fail(errOut, L"恢复失败：" + m);
    }
    int stepRc = SQLITE_OK;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (true) {
        stepRc = sqlite3_backup_step(b, -1);
        if (stepRc == SQLITE_DONE) break;
        if (stepRc == SQLITE_OK) continue;
        if ((stepRc == SQLITE_BUSY || stepRc == SQLITE_LOCKED) && GetTickCount64() < deadline) {
            Sleep(10);
            continue;
        }
        break;
    }
    int finishRc = sqlite3_backup_finish(b);
    std::wstring errText;
    if (stepRc != SQLITE_DONE || finishRc != SQLITE_OK) {
        errText = L"恢复失败：" + sqliteMessageOf(db_);
    }
    sqlite3_close(srcDb);
    if (!errText.empty()) return fail(errOut, errText);
    return true;
}

bool PromptStore::restoreFromFile(const std::wstring& srcPath, RestoreResult* result, std::wstring* errOut)
{
    RestoreResult local;
    if (result) *result = local;
    if (!db_) return fail(errOut, L"数据库未打开");
    std::wstring fullSrc = fullPathOf(srcPath);
    if (fullSrc.empty()) return fail(errOut, L"备份文件路径为空");
    if (samePath(fullSrc, dbPath_)) return fail(errOut, L"备份文件不能是当前数据库本身");

    std::wstring verr;
    int srcVersion = 0;
    if (!verifyDatabaseFile(fullSrc, true, &srcVersion, &verr))
        return fail(errOut, L"备份文件校验失败：" + verr);

    // 1) Keep a rollback copy of the current live database.
    std::wstring rbBase = rollbackBaseFromDb(dbPath_) + L".rollback-" + formatFileStampNow();
    std::wstring rbPath;
    if (!makeUniquePath(rbBase, rbPath)) return fail(errOut, L"无法生成回退副本文件名");
    if (!backupLiveInto(rbPath, errOut)) return false;
    local.rollbackPath = rbPath;

    // 2) Copy the verified backup into the live database.
    std::wstring rerr;
    bool copied = restoreSourceIntoLive(fullSrc, &rerr);
    std::wstring postErr;
    bool postOk = copied;
    if (postOk) {
        // Normalize journal mode and validate on the live connection.
        if (!execSimple("PRAGMA journal_mode=DELETE;")) {
            postOk = false;
            postErr = lastError_;
        }
    }
    if (postOk) {
        if (!checkIntegrityConn(db_, postErr)) postOk = false;
    }
    if (postOk) {
        if (!checkForeignKeysConn(db_, postErr)) postOk = false;
    }
    if (postOk) {
        if (!migrate()) {
            postOk = false;
            postErr = lastError_;
        }
    }
    if (postOk) {
        int64_t count = 0;
        if (!countPrompts(count, nullptr)) {
            postOk = false;
            postErr = lastError_;
        } else {
            local.promptsAfter = static_cast<int>(count);
        }
    }
    if (!postOk) {
        // 3) Roll back to the saved pre-restore copy.
        std::wstring rbErr;
        bool rbOk = restoreSourceIntoLive(rbPath, &rbErr);
        if (rbOk) {
            std::wstring fixErr;
            bool fixOk = execSimple("PRAGMA journal_mode=DELETE;");
            if (!fixOk) fixErr = lastError_;
            if (fixOk) fixOk = checkIntegrityConn(db_, fixErr);
            if (fixOk) fixOk = migrate();
            if (!fixOk) fixErr = lastError_;
            if (!fixOk) {
                local.ok = false;
                local.message = L"恢复失败且回退未通过校验：" + postErr + L"；回退错误：" + fixErr + L"；回退副本：" + rbPath;
                if (result) *result = local;
                return fail(errOut, local.message);
            }
        } else {
            local.ok = false;
            local.message = L"恢复失败：" + (copied ? postErr : rerr) + L"；自动回退也失败：" + rbErr + L"；请手动使用回退副本：" + rbPath;
            if (result) *result = local;
            return fail(errOut, local.message);
        }
        std::wstring reason = copied ? postErr : rerr;
        local.ok = false;
        local.message = L"恢复失败，已自动回退到恢复前状态：" + reason;
        if (result) *result = local;
        return fail(errOut, local.message);
    }
    local.ok = true;
    local.message = L"恢复成功";
    if (result) *result = local;
    lastError_.clear();
    return true;
}

// ============================================================================
// Database file verification
// ============================================================================

bool PromptStore::restoreDatabaseFile(const std::wstring& targetPath,
    const std::wstring& sourcePath, RestoreResult* result, std::wstring* errOut)
{
    RestoreResult rr;
    if (result) *result = rr;
    auto failure = [&](const std::wstring& message) {
        rr.message = message;
        if (errOut) *errOut = message;
        if (result) *result = rr;
        return false;
    };
    const std::wstring target = fullPathOf(targetPath), source = fullPathOf(sourcePath);
    if (target.empty() || source.empty() || samePath(target, source))
        return failure(L"恢复源和目标必须是不同的有效文件");
    std::wstring err;
    if (!verifyDatabaseFile(source, true, nullptr, &err)) return failure(L"备份文件校验失败：" + err);
    if (!ensureParentDir(target, &err)) return failure(err);
    FileHandle lease(databaseLease(target, true));
    if (lease.h == INVALID_HANDLE_VALUE)
        return failure(L"目标数据库仍在使用或维护锁不可访问（错误 " + std::to_wstring(GetLastError()) + L"），请先关闭提示词面板及其他连接");
    if (isDirectoryPath(target)) return failure(L"恢复目标是目录");

    // Deny old/non-cooperating SQLite connections as well as aliases of this path.
    // FILE_SHARE_DELETE permits our final atomic replacement while the old bytes
    // remain protected from concurrent readers/writers until this function returns.
    bool hadTarget = pathExists(target);
    FileHandle targetGuard;
    if (hadTarget) {
        targetGuard.h = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (targetGuard.h == INVALID_HANDLE_VALUE)
            return failure(L"目标数据库被其他进程占用或不可读取（错误 " + std::to_wstring(GetLastError()) + L"）");
        if (GetFileAttributesW(target.c_str()) & FILE_ATTRIBUTE_READONLY)
            return failure(L"恢复目标为只读文件");
    }
    const wchar_t* suffixes[] = { L"-journal", L"-wal", L"-shm" };
    std::vector<std::wstring> journals;
    std::vector<HANDLE> journalHandles;
    struct CloseJournals {
        std::vector<HANDLE>& values;
        ~CloseJournals() { for (HANDLE h : values) CloseHandle(h); }
    } closeJournals{journalHandles};
    for (const auto suffix : suffixes) {
        const std::wstring path = target + suffix;
        if (!pathExists(path)) continue;
        if (!hadTarget) return failure(L"目标数据库缺失但存在事务日志，请先保留并处理日志");
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return failure(L"目标事务日志仍在使用或不可访问");
        journalHandles.push_back(h);
        journals.push_back(suffix);
    }

    std::wstring stage;
    if (!makeUniquePath(target + L".restore-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()), stage)) return failure(L"无法生成恢复暂存文件名");
    struct CleanupStage {
        std::wstring path;
        ~CleanupStage() {
            DeleteFileW(path.c_str());
            DeleteFileW((path + L".tbpp-lock").c_str());
            DeleteFileW((path + L"-journal").c_str());
        }
    } cleanup{stage};
    PromptStore staged;
    if (!staged.open(stage, &err) || !staged.restoreSourceIntoLive(source, &err) ||
        !staged.migrate() || !checkIntegrityConn(staged.db_, err) || !checkForeignKeysConn(staged.db_, err))
        return failure(L"恢复暂存校验失败：" + (err.empty() ? staged.lastError() : err));
    int64_t count = 0;
    if (!staged.countPrompts(count, &err)) return failure(L"无法读取恢复后的条目数：" + err);
    staged.close();
    if (!flushFileDurably(stage)) return failure(L"无法持久化恢复暂存文件");
    if (hadTarget) {
        std::wstring preserved;
        if (!makeUniquePath(rollbackBaseFromDb(target) + L".rollback-" + formatFileStampNow(), preserved))
            return failure(L"无法生成故障/恢复前副本文件名");
        FileHandle output(CreateFileW(preserved.c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (output.h == INVALID_HANDLE_VALUE) return failure(L"无法创建故障/恢复前副本");
        char buffer[65536]; DWORD got = 0;
        bool copied = true;
        while (true) {
            if (!ReadFile(targetGuard.h, buffer, sizeof(buffer), &got, nullptr)) { copied = false; break; }
            if (!got) break;
            DWORD written = 0;
            if (!WriteFile(output.h, buffer, got, &written, nullptr) || written != got) { copied = false; break; }
        }
        if (copied) copied = FlushFileBuffers(output.h) != FALSE;
        CloseHandle(output.h); output.h = INVALID_HANDLE_VALUE;
        if (!copied) { DeleteFileW(preserved.c_str()); return failure(L"无法完整持久化故障/恢复前副本，原库未更改"); }
        rr.rollbackPath = preserved;
    }
    size_t moved = 0;
    auto putJournalsBack = [&]() {
        bool ok = true;
        for (size_t i = 0; i < moved; ++i)
            if (!MoveFileExW((rr.rollbackPath + journals[i]).c_str(), (target + journals[i]).c_str(), MOVEFILE_WRITE_THROUGH)) ok = false;
        return ok;
    };
    for (const auto& suffix : journals) {
        if (!MoveFileExW((target + suffix).c_str(), (rr.rollbackPath + suffix).c_str(), MOVEFILE_WRITE_THROUGH)) {
            const bool reverted = putJournalsBack();
            return failure(reverted ? L"无法保留事务日志，原库未更改" : L"保留事务日志失败且日志回退失败，请使用回退副本和附属日志");
        }
        ++moved;
    }
    if (!replaceProtectedFile(stage, target)) {
        DWORD code = GetLastError();
        const bool reverted = putJournalsBack();
        return failure(L"恢复切换失败（错误 " + std::to_wstring(code) + L"）" +
            (reverted ? L"，原库未更改" : L"，日志回退失败，请使用回退副本和附属日志"));
    }
    rr.ok = true;
    rr.promptsAfter = static_cast<int>(count);
    rr.message = L"恢复成功";
    if (result) *result = rr;
    if (errOut) errOut->clear();
    return true;
}

bool PromptStore::verifyDatabaseFile(
    const std::wstring& path,
    bool requirePromptSchema,
    int* userVersionOut,
    std::wstring* errOut)
{
    auto failOut = [&](const std::wstring& msg) {
        if (errOut) *errOut = msg;
        return false;
    };
    if (userVersionOut) *userVersionOut = 0;
    if (path.empty()) return failOut(L"文件路径为空");
    std::wstring full = fullPathOf(path);
    DWORD attr = GetFileAttributesW(full.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return failOut(L"文件不存在");
    if (attr & FILE_ATTRIBUTE_DIRECTORY) return failOut(L"路径是目录");
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(full.c_str(), GetFileExInfoStandard, &fad)) return failOut(L"无法读取文件属性");
    unsigned long long size = (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    if (size == 0) return failOut(L"文件为空，不是有效的 SQLite 数据库");
    if (size < 100) return failOut(L"文件过小，不是有效的 SQLite 数据库");

    sqlite3* db = nullptr;
    std::string utf8 = wideToUtf8(full);
    int rc = sqlite3_open_v2(utf8.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        std::wstring m = db ? sqliteMessageOf(db) : L"无法打开文件";
        if (db) sqlite3_close(db);
        return failOut(L"无法打开数据库文件：" + m);
    }
    sqlite3_busy_timeout(db, 2000);
    auto finish = [&](bool ok, const std::wstring& msg) {
        sqlite3_close(db);
        if (!ok) return failOut(msg);
        return true;
    };

    std::wstring detail;
    if (!checkIntegrityConn(db, detail)) return finish(false, detail);

    int version = 0;
    if (!readPragmaInt(db, "PRAGMA user_version;", version))
        return finish(false, L"无法读取数据库版本：" + sqliteMessageOf(db));
    if (userVersionOut) *userVersionOut = version;

    if (requirePromptSchema) {
        if (version > kSchemaVersion)
            return finish(false, L"数据库版本（v" + std::to_wstring(version) + L"）高于当前支持版本（v" +
                                    std::to_wstring(kSchemaVersion) + L"）");
        if (version < 1)
            return finish(false, L"数据库缺少有效的版本信息（user_version=" + std::to_wstring(version) + L"）");
        std::wstring schemaDetail;
        if (!prepareSchemaCheck(db, version, schemaDetail))
            return finish(false, L"数据库结构不匹配：" + schemaDetail);
        if (!checkForeignKeysConn(db, detail)) return finish(false, detail);
    }
    return finish(true, L"");
}

} // namespace tbpp
