#include "ipc/pipe_client.h"

#include "common/handle.h"
#include "ipc/message.h"

namespace {

constexpr DWORD kBusyWaitMs = 2000;

// Opens the pipe. Waits for a free instance if all of them are in use.
DWORD connect(const std::wstring& name, Handle& pipe) {
    const ULONGLONG deadline = GetTickCount64() + kBusyWaitMs;
    int notFound = 0;
    for (;;) {
        // SECURITY_IDENTIFICATION: the server may see who we are, but not act as us.
        pipe = Handle(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                  nullptr));
        if (pipe) return 0;
        DWORD error = GetLastError();
        ULONGLONG now = GetTickCount64();
        if (error == ERROR_PIPE_BUSY && now < deadline) {
            // Another client may take the free instance first, so we go round again.
            WaitNamedPipeW(name.c_str(), static_cast<DWORD>(deadline - now));
        } else if (error == ERROR_FILE_NOT_FOUND && ++notFound < 3) {
            Sleep(20);  // the worker may be between two instances
        } else {
            return error;
        }
    }
}

DWORD readFrame(HANDLE pipe, std::string& frame) {
    frame.clear();
    char buffer[4096];
    for (;;) {
        DWORD bytes = 0;
        DWORD error = ReadFile(pipe, buffer, sizeof buffer, &bytes, nullptr) ? 0 : GetLastError();
        if (error && error != ERROR_MORE_DATA) return error;
        frame.append(buffer, bytes);
        if (!error) return 0;
        if (frame.size() > kMaxMessage) return ERROR_BUFFER_OVERFLOW;
    }
}

Response connectionError(DWORD error) {
    switch (error) {
        case ERROR_FILE_NOT_FOUND:
            return Response::error(ErrorCode::WorkerUnavailable,
                                   "The worker is not running. Start it with: aios start", error);
        case ERROR_PIPE_BUSY:
        case ERROR_SEM_TIMEOUT:
            return Response::error(ErrorCode::Busy, "The worker is serving too many clients", error);
        case ERROR_ACCESS_DENIED:
            return Response::error(ErrorCode::AccessDenied,
                                   "The worker belongs to another user", error);
        case ERROR_BROKEN_PIPE:
        case ERROR_NO_DATA:
        case ERROR_PIPE_NOT_CONNECTED:
            return Response::error(ErrorCode::ShuttingDown,
                                   "The worker closed the connection", error);
        default:
            return Response::error(ErrorCode::OsError, "The pipe connection failed", error);
    }
}

}  // namespace

void sendRequest(const Request& request, const Send& onReply, const std::wstring& pipeName) {
    std::string text, reason;
    ErrorCode code = encodeRequest(request, text, reason);
    if (code != ErrorCode::Ok) {
        onReply(Response::error(code, reason));
        return;
    }

    Handle pipe;
    DWORD error = connect(pipeName, pipe);
    DWORD mode = PIPE_READMODE_MESSAGE, bytes = 0;
    if (!error && !SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr)) {
        error = GetLastError();
    }
    if (!error && !WriteFile(pipe.get(), text.data(), static_cast<DWORD>(text.size()), &bytes,
                             nullptr)) {
        error = GetLastError();
    }

    while (!error) {
        std::string frame;
        error = readFrame(pipe.get(), frame);
        if (error) break;
        Response response;
        if (!decodeResponse(frame, response)) {
            onReply(Response::error(ErrorCode::BadRequest, "The worker sent an invalid reply"));
            return;
        }
        if (!onReply(response) || response.status != Status::More) return;
    }
    onReply(connectionError(error));
}
