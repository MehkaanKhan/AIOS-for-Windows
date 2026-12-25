#include "common/types.h"

#include <utility>

const char* toString(Status status) {
    switch (status) {
        case Status::Ok: return "OK";
        case Status::Err: return "ERR";
        case Status::Confirm: return "CONFIRM";
        case Status::More: return "MORE";
    }
    return "ERR";
}

const char* toString(ErrorCode code) {
    switch (code) {
        case ErrorCode::Ok: return "OK";
        case ErrorCode::BadSyntax: return "BAD_SYNTAX";
        case ErrorCode::BadRequest: return "BAD_REQUEST";
        case ErrorCode::TooLarge: return "TOO_LARGE";
        case ErrorCode::UnknownCommand: return "UNKNOWN_COMMAND";
        case ErrorCode::NotFound: return "NOT_FOUND";
        case ErrorCode::AccessDenied: return "ACCESS_DENIED";
        case ErrorCode::Protected: return "PROTECTED";
        case ErrorCode::NotManaged: return "NOT_MANAGED";
        case ErrorCode::InvalidState: return "INVALID_STATE";
        case ErrorCode::StaleTarget: return "STALE_TARGET";
        case ErrorCode::NotReady: return "NOT_READY";
        case ErrorCode::Busy: return "BUSY";
        case ErrorCode::Timeout: return "TIMEOUT";
        case ErrorCode::ShuttingDown: return "SHUTTING_DOWN";
        case ErrorCode::WorkerUnavailable: return "WORKER_UNAVAILABLE";
        case ErrorCode::OsError: return "OS_ERROR";
    }
    return "OS_ERROR";
}

std::string Request::get(const std::string& key, const std::string& fallback) const {
    auto it = args.lower_bound(key);
    return it != args.end() && it->first == key ? it->second : fallback;
}

Response Response::ok(std::string message, std::string body) {
    Response r;
    r.message = std::move(message);
    r.body = std::move(body);
    return r;
}

Response Response::error(ErrorCode code, std::string message, DWORD win32) {
    Response r;
    r.status = Status::Err;
    r.code = code;
    r.win32 = win32;
    r.message = std::move(message);
    return r;
}

Response Response::confirm(std::string message, unsigned long long ctime) {
    Response r;
    r.status = Status::Confirm;
    r.message = std::move(message);
    r.ctime = ctime;
    return r;
}
