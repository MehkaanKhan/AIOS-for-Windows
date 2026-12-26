#include "worker/worker.h"

#include <utility>

Worker::Worker(std::vector<IModule*> modules, WorkerOptions options)
    : modules_(std::move(modules)),
      options_(std::move(options)),
      stopEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      server_(stopEvent_.get(),
              [this](const Request& r, const Send& s) { return dispatch(r, s); },
              PipeServerOptions{options_.pipeName}),
      started_(GetTickCount64()) {}

DWORD Worker::run() {
    if (!stopEvent_) return ERROR_NOT_ENOUGH_MEMORY;
    // Owning the pipe name is what makes this the only worker, so do it first.
    if (DWORD error = server_.open()) return error;

    for (IModule* module : modules_) module->start(stopEvent_.get());
    server_.start();

    WaitForSingleObject(stopEvent_.get(), INFINITE);

    // Handlers end first, so no request can use a module that has already stopped.
    // A handler that waits inside a module must therefore wake up on the stop event.
    server_.join();
    for (IModule* module : modules_) module->stop();
    return 0;
}

void Worker::requestStop() { SetEvent(stopEvent_.get()); }

PipeServer::After Worker::dispatch(const Request& request, const Send& send) {
    if (request.cmd == "status") {
        send(status());
        return PipeServer::After::Continue;
    }
    if (request.cmd == "stop") {
        send(Response::ok("The worker is stopping"));
        return PipeServer::After::StopServer;
    }
    for (IModule* module : modules_) {
        if (module->canHandle(request)) {
            module->handle(request, send, stopEvent_.get());
            return PipeServer::After::Continue;
        }
    }
    send(Response::error(ErrorCode::UnknownCommand, "Unknown command: " + request.cmd));
    return PipeServer::After::Continue;
}

Response Worker::status() const {
    ULONGLONG seconds = (GetTickCount64() - started_) / 1000;
    std::string pid = std::to_string(GetCurrentProcessId());
    return Response::ok("The worker is running (PID " + pid + ")",
                        "pid       " + pid +
                        "\nuptime    " + std::to_string(seconds) + " s" +
                        "\nclients   " + std::to_string(server_.activeClients()) +
                        " (this one included)" +
                        "\nrequests  " + std::to_string(server_.requestsServed()) + "\n");
}
