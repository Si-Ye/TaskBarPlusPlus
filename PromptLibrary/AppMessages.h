#pragma once
// Shared UI-process identifiers and the WM_COPYDATA payload used to hand a quick capture
// to the already-running PromptLibrary window.
#include <windows.h>
#include <cstdint>
#include <string>

namespace tbpp {

constexpr wchar_t kWindowClass[] = L"TBPPPromptLibraryWnd";
constexpr wchar_t kControllerProperty[] = L"TBPP.Controller";
std::wstring instanceKey(const std::wstring& dbPath);
class WriterGuard {
public:
    explicit WriterGuard(const std::wstring& dbPath);
    ~WriterGuard();
    WriterGuard(const WriterGuard&) = delete;
    WriterGuard& operator=(const WriterGuard&) = delete;
    bool acquired() const { return mutex_ != nullptr; }
private:
    HANDLE mutex_ = nullptr;
};

// WM_COPYDATA: dwData is kCopyDataMagic; lpData points to CapturePayloadHeader followed by
// (textUnits+1) UTF-16 units of selection text and (appUnits+1) UTF-16 units of source app
// name, each NUL-terminated.
constexpr ULONG_PTR kCopyDataMagic = 0x54425050; // "TBPP"
constexpr DWORD kCapturePayloadVersion = 2;
constexpr DWORD kMaxIpcTextUnits = 1000000;
constexpr DWORD kMaxIpcAppUnits = 260;

struct CapturePayloadHeader {
    DWORD magic;
    DWORD version;
    DWORD sourcePid;
    DWORD mode;
    UINT_PTR window;
    UINT_PTR focus;
    DWORD thread;
    BOOL truncated;
    DWORD textUnits; // excludes NUL
    DWORD appUnits;  // excludes NUL
};

constexpr size_t kMaxCopyDataBytes =
    sizeof(CapturePayloadHeader) + (kMaxIpcTextUnits + 1 + kMaxIpcAppUnits + 1) * sizeof(wchar_t);

} // namespace tbpp
