#pragma once
#include "common/types.h"

// Sends one request to the worker and calls onReply for each frame received.
// If there is no worker, onReply gets one WorkerUnavailable error.
void sendRequest(const Request& request, const Send& onReply);
