// PromptStore.h - SQLite-backed prompt library storage for PromptLibrary.exe.
// Uses the system winsqlite3.dll (SQLite) through the Windows SDK winsqlite3.h API.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Json.h"

struct sqlite3;

namespace tbpp {

constexpr int kSchemaVersion = 2;
// Maximum size of one JSON value/prompt, not of a complete export file.
constexpr size_t kMaxImportBytes = 16u * 1024u * 1024u;
constexpr int kDefaultBusyTimeoutMs = 5000;

struct Prompt {
    int64_t id = 0;
    std::wstring title;
    std::wstring content;
    std::wstring category;
    std::vector<std::wstring> tags;
    bool favorite = false;
    std::wstring sourceApp;
    int64_t createdAt = 0; // unix ms
    int64_t updatedAt = 0; // unix ms
};

enum class PromptFilterKind { All, Favorites, Category, Tag };

struct PromptQuery {
    PromptFilterKind filter = PromptFilterKind::All;
    std::wstring filterValue;   // category or tag name
    std::wstring search;        // whitespace-separated keywords, AND semantics
    bool favoritesOnly = false; // additional filter
    int limit = 0;              // 0 = unlimited
    bool previewOnly = false;   // list content: first 180 Unicode code points; search remains full-text
};

struct PromptCounts {
    int64_t all = 0;
    int64_t favorites = 0;
};

struct FacetCount {
    std::wstring name;
    int count = 0;
};

enum class ImportConflict { Skip, Overwrite, Duplicate };

struct ImportStats {
    int total = 0;
    int inserted = 0;
    int updated = 0;
    int skipped = 0;
};

struct RestoreResult {
    bool ok = false;
    std::wstring rollbackPath; // pre-restore bytes; empty only if static restore created a missing target
    int promptsAfter = 0;
    std::wstring message;
};

// Default database path: %APPDATA%\TaskBarPlusPlus\prompts.sqlite3
std::wstring defaultDbPath();
// Ensures the parent directory of filePath exists (creates it recursively).
bool ensureParentDir(const std::wstring& filePath, std::wstring* err = nullptr);
std::wstring fullPathOf(const std::wstring& path);
bool pathExists(const std::wstring& path);
bool isDirectoryPath(const std::wstring& path);

class PromptStore {
public:
    PromptStore();
    ~PromptStore();
    PromptStore(const PromptStore&) = delete;
    PromptStore& operator=(const PromptStore&) = delete;

    // Opens (creating if needed) the database at dbPath and runs migrations.
    bool open(const std::wstring& dbPath, std::wstring* errOut = nullptr);
    void close();
    bool isOpen() const { return db_ != nullptr; }
    std::wstring dbPath() const { return dbPath_; }
    std::wstring lastError() const { return lastError_; }

    void setBusyTimeoutMs(int ms);
    int busyTimeoutMs() const { return busyTimeoutMs_; }

    // ---- CRUD ----
    bool addPrompt(Prompt& p, std::wstring* errOut = nullptr);
    bool updatePrompt(Prompt& p, std::wstring* errOut = nullptr);
    bool deletePrompt(int64_t id, std::wstring* errOut = nullptr);
    bool setFavorite(int64_t id, bool favorite, std::wstring* errOut = nullptr);
    bool getPrompt(int64_t id, Prompt& out, std::wstring* errOut = nullptr);

    bool listPrompts(const PromptQuery& q, std::vector<Prompt>& out, std::wstring* errOut = nullptr);
    bool listCounts(PromptCounts& out, std::wstring* errOut = nullptr);
    bool listCategories(std::vector<FacetCount>& out, std::wstring* errOut = nullptr);
    bool listTags(std::vector<FacetCount>& out, std::wstring* errOut = nullptr);
    bool countPrompts(int64_t& out, std::wstring* errOut = nullptr);

    // ---- JSON import/export ----
    bool exportJson(std::wstring& outJson, std::wstring* errOut = nullptr);
    bool exportJsonFile(const std::wstring& path, int* exportedCount = nullptr, std::wstring* errOut = nullptr);
    // Imports parsed JSON text. All-or-nothing: any validation or SQLite error
    // rolls back the whole batch and leaves the database unchanged.
    bool importJson(const std::wstring& jsonText, ImportConflict policy, ImportStats& stats, std::wstring* errOut = nullptr);
    bool importJsonFile(const std::wstring& path, ImportConflict policy, ImportStats& stats, std::wstring* errOut = nullptr);

    // ---- Backup / restore (SQLite online backup API) ----
    bool backupToFile(const std::wstring& destPath, std::wstring* errOut = nullptr);
    // Verifies srcPath (integrity, schema, version), backs up the current DB to
    // a rollback file, then replaces the live DB with srcPath. On post-restore
    // validation failure the rollback file is restored automatically.
    bool restoreFromFile(const std::wstring& srcPath, RestoreResult* result = nullptr, std::wstring* errOut = nullptr);

    // Restores a closed database, including an unreadable/corrupt target. Rejects
    // any open cooperating PromptStore and any process holding the target file.
    // Validates and migrates a staged copy before an atomic replacement. Existing
    // target bytes are preserved at result->rollbackPath (also on publish failure).
    // On failure target is unchanged; errOut describes busy/validation/I/O errors.
    static bool restoreDatabaseFile(const std::wstring& targetPath,
        const std::wstring& sourcePath, RestoreResult* result = nullptr,
        std::wstring* errOut = nullptr);

    // Verifies a SQLite file without modifying it.
    static bool verifyDatabaseFile(
        const std::wstring& path,
        bool requirePromptSchema,
        int* userVersionOut,
        std::wstring* errOut);

    static bool parseConflictPolicy(const std::wstring& s, ImportConflict& out);

private:
    sqlite3* db_ = nullptr;
    void* fileLease_ = nullptr; // shared sidecar file handle; closed by close()
    std::wstring dbPath_;
    std::wstring lastError_;
    int busyTimeoutMs_ = kDefaultBusyTimeoutMs;

    bool fail(std::wstring* errOut, const std::wstring& msg);
    bool failSqlite(std::wstring* errOut, const wchar_t* context, int code);
    std::wstring sqliteMessage() const;
    bool execSimple(const char* sql);
    bool beginImmediate();
    bool commit();
    void rollback();
    bool readUserVersion(int& out);
    bool migrate();
    bool validateSchemaV2(std::wstring* detail);
    bool loadPromptById(int64_t id, Prompt& out, std::wstring* errOut);
    bool syncTags(int64_t promptId, const std::vector<std::wstring>& tags);
    bool deleteOrphanTags();
    bool queryPrompts(const std::string& whereSql, const std::vector<std::wstring>& textBinds, int limit,
                      const std::string& orderSql, std::vector<Prompt>& out, bool previewOnly = false);
    bool importParsed(const JsonValue& root, ImportConflict policy, ImportStats& stats, std::wstring* errOut);
    bool backupLiveInto(const std::wstring& destPath, std::wstring* errOut);
    bool restoreSourceIntoLive(const std::wstring& srcPath, std::wstring* errOut);
};

} // namespace tbpp
