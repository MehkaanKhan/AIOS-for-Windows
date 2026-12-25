#include "monitor/lab_pagefault.h"

#include <psapi.h>

#include <cstdio>
#include <memory>

namespace {

struct FreePages {
    void operator()(char* p) const { VirtualFree(p, 0, MEM_RELEASE); }
};

DWORD readCounters(PROCESS_MEMORY_COUNTERS& counters) {
    counters.cb = sizeof(counters);
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? 0 : GetLastError();
}

void touchEveryPage(char* memory) {
    volatile char* p = memory;  // volatile: the compiler must not remove the writes
    for (std::size_t i = 0; i < kLabPages; ++i) p[i * kLabPageSize] = 1;
}

}  // namespace

DWORD measurePageFaults(std::vector<PageFaultStep>& steps) {
    steps.clear();
    steps.reserve(5);  // allocate now, so that it causes no faults while measuring

    PROCESS_MEMORY_COUNTERS counters{};
    if (DWORD error = readCounters(counters)) return error;
    DWORD before = counters.PageFaultCount;
    steps.push_back({"Start", 0, counters.WorkingSetSize});

    auto record = [&](const char* name) -> DWORD {
        if (DWORD error = readCounters(counters)) return error;
        steps.push_back({name, counters.PageFaultCount - before, counters.WorkingSetSize});
        // Read again, so that the faults of recording a step are not counted in the next.
        if (DWORD error = readCounters(counters)) return error;
        before = counters.PageFaultCount;
        return 0;
    };

    std::unique_ptr<char, FreePages> memory(static_cast<char*>(
        VirtualAlloc(nullptr, kLabPages * kLabPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)));
    if (!memory) return GetLastError();
    if (DWORD error = record("Commit 64 MB")) return error;

    touchEveryPage(memory.get());
    if (DWORD error = record("First touch")) return error;

    touchEveryPage(memory.get());
    if (DWORD error = record("Second touch")) return error;

    if (!EmptyWorkingSet(GetCurrentProcess())) return GetLastError();
    touchEveryPage(memory.get());
    return record("Touch after emptying");
}

Response labPageFault() {
    std::vector<PageFaultStep> steps;
    if (DWORD error = measurePageFaults(steps)) {
        return Response::error(ErrorCode::OsError, "The page fault experiment failed", error);
    }
    char line[128];
    std::snprintf(line, sizeof(line), "%-22s %12s %15s\n", "Step", "Page faults", "Working set");
    std::string body = line;
    for (const PageFaultStep& step : steps) {
        std::snprintf(line, sizeof(line), "%-22s %12lu %12.1f MB\n", step.name, step.newFaults,
                      static_cast<double>(step.workingSet) / (1024.0 * 1024.0));
        body += line;
    }
    body += "Page faults are soft and hard faults together: Windows does not separate them here.\n";
    return Response::ok("Demand paging: 64 MB is " + std::to_string(kLabPages) + " pages of 4 KiB", body);
}
