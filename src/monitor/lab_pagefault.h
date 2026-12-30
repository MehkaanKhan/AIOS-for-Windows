// Demand paging experiment: committed memory gets RAM only when it is touched.
#pragma once
#include <vector>

#include "common/types.h"

constexpr std::size_t kLabPageSize = 4096;
constexpr std::size_t kLabPages = 16384;  // 64 MB

struct PageFaultStep {
    const char* name;
    DWORD newFaults;         // page faults during this step
    std::size_t workingSet;  // bytes in RAM after this step
};

// Runs the steps in the calling process. Returns 0, or the Windows error code.
DWORD measurePageFaults(std::vector<PageFaultStep>& steps);

// lab pagefault: runs the experiment and formats the result. Called by the client.
Response labPageFault();
