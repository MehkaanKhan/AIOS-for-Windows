#pragma once
#include "common/types.h"
#include "ipc/pipe_io.h"

#include <string>

// The "start" command. It runs in the client, because there is no worker to ask yet.
// Launches aiosd.exe from the client's own folder and waits until it answers.
// An empty logPath means the default log file.
Response startWorker(const std::wstring& pipeName = kPipeName, const std::wstring& logPath = L"");
