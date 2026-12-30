#pragma once
#include "common/handle.h"
#include "common/types.h"
#include "ipc/pipe_io.h"

#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <thread>

struct PipeServerOptions {
    std::wstring name = kPipeName;
    DWORD requestTimeoutMs = 5000;  // a client that sends nothing is dropped
    DWORD writeTimeoutMs = 5000;    // so is a client that does not read its reply
};

// Accepts clients on a named pipe and runs one thread for each of them.
class PipeServer {
public:
    static constexpr int kMaxClients = 8;

    enum class After { Continue, StopServer };

    // Called on the client's own thread. It must send exactly one final reply (OK, ERR
    // or CONFIRM). StopServer sets the stop event once the client has read that reply.
    using Handler = std::function<After(const Request&, const Send&)>;

    PipeServer(HANDLE stopEvent, Handler handler, PipeServerOptions options = {});
    ~PipeServer();
    PipeServer(const PipeServer&) = delete;
    PipeServer& operator=(const PipeServer&) = delete;

    // Creates the pipe. Returns ERROR_ACCESS_DENIED if the name is already in use.
    DWORD open();
    void start();  // starts accepting clients
    void join();   // waits for all threads; set the stop event first

    int activeClients() const { return activeClients_; }
    unsigned long long requestsServed() const { return requestsServed_; }

private:
    struct Client {
        std::thread thread;
        std::atomic<bool> finished{false};
    };

    Handle createInstance(bool first);
    bool waitForSlot(DWORD timeoutMs);
    void listen();
    void addClient(std::list<Client>& clients, Handle pipe, unsigned long long request);
    void serve(HANDLE pipe);

    HANDLE stopEvent_;
    Handler handler_;
    PipeServerOptions options_;
    Handle slots_;  // counting semaphore: free client slots
    Handle first_;
    std::unique_ptr<void, HLOCAL (*)(HLOCAL)> security_{nullptr, LocalFree};
    std::thread listener_;
    std::atomic<int> activeClients_{0};
    std::atomic<unsigned long long> requestsServed_{0};
};
