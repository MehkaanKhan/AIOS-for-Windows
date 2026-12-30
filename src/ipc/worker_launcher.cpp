#include "ipc/worker_launcher.h"

#include "common/handle.h"
#include "ipc/pipe_client.h"

namespace {

constexpr DWORD kStartTimeoutMs = 5000;

Response askStatus(const std::wstring& pipeName) {
    Response reply;
    sendRequest({"status", {}}, [&](const Response& r) { reply = r; return true; }, pipeName);
    return reply;
}

std::wstring workerPath() {
    std::wstring path(32768, L'\0');  // the longest path Windows allows
    DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return path.substr(0, path.find_last_of(L'\\') + 1) + L"aiosd.exe";
}

}  // namespace

Response startWorker(const std::wstring& pipeName, const std::wstring& logPath) {
    Response reply = askStatus(pipeName);
    if (reply.status == Status::Ok) {
        reply.message = "Already running. " + reply.message;
        return reply;
    }
    if (reply.code != ErrorCode::WorkerUnavailable) return reply;

    const std::wstring path = workerPath();
    std::wstring command = L"\"" + path + L"\"";
    if (pipeName != kPipeName) command += L" --pipe \"" + pipeName + L"\"";
    if (!logPath.empty()) command += L" --log \"" + logPath + L"\"";

    // DETACHED_PROCESS: no console, so the worker survives when this window closes.
    // The full path is given, so Windows does not search other folders for aiosd.exe.
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE,
                        DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup,
                        &info)) {
        DWORD error = GetLastError();
        return Response::error(error == ERROR_FILE_NOT_FOUND ? ErrorCode::NotFound
                                                             : ErrorCode::OsError,
                               "Could not start aiosd.exe", error);
    }
    Handle process(info.hProcess);
    Handle thread(info.hThread);

    const ULONGLONG deadline = GetTickCount64() + kStartTimeoutMs;
    while (GetTickCount64() < deadline) {
        bool exited = WaitForSingleObject(process.get(), 50) == WAIT_OBJECT_0;
        // Ask even if it exited: another worker may have started at the same moment.
        reply = askStatus(pipeName);
        if (reply.status == Status::Ok) return reply;
        if (exited) {
            DWORD code = 0;
            GetExitCodeProcess(process.get(), &code);
            return Response::error(ErrorCode::OsError, "The worker ended during start-up", code);
        }
    }
    return Response::error(ErrorCode::Timeout, "The worker did not answer in time");
}
