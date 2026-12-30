#include "process/terminate.h"

#include <string.h>

#include "common/handle.h"
#include "common/trace.h"
#include "process/guard.h"
#include "process/process_list.h"

namespace {

std::string baseName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    return narrow(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

bool parseTicks(const std::string& text, unsigned long long& value) {
    if (text.empty() || text.size() > 20) return false;
    value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    return true;
}

}  // namespace

Response killProcess(const Request& request) {
    DWORD pid = 0;
    if (!parsePid(request.get("pid"), pid)) return Response::error(ErrorCode::BadRequest, "kill needs pid=NUMBER");
    std::string target = "PID " + std::to_string(pid);

    // 1. The guard, before OpenProcess: a protected process is never opened at all.
    GuardDecision guard = checkTarget(pid);
    if (guard.result == GuardResult::NotFound) return Response::error(ErrorCode::NotFound, "No process with " + target);
    if (guard.result == GuardResult::Protected) {
        return Response::error(ErrorCode::Protected, "Will not kill " + guard.name + " (" + target + "): " + guard.reason);
    }

    // 2. Open with only the rights we need.
    trace::call("OpenProcess");
    Handle process(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    if (!process) {
        DWORD error = GetLastError();
        if (error == ERROR_INVALID_PARAMETER) return Response::error(ErrorCode::NotFound, "No process with " + target);
        return Response::error(ErrorCode::AccessDenied, "Windows refused to let AIOS end " + guard.name, error);
    }
    unsigned long long ctime = creationTime(process.get());

    // The PID could have been reused between the snapshot and OpenProcess: check the name again.
    wchar_t path[MAX_PATH * 2];
    DWORD len = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(process.get(), 0, path, &len) &&
        _stricmp(baseName(std::wstring(path, len)).c_str(), guard.name.c_str()) != 0) {
        return Response::error(ErrorCode::StaleTarget, target + " changed to a different process; check ps again");
    }

    // 3. First request: ask, change nothing.
    if (request.get("confirm") != "1") {
        return Response::confirm("Kill " + guard.name + " (" + target + ")? Unsaved work in it is lost.", ctime);
    }

    // 4. Confirmed: only if it is still the same process the user agreed to (same creation time).
    unsigned long long agreed = 0;
    if (!parseTicks(request.get("ctime"), agreed)) {
        return Response::error(ErrorCode::BadRequest, "A confirmed kill needs the ctime from the CONFIRM reply");
    }
    if (agreed != ctime) {
        return Response::error(ErrorCode::StaleTarget, target + " is now a different process; nothing was killed");
    }
    trace::call("TerminateProcess");
    if (!TerminateProcess(process.get(), 1)) {
        return Response::error(ErrorCode::AccessDenied, "Windows refused to end " + guard.name, GetLastError());
    }
    trace::call("WaitForSingleObject");
    WaitForSingleObject(process.get(), 5000);  // so ps and jobs no longer show it as running
    return Response::ok("Killed " + guard.name + " (" + target + ")");
}
