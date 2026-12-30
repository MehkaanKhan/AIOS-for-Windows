#include "process/process_manager.h"

#include "process/process_list.h"

bool ProcessManager::canHandle(const Request& request) const {
    const std::string& c = request.cmd;
    return c == "ps" || c == "info" || c == "tree" || c == "run" || c == "jobs" || c == "kill" ||
           c == "suspend" || c == "resume" || c == "priority" ||
           (c == "lab" && request.get("name") == "sched");
}

namespace {

Response ps() {
    std::vector<ProcessEntry> list = listProcesses();
    if (list.empty()) return Response::error(ErrorCode::OsError, "Could not read the process list", GetLastError());
    std::string message = std::to_string(list.size()) + " processes";
    return Response::ok(message, formatPs(std::move(list)));
}

Response info(const Request& request) {
    DWORD pid = 0;
    if (!parsePid(request.get("pid"), pid)) return Response::error(ErrorCode::BadRequest, "info needs pid=NUMBER");
    std::optional<ProcessDetails> details = processDetails(pid);
    if (!details) return Response::error(ErrorCode::NotFound, "No process with PID " + std::to_string(pid));
    return Response::ok(details->entry.name + " (" + std::to_string(pid) + ")", formatInfo(*details));
}

Response tree(const Request& request) {
    DWORD root = 0;
    std::string pidText = request.get("pid");
    if (!pidText.empty() && !parsePid(pidText, root)) {
        return Response::error(ErrorCode::BadRequest, "tree takes an optional pid=NUMBER");
    }
    std::vector<ProcessEntry> list = listProcesses();
    std::string body = formatTree(list, root);
    if (body.empty()) return Response::error(ErrorCode::NotFound, "No process with PID " + std::to_string(root));
    return Response::ok(root ? "Process tree under " + std::to_string(root) : "Process tree", body);
}

}  // namespace

void ProcessManager::handle(const Request& request, const Send& send, HANDLE) {
    const std::string& c = request.cmd;
    if (c == "ps") send(ps());
    else if (c == "info") send(info(request));
    else if (c == "tree") send(tree(request));
    else send(Response::error(ErrorCode::NotReady, request.cmd + " is not implemented yet"));
}
