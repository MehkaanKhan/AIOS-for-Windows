#include "monitor/monitor.h"

bool Monitor::canHandle(const Request& request) const {
    const std::string& c = request.cmd;
    return c == "cpu" || c == "mem" || c == "top" || c == "monitor";
}

// TODO (Abdullah): replace this placeholder with one function per command.
void Monitor::handle(const Request& request, const Send& send, HANDLE) {
    send(Response::error(ErrorCode::NotReady, request.cmd + " is not implemented yet"));
}
