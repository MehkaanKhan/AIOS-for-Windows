#pragma once
#include "common/types.h"
#include "ipc/pipe_io.h"

#include <string>

// Sends one request to the worker and calls onReply for each frame received. The last
// frame never has status MORE. Return false from onReply to stop early.
// Problems are also reported through onReply, for example WorkerUnavailable or Busy.
void sendRequest(const Request& request, const Send& onReply,
                 const std::wstring& pipeName = kPipeName);
