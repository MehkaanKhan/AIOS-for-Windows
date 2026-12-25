#include "process/process_manager.h"

bool ProcessManager::canHandle(const Request& request) const {
    const std::string& c = request.cmd;
    return c == "ps" || c == "info" || c == "tree" || c == "run" || c == "jobs" || c == "kill" ||
           c == "suspend" || c == "resume" || c == "priority" ||
           (c == "lab" && request.get("name") == "sched");
}

// TODO (Baidar): replace this placeholder with one function per command.
void ProcessManager::handle(const Request& request, const Send& send, HANDLE) {
    send(Response::error(ErrorCode::NotReady, request.cmd + " is not implemented yet"));
}
