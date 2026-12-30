#include "process/system_info.h"

#include <cstdio>
#include <vector>

#include "common/handle.h"
#include "common/trace.h"
#include "process/process_list.h"

bool SystemInfo::canHandle(const Request& request) const {
    return request.cmd == "svc" || request.cmd == "whoami";
}

namespace {

// Service handles are closed with CloseServiceHandle, not CloseHandle.
class ServiceHandle {
public:
    explicit ServiceHandle(SC_HANDLE h) : h_(h) {}
    ~ServiceHandle() {
        if (h_) CloseServiceHandle(h_);
    }
    ServiceHandle(const ServiceHandle&) = delete;
    ServiceHandle& operator=(const ServiceHandle&) = delete;
    SC_HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ != nullptr; }

private:
    SC_HANDLE h_;
};

// The words the Services console uses.
const char* stateName(DWORD state) {
    switch (state) {
        case SERVICE_STOPPED: return "Stopped";
        case SERVICE_START_PENDING: return "Starting";
        case SERVICE_STOP_PENDING: return "Stopping";
        case SERVICE_RUNNING: return "Running";
        case SERVICE_CONTINUE_PENDING: return "Resuming";
        case SERVICE_PAUSE_PENDING: return "Pausing";
        case SERVICE_PAUSED: return "Paused";
        default: return "-";
    }
}

std::string startName(SC_HANDLE service, DWORD startType) {
    switch (startType) {
        case SERVICE_AUTO_START: {
            SERVICE_DELAYED_AUTO_START_INFO delayed{};
            DWORD needed = 0;
            if (QueryServiceConfig2W(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO,
                                     reinterpret_cast<LPBYTE>(&delayed), sizeof(delayed), &needed) &&
                delayed.fDelayedAutostart) {
                return "Automatic (Delayed Start)";
            }
            return "Automatic";
        }
        case SERVICE_DEMAND_START: return "Manual";
        case SERVICE_DISABLED: return "Disabled";
        case SERVICE_BOOT_START: return "Boot";
        case SERVICE_SYSTEM_START: return "System";
        default: return "-";
    }
}

std::string row(const char* key, const std::string& value) {
    char text[700];
    std::snprintf(text, sizeof(text), "%-10s %s\n", key, value.c_str());
    return text;
}

Response svc(const Request& request) {
    std::string name = request.get("name");
    if (name.empty()) return Response::error(ErrorCode::BadRequest, "svc needs name=SERVICE, for example svc Spooler");

    // Connect and query only: AIOS never starts, stops or changes a service.
    trace::call("OpenSCManagerW");
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) return Response::error(ErrorCode::OsError, "Could not open the service manager", GetLastError());
    trace::call("OpenServiceW");
    ServiceHandle service(
        OpenServiceW(manager.get(), widen(name).c_str(), SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG));
    if (!service) {
        DWORD error = GetLastError();
        if (error == ERROR_SERVICE_DOES_NOT_EXIST) return Response::error(ErrorCode::NotFound, "No service named " + name);
        if (error == ERROR_ACCESS_DENIED) {
            return Response::error(ErrorCode::AccessDenied, "Windows refused access to " + name, error);
        }
        return Response::error(ErrorCode::OsError, "Could not open service " + name, error);
    }

    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    trace::call("QueryServiceStatusEx");
    if (!QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status),
                              sizeof(status), &needed)) {
        return Response::error(ErrorCode::OsError, "Could not read the state of " + name, GetLastError());
    }

    std::string display = "-", start = "-", logOn = "-", binary = "-";
    QueryServiceConfigW(service.get(), nullptr, 0, &needed);  // asks for the size first
    if (needed > 0) {
        std::vector<BYTE> buffer(needed);
        auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
        if (QueryServiceConfigW(service.get(), config, needed, &needed)) {
            if (config->lpDisplayName) display = narrow(config->lpDisplayName);
            if (config->lpServiceStartName) logOn = narrow(config->lpServiceStartName);
            if (config->lpBinaryPathName) binary = narrow(config->lpBinaryPathName);
            start = startName(service.get(), config->dwStartType);
        }
    }

    std::string body = row("name", name) + row("display", display) + row("status", stateName(status.dwCurrentState)) +
                       row("startup", start) + row("log on as", logOn) +
                       row("pid", status.dwProcessId ? std::to_string(status.dwProcessId) : "-") + row("binary", binary);
    return Response::ok(display + ": " + stateName(status.dwCurrentState), body);
}

// The worker's own access token: who it runs as, and with what rights.
Response whoami() {
    HANDLE raw = nullptr;
    trace::call("OpenProcessToken");
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return Response::error(ErrorCode::OsError, "Could not open the worker's access token", GetLastError());
    }
    Handle token(raw);

    trace::call("GetTokenInformation");
    std::string user = "-";
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    std::vector<BYTE> userBuffer(size ? size : 1);
    if (size && GetTokenInformation(token.get(), TokenUser, userBuffer.data(), size, &size)) {
        wchar_t name[256], domain[256];
        DWORD nameLen = 256, domainLen = 256;
        SID_NAME_USE use;
        if (LookupAccountSidW(nullptr, reinterpret_cast<TOKEN_USER*>(userBuffer.data())->User.Sid, name, &nameLen,
                              domain, &domainLen, &use)) {
            user = narrow(domain) + "\\" + narrow(name);
        }
    }

    TOKEN_ELEVATION elevation{};
    bool elevated = GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size) &&
                    elevation.TokenIsElevated;

    // Integrity level: the last sub-authority of the integrity SID (Low, Medium, High, System).
    std::string integrity = "-";
    size = 0;
    GetTokenInformation(token.get(), TokenIntegrityLevel, nullptr, 0, &size);
    std::vector<BYTE> levelBuffer(size ? size : 1);
    if (size && GetTokenInformation(token.get(), TokenIntegrityLevel, levelBuffer.data(), size, &size)) {
        PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(levelBuffer.data())->Label.Sid;
        DWORD level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        integrity = level >= SECURITY_MANDATORY_SYSTEM_RID   ? "System"
                    : level >= SECURITY_MANDATORY_HIGH_RID   ? "High"
                    : level >= SECURITY_MANDATORY_MEDIUM_RID ? "Medium"
                                                             : "Low";
    }

    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    std::string body = row("user", user) + row("elevated", elevated ? "yes" : "no") + row("integrity", integrity) +
                       row("pid", std::to_string(GetCurrentProcessId())) + row("session", std::to_string(session));
    return Response::ok("Worker runs as " + user + (elevated ? " (elevated)" : " (not elevated)"), body);
}

}  // namespace

void SystemInfo::handle(const Request& request, const Send& send, HANDLE) {
    if (request.cmd == "svc") send(svc(request));
    else send(whoami());
}
