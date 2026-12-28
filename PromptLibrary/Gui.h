#pragma once
#include <windows.h>
#include <string>
#include "QuickCapture.h"

namespace tbpp {

// Starts the single-instance GUI (class TBPPPromptLibraryWnd) against dbPath.
// When quickCapture is true and capture succeeded, the captured text pre-fills a new draft
// (first instance) or is forwarded over WM_COPYDATA to the already-running window (second
// instance). Returns a process exit code (0 ok, 1 error, 3 quick-capture found no text).
enum class OpenMode { Browse, New, Capture };
int runGuiApp(HINSTANCE hInstance, const std::wstring& dbPath, HWND controller, OpenMode mode,
              const Destination& destination, const CaptureResult& capture);

} // namespace tbpp
