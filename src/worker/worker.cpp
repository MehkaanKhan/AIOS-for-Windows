#include "worker/worker.h"

#include <utility>

#include "common/trace.h"

namespace {

// One log line: the command, the arguments that identify its target, and the result.
// Program arguments (arg) are left out, because they may contain private data.
std::string logLine(const Request& request, const Response& last, bool replied) {
    std::string line = request.cmd;
    for (const char* key : {"pid", "program", "level", "name", "confirm"}) {
        std::string value = request.get(key);
        if (!value.empty()) line += std::string(" ") + key + "=" + value;
    }
    if (!replied) return line + " -> no reply";
    line += std::string(" -> ") + toString(last.status);
    if (last.code != ErrorCode::Ok) line += std::string(" ") + toString(last.code);
    if (last.win32) line += " win32=" + std::to_string(last.win32);
    return line;
}

}  // namespace

Worker::Worker(std::vector<IModule*> modules, WorkerOptions options)
    : modules_(std::move(modules)),
      options_(std::move(options)),
      stopEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      logger_(options_.logPath),
      server_(stopEvent_.get(),
              [this](const Request& r, const Send& s) { return serve(r, s); },
              PipeServerOptions{options_.pipeName}),
      started_(GetTickCount64()) {}

DWORD Worker::run() {
    if (!stopEvent_) return ERROR_NOT_ENOUGH_MEMORY;
    trace::ThreadRole role("main");
    trace::activity("waits for stop event");
    // Owning the pipe name is what makes this the only worker, so do it first.
    if (DWORD error = server_.open()) return error;

    logger_.start();
    logger_.log("worker started, pid=" + std::to_string(GetCurrentProcessId()));
    for (IModule* module : modules_) module->start(stopEvent_.get());
    server_.start();

    WaitForSingleObject(stopEvent_.get(), INFINITE);

    // Handlers end first, so no request can use a module that has already stopped.
    // A handler that waits inside a module must therefore wake up on the stop event.
    server_.join();
    for (IModule* module : modules_) module->stop();
    logger_.log("worker stopped");
    logger_.stop();  // last, so that everything above can still be logged
    return 0;
}

void Worker::requestStop() { SetEvent(stopEvent_.get()); }

// Handles one request and logs its last reply.
PipeServer::After Worker::serve(const Request& request, const Send& send) {
    Response last;
    bool replied = false;
    Send recorded = [&](const Response& response) {
        last.status = response.status;
        last.code = response.code;
        last.win32 = response.win32;
        replied = true;
        return send(response);
    };
    try {
        PipeServer::After after = dispatch(request, recorded);
        logger_.log(logLine(request, last, replied));
        return after;
    } catch (const std::exception& e) {
        logger_.log(request.cmd + " -> internal error: " + e.what());
        throw;  // the pipe server tells the client
    }
}

PipeServer::After Worker::dispatch(const Request& request, const Send& send) {
    trace::note(Step::Dispatch);
    if (request.cmd == "watch") {
        watch(send);
        return PipeServer::After::Continue;
    }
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

// Streams live data to the dashboard until it leaves or the worker stops. Each line of the
// body starts with a letter: E = trace event, T = thread, S = value, P = busy process,
// J = job, A = any process of the PC.
void Worker::watch(const Send& send) {
    trace::RequestScope quiet(0);  // do not trace the stream itself
    trace::activity("feeds a dashboard");
    unsigned long long seq = trace::lastSeq();
    ULONGLONG nextSnapshot = 0;
    unsigned long long snapshots = 0;
    do {
        Response update;
        update.status = Status::More;
        for (const TraceEvent& event : trace::since(seq)) {
            seq = event.seq;
            update.body += "E " + trace::toLine(event) + "\n";
        }
        ULONGLONG now = GetTickCount64();
        if (now >= nextSnapshot) {
            update.body += snapshot(snapshots++ % 4 == 0);
            nextSnapshot = now + 500;
        }
        if (!update.body.empty() && !send(update)) return;
    } while (WaitForSingleObject(stopEvent_.get(), 50) == WAIT_TIMEOUT);
    send(Response::error(ErrorCode::ShuttingDown, "The worker is stopping"));
}

std::string Worker::snapshot(bool everyProcess) {
    std::string text = "S pid " + std::to_string(GetCurrentProcessId()) +
                       "\nS uptime " + std::to_string((GetTickCount64() - started_) / 1000) +
                       "\nS clients " + std::to_string(server_.activeClients()) +
                       "\nS requests " + std::to_string(server_.requestsServed()) + "\n";
    for (const ThreadInfo& t : trace::threads()) {
        text += "T " + std::to_string(t.id) + " " + t.role + " " + std::to_string(t.cpuUs) + " " +
                t.activity + "\n";
    }
    // The same answers that a user gets, so the modules need no extra code for the dashboard.
    auto ask = [&](const Request& request) {
        Response reply;
        for (IModule* module : modules_) {
            if (!module->canHandle(request)) continue;
            module->handle(request, [&](const Response& r) { reply = r; return true; }, stopEvent_.get());
            break;
        }
        return reply;
    };
    auto addLines = [&](const char* prefix, const std::string& body) {
        std::size_t start = body.find('\n') + 1;  // skip the heading
        while (start != 0 && start < body.size()) {
            std::size_t end = body.find('\n', start);
            if (end == std::string::npos) end = body.size();
            text += prefix + body.substr(start, end - start) + "\n";
            start = end + 1;
        }
    };
    text += "S cpu " + ask({"cpu", {}}).message + "\nS mem " + ask({"mem", {}}).message + "\n";
    addLines("P ", ask({"top", {{"count", "8"}}}).body);
    addLines("J ", ask({"jobs", {}}).body);
    if (everyProcess) addLines("A ", ask({"ps", {}}).body);
    return text;
}

Response Worker::status() const {
    ULONGLONG seconds = (GetTickCount64() - started_) / 1000;
    std::string pid = std::to_string(GetCurrentProcessId());
    return Response::ok("The worker is running (PID " + pid + ")",
                        "pid       " + pid +
                        "\nuptime    " + std::to_string(seconds) + " s" +
                        "\nclients   " + std::to_string(server_.activeClients()) +
                        " (this one included)" +
                        "\nrequests  " + std::to_string(server_.requestsServed()) +
                        "\nlog lost  " + std::to_string(logger_.dropped()) + " entries\n");
}
