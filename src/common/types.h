// Shared contract between all modules. Change it only by team agreement.
#pragma once
#include <windows.h>

#include <functional>
#include <map>
#include <string>

enum class Status { Ok, Err, Confirm, More };

enum class ErrorCode {
    Ok, BadSyntax, BadRequest, TooLarge, UnknownCommand, NotFound, AccessDenied,
    Protected, NotManaged, InvalidState, StaleTarget, NotReady, Busy, Timeout,
    ShuttingDown, WorkerUnavailable, OsError
};

const char* toString(Status status);
const char* toString(ErrorCode code);

struct Request {
    std::string cmd;
    std::multimap<std::string, std::string> args;  // repeated keys keep their order

    // First value for a key, or the fallback if the key is absent.
    std::string get(const std::string& key, const std::string& fallback = "") const;
};

struct Response {
    Status status = Status::Ok;
    ErrorCode code = ErrorCode::Ok;
    DWORD win32 = 0;            // GetLastError() value when Windows refused, else 0
    std::string message;        // one line for the user
    std::string body;           // optional table or text
    unsigned long long ctime = 0;  // process creation time; used with Confirm

    static Response ok(std::string message, std::string body = "");
    static Response error(ErrorCode code, std::string message, DWORD win32 = 0);
    static Response confirm(std::string message, unsigned long long ctime);
};

// Sends one reply frame. Returns false if the client has gone: stop working then.
using Send = std::function<bool(const Response&)>;

// Implemented by ProcessManager, Monitor and SystemInfo.
// handle() is called from several threads at once, so protect shared data.
class IModule {
public:
    virtual ~IModule() = default;
    virtual void start(HANDLE /*stopEvent*/) {}  // create background threads here
    virtual void stop() {}                       // stopEvent is already set: join and clean up
    virtual bool canHandle(const Request& request) const = 0;
    virtual void handle(const Request& request, const Send& send, HANDLE stopEvent) = 0;
};
