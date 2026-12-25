// CPU time and memory of every process, and the ranking used by top.
#pragma once
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

struct ProcessSample {
    DWORD pid = 0;
    std::string name;
    bool readable = false;  // false: Windows did not let us open it, so the rest is unknown
    unsigned long long ctime = 0;    // creation time; with the PID it identifies one process
    unsigned long long cpuTime = 0;  // kernel + user, in 100 ns units
    unsigned long long workingSet = 0;    // bytes currently in RAM
    unsigned long long privateBytes = 0;  // committed bytes that are not shared
    DWORD pageFaults = 0;                 // soft and hard faults together
};

struct ProcessSnapshot {
    unsigned long long time = 0;  // when it was taken, in 100 ns units of a steady clock
    std::vector<ProcessSample> processes;
};

struct ProcessUsage {
    ProcessSample process;
    std::optional<double> cpu;  // percent of all processors; empty if unknown
};

// Returns 0, or the Windows error code.
DWORD takeProcessSnapshot(ProcessSnapshot& snapshot);

enum class SortKey { Cpu, Memory };

// All processes of the newer snapshot, highest first. Unknown values come last.
std::vector<ProcessUsage> rankProcesses(const ProcessSnapshot& older, const ProcessSnapshot& newer,
                                        unsigned processors, SortKey key);
