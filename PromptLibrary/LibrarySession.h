#pragma once

#include "AppMessages.h"
#include "Gui.h"
#include "PromptStore.h"

namespace tbpp
{

struct Draft
{
    Prompt prompt;
    // Keep exactly what the user typed, including a partially entered quoted tag.
    std::wstring tagText;
};

bool checkpointDraft(const std::wstring &database, const Draft &draft);
bool loadDraft(const std::wstring &database, Draft &draft);
bool clearDraft(const std::wstring &database);
bool forwardLaunch(const std::wstring &dbPath, OpenMode mode, const Destination &destination,
                   const CaptureResult &capture);
bool decodeLaunch(const COPYDATASTRUCT *data, OpenMode &mode, Destination &destination, CaptureResult &capture);

} // namespace tbpp
