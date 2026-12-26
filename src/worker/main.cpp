// aiosd.exe, the background worker. Normally launched by "aios start".
//   --pipe NAME   use another pipe name (for tests)
#include <cstdio>
#include <string>

#include "monitor/monitor.h"
#include "process/process_manager.h"
#include "process/system_info.h"
#include "worker/worker.h"

namespace {

Worker* g_worker = nullptr;

// Lets Ctrl+C stop the worker cleanly when it runs in a visible console.
BOOL WINAPI onConsoleEvent(DWORD) {
    if (g_worker) g_worker->requestStop();
    return TRUE;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    WorkerOptions options;
    for (int i = 1; i < argc; i += 2) {
        std::wstring name = argv[i];
        if (i + 1 < argc && name == L"--pipe") {
            options.pipeName = argv[i + 1];
        } else {
            std::fputs("usage: aiosd [--pipe NAME]\n", stderr);
            return ERROR_INVALID_PARAMETER;
        }
    }

    ProcessManager process;
    SystemInfo systemInfo;
    Monitor monitor;
    Worker worker({&process, &systemInfo, &monitor}, options);
    g_worker = &worker;
    SetConsoleCtrlHandler(onConsoleEvent, TRUE);

    DWORD error = worker.run();
    if (error == ERROR_ACCESS_DENIED) std::fputs("Another worker is already running\n", stderr);
    else if (error) std::fprintf(stderr, "The worker failed (Windows error %lu)\n", error);
    return static_cast<int>(error);
}
