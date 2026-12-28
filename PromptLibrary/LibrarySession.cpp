#define NOMINMAX
#include "LibrarySession.h"
#include "TextUtil.h"
#include <filesystem>
#include <vector>

namespace tbpp
{

std::wstring instanceKey(const std::wstring &dbPath)
{
    // Instance names belong to one logon session and one canonical library path.
    std::wstring path = fullPathOf(dbPath);
    // Resolve the longest existing prefix as well. On first launch the database
    // may not exist yet, but its parent may already have a second filesystem alias.
    std::error_code error;
    const auto canonical = std::filesystem::weakly_canonical(path, error);
    if (!error && !canonical.empty())
        path = canonical.native();
    HANDLE file =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD n = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED);
        if (n)
        {
            std::wstring finalPath(n, L'\0');
            DWORD len = GetFinalPathNameByHandleW(file, finalPath.data(), n, FILE_NAME_NORMALIZED);
            if (len && len < n)
            {
                finalPath.resize(len);
                if (finalPath.rfind(L"\\\\?\\UNC\\", 0) == 0)
                    path = L"\\\\" + finalPath.substr(8);
                else
                    path = finalPath.rfind(L"\\\\?\\", 0) == 0 ? finalPath.substr(4) : finalPath;
            }
        }
        CloseHandle(file);
    }
    CharUpperBuffW(path.data(), static_cast<DWORD>(path.size()));
    uint64_t id = 14695981039346656037ull;
    for (wchar_t c : path)
    {
        id ^= c;
        id *= 1099511628211ull;
    }
    return L"TBPP.PromptLibrary." + std::to_wstring(id);
}

WriterGuard::WriterGuard(const std::wstring &dbPath)
{
    auto name = L"Local\\" + instanceKey(dbPath);
    auto mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!mutex)
        return;
    DWORD result = WaitForSingleObject(mutex, 0);
    if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED)
        mutex_ = mutex;
    else
        CloseHandle(mutex);
}

WriterGuard::~WriterGuard()
{
    if (mutex_)
    {
        ReleaseMutex(mutex_);
        CloseHandle(mutex_);
    }
}

static std::wstring draftPath(const std::wstring &path)
{
    return path + L".draft.json";
}

bool checkpointDraft(const std::wstring &database, const Draft &draft)
{
    const auto &p = draft.prompt;
    std::wstring json = L"{\"version\":1,\"id\":" + std::to_wstring(p.id) + L",\"revision\":" +
                        std::to_wstring(p.updatedAt) + L",\"favorite\":" + (p.favorite ? L"true" : L"false");
    auto field = [&](const wchar_t *name, const std::wstring &value) {
        json += L",\"";
        json += name;
        json += L"\":";
        appendJsonString(json, value);
    };
    field(L"title", p.title);
    field(L"body", p.content);
    field(L"category", p.category);
    field(L"tags", draft.tagText);
    field(L"source", p.sourceApp);
    json += L'}';
    std::string bytes;
    if (!wideToUtf8Strict(json, bytes))
        return false;
    const auto dest = draftPath(database);
    const auto tmp = dest + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
              written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}

bool loadDraft(const std::wstring &database, Draft &draft)
{
    HANDLE file = CreateFileW(draftPath(database).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= 12 * 1024 * 1024;
    std::string bytes;
    if (ok)
    {
        bytes.resize(size.LowPart);
        DWORD read = 0;
        ok = ReadFile(file, bytes.data(), size.LowPart, &read, nullptr) && read == size.LowPart;
    }
    CloseHandle(file);
    JsonValue doc;
    std::wstring error;
    if (!ok || !parseJsonUtf8(bytes, doc, error))
        return false;
    for (const wchar_t *key : {L"version", L"id", L"revision"})
    {
        const auto *value = doc.find(key);
        if (!value || !value->isInteger)
            return false;
    }
    if (doc.find(L"version")->intValue != 1 || !doc.find(L"favorite") ||
        doc.find(L"favorite")->type != JsonValue::Type::Bool)
        return false;
    auto &p = draft.prompt;
    p.id = doc.find(L"id")->intValue;
    p.updatedAt = doc.find(L"revision")->intValue;
    p.favorite = doc.find(L"favorite")->boolValue;
    auto readField = [&](const wchar_t *name, std::wstring &value) {
        const auto *v = doc.find(name);
        if (!v || v->type != JsonValue::Type::String || containsNul(v->stringValue))
            return false;
        value = v->stringValue;
        return true;
    };
    return readField(L"title", p.title) && readField(L"body", p.content) && readField(L"category", p.category) &&
           readField(L"tags", draft.tagText) && readField(L"source", p.sourceApp);
}

bool clearDraft(const std::wstring &database)
{
    return DeleteFileW(draftPath(database).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool forwardLaunch(const std::wstring &dbPath, OpenMode mode, const Destination &destination,
                   const CaptureResult &capture)
{
    const auto key = instanceKey(dbPath);
    HWND target = nullptr;
    for (int i = 0; i < 40 && !target; ++i)
    {
        HWND w = nullptr;
        while ((w = FindWindowExW(nullptr, w, kWindowClass, nullptr)) != nullptr)
        {
            if (GetPropW(w, key.c_str()))
            {
                target = w;
                break;
            }
        }
        if (!target)
            Sleep(25);
    }
    if (!target || capture.text.size() > kMaxIpcTextUnits || capture.sourceApp.size() > kMaxIpcAppUnits)
        return false;
    CapturePayloadHeader header{};
    header.magic = static_cast<DWORD>(kCopyDataMagic);
    header.version = kCapturePayloadVersion;
    header.mode = static_cast<DWORD>(mode);
    header.sourcePid = destination.pid;
    header.window = reinterpret_cast<UINT_PTR>(destination.window);
    header.focus = reinterpret_cast<UINT_PTR>(destination.focus);
    header.thread = destination.thread;
    header.truncated = capture.truncated;
    header.textUnits = static_cast<DWORD>(capture.text.size());
    header.appUnits = static_cast<DWORD>(capture.sourceApp.size());
    size_t textBytes = (capture.text.size() + 1) * sizeof(wchar_t);
    size_t appBytes = (capture.sourceApp.size() + 1) * sizeof(wchar_t);
    std::vector<BYTE> buffer(sizeof(header) + textBytes + appBytes);
    memcpy(buffer.data(), &header, sizeof(header));
    memcpy(buffer.data() + sizeof(header), capture.text.c_str(), textBytes);
    memcpy(buffer.data() + sizeof(header) + textBytes, capture.sourceApp.c_str(), appBytes);
    COPYDATASTRUCT payload{kCopyDataMagic, static_cast<DWORD>(buffer.size()), buffer.data()};
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    if (pid)
        AllowSetForegroundWindow(pid);
    DWORD_PTR accepted = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&payload),
                               SMTO_ABORTIFHUNG | SMTO_BLOCK, 4000, &accepted) &&
           accepted;
}

bool decodeLaunch(const COPYDATASTRUCT *data, OpenMode &mode, Destination &destination, CaptureResult &capture)
{
    if (!data || !data->lpData || data->dwData != kCopyDataMagic || data->cbData < sizeof(CapturePayloadHeader) ||
        data->cbData > kMaxCopyDataBytes)
        return false;
    CapturePayloadHeader header{};
    memcpy(&header, data->lpData, sizeof(header));
    if (header.magic != kCopyDataMagic || header.version != kCapturePayloadVersion ||
        header.mode > static_cast<DWORD>(OpenMode::Capture) || header.textUnits > kMaxIpcTextUnits ||
        header.appUnits > kMaxIpcAppUnits ||
        data->cbData != sizeof(header) + sizeof(wchar_t) * (header.textUnits + header.appUnits + 2))
        return false;
    auto text = reinterpret_cast<const wchar_t *>(static_cast<const BYTE *>(data->lpData) + sizeof(header));
    mode = static_cast<OpenMode>(header.mode);
    destination = {reinterpret_cast<HWND>(header.window), reinterpret_cast<HWND>(header.focus), header.sourcePid,
                   header.thread};
    if (!destination.valid())
        destination = {};
    capture.text.assign(text, header.textUnits);
    capture.sourceApp.assign(text + header.textUnits + 1, header.appUnits);
    capture.truncated = header.truncated != FALSE;
    return !containsNul(capture.text) && !containsNul(capture.sourceApp);
}

} // namespace tbpp
