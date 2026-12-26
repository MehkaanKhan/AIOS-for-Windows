#pragma once
#include "common/types.h"
#include "ipc/pipe_io.h"

#include <string>

// The "start" command. It runs in the client, because there is no worker to ask yet.
// Launches aiosd.exe from the client's own folder and waits until it answers.
Response startWorker(const std::wstring& pipeName = kPipeName);
