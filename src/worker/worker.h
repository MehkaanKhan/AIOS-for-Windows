#pragma once
#include "common/handle.h"
#include "common/types.h"
#include "ipc/pipe_server.h"

#include <string>
#include <vector>

struct WorkerOptions {
    std::wstring pipeName = kPipeName;
};

// The background process: owns the modules, the pipe server and the stop event.
class Worker {
public:
    Worker(std::vector<IModule*> modules, WorkerOptions options);

    // Serves clients until a stop is requested. Returns 0 or a Windows error code.
    DWORD run();
    void requestStop();

private:
    PipeServer::After dispatch(const Request& request, const Send& send);
    Response status() const;

    std::vector<IModule*> modules_;
    WorkerOptions options_;
    Handle stopEvent_;  // manual reset: stays set, so every waiting thread sees it
    PipeServer server_;
    ULONGLONG started_;
};
