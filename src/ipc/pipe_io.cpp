#include "ipc/pipe_io.h"

#include "common/handle.h"
#include "ipc/message.h"

namespace {

// One overlapped operation. The OVERLAPPED must stay alive until the kernel has
// finished with it, so finish() never returns while the operation is pending.
class Operation {
public:
    Operation() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        overlapped_.hEvent = event_.get();
    }
    bool ready() const { return static_cast<bool>(event_); }
    OVERLAPPED* overlapped() { return &overlapped_; }

    // started is the result of ReadFile, WriteFile or ConnectNamedPipe.
    DWORD finish(HANDLE pipe, BOOL started, HANDLE stopEvent, DWORD timeoutMs, DWORD& bytes) {
        bytes = 0;
        DWORD reason = 0;
        if (!started) {
            DWORD error = GetLastError();
            if (error == ERROR_IO_PENDING) {
                HANDLE events[] = {stopEvent, event_.get()};
                DWORD wait = WaitForMultipleObjects(2, events, FALSE, timeoutMs);
                if (wait != WAIT_OBJECT_0 + 1) {
                    reason = wait == WAIT_OBJECT_0  ? ERROR_OPERATION_ABORTED
                             : wait == WAIT_TIMEOUT ? ERROR_TIMEOUT
                                                    : GetLastError();
                    CancelIoEx(pipe, &overlapped_);
                }
            } else if (error != ERROR_MORE_DATA) {
                return error;
            }
        }
        // TRUE: wait until the operation has really ended, also after a cancel.
        DWORD error = GetOverlappedResult(pipe, &overlapped_, &bytes, TRUE) ? 0 : GetLastError();
        return reason ? reason : error;
    }

private:
    Handle event_;
    OVERLAPPED overlapped_{};
};

}  // namespace

DWORD connectClient(HANDLE pipe, HANDLE stopEvent) {
    Operation op;
    if (!op.ready()) return GetLastError();
    DWORD bytes = 0;
    BOOL started = ConnectNamedPipe(pipe, op.overlapped());
    DWORD error = op.finish(pipe, started, stopEvent, INFINITE, bytes);
    // The client may connect between CreateNamedPipe and ConnectNamedPipe.
    return error == ERROR_PIPE_CONNECTED ? 0 : error;
}

DWORD readMessage(HANDLE pipe, HANDLE stopEvent, DWORD timeoutMs, std::string& message) {
    message.clear();
    bool tooLong = false;
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        // The time limit covers the whole message, not each piece.
        ULONGLONG now = GetTickCount64();
        Operation op;
        if (!op.ready()) return GetLastError();
        char buffer[4096];
        DWORD bytes = 0;
        BOOL started = ReadFile(pipe, buffer, sizeof buffer, nullptr, op.overlapped());
        DWORD error = op.finish(pipe, started, stopEvent,
                                now < deadline ? static_cast<DWORD>(deadline - now) : 0, bytes);
        if (error && error != ERROR_MORE_DATA) return error;
        if (message.size() + bytes > kMaxMessage) tooLong = true;
        if (!tooLong) message.append(buffer, bytes);
        if (!error) return tooLong ? ERROR_BUFFER_OVERFLOW : 0;
        // ERROR_MORE_DATA: the message continues. If it is too long, it is still
        // read to the end, because the client waits until its write is complete.
    }
}

DWORD writeMessage(HANDLE pipe, HANDLE stopEvent, DWORD timeoutMs, const std::string& message) {
    // A write often completes at once and then never waits. Without this check, a
    // handler that streams to a fast client would not notice the stop event.
    if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) return ERROR_OPERATION_ABORTED;
    Operation op;
    if (!op.ready()) return GetLastError();
    DWORD bytes = 0;
    BOOL started = WriteFile(pipe, message.data(), static_cast<DWORD>(message.size()), nullptr,
                             op.overlapped());
    return op.finish(pipe, started, stopEvent, timeoutMs, bytes);
}
