#include "process/system_info.h"

bool SystemInfo::canHandle(const Request& request) const {
    return request.cmd == "svc" || request.cmd == "whoami";
}

// TODO (Baidar): replace this placeholder with one function per command.
void SystemInfo::handle(const Request& request, const Send& send, HANDLE) {
    send(Response::error(ErrorCode::NotReady, request.cmd + " is not implemented yet"));
}
