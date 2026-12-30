// Overlapped pipe I/O that can also be ended by a stop event or a timeout.
#pragma once
#include <windows.h>

#include <string>

constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\aios";

// All functions return 0 or a Windows error code:
//   ERROR_OPERATION_ABORTED  the stop event was set
//   ERROR_TIMEOUT            the time ran out
//   ERROR_BROKEN_PIPE        the client has gone
//   ERROR_BUFFER_OVERFLOW    the message was over the limit (it is read and discarded)
DWORD connectClient(HANDLE pipe, HANDLE stopEvent);
DWORD readMessage(HANDLE pipe, HANDLE stopEvent, DWORD timeoutMs, std::string& message);
DWORD writeMessage(HANDLE pipe, HANDLE stopEvent, DWORD timeoutMs, const std::string& message);
