#include "monitor/process_usage.h"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <ratio>
#include <utility>

#include "common/handle.h"

namespace {

unsigned long long toNumber(const FILETIME& t) {
    return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

std::string toUtf8(const wchar_t* text) {
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return "";
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();  // the terminating zero
    return result;
}

void readUsage(ProcessSample& p) {
    // The least access that is enough for both calls below.
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid));
    if (!process) return;
    FILETIME created, exited, kernel, user;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!GetProcessTimes(process.get(), &created, &exited, &kernel, &user)) return;
    if (!GetProcessMemoryInfo(process.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                              sizeof(memory))) return;
    p.ctime = toNumber(created);
    p.cpuTime = toNumber(kernel) + toNumber(user);
    p.workingSet = memory.WorkingSetSize;
    p.privateBytes = memory.PrivateUsage;
    p.pageFaults = memory.PageFaultCount;
    p.readable = true;
}

}  // namespace

DWORD takeProcessSnapshot(ProcessSnapshot& snapshot) {
    using Ticks = std::chrono::duration<unsigned long long, std::ratio<1, 10000000>>;
    snapshot.time = std::chrono::duration_cast<Ticks>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    snapshot.processes.clear();

    // The Toolhelp list includes the names of processes that we may not open.
    Handle list(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!list) return GetLastError();
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(list.get(), &entry)) return GetLastError();
    do {
        if (entry.th32ProcessID == 0) continue;  // the idle process only stands for unused CPU time
        ProcessSample p;
        p.pid = entry.th32ProcessID;
        p.name = toUtf8(entry.szExeFile);
        readUsage(p);
        snapshot.processes.push_back(std::move(p));
    } while (Process32NextW(list.get(), &entry));
    return 0;
}

std::vector<ProcessUsage> rankProcesses(const ProcessSnapshot& older, const ProcessSnapshot& newer,
                                        unsigned processors, SortKey key) {
    // Matching on the creation time too means a reused PID is not compared
    // with the process that had the number before.
    std::map<std::pair<DWORD, unsigned long long>, unsigned long long> before;
    for (const ProcessSample& p : older.processes) {
        if (p.readable) before[{p.pid, p.ctime}] = p.cpuTime;
    }
    double capacity = newer.time > older.time
        ? static_cast<double>(newer.time - older.time) * processors : 0;

    std::vector<ProcessUsage> result;
    result.reserve(newer.processes.size());
    for (const ProcessSample& p : newer.processes) {
        ProcessUsage usage{p, std::nullopt};
        auto it = p.readable ? before.find({p.pid, p.ctime}) : before.end();
        if (it != before.end() && p.cpuTime >= it->second && capacity > 0) {
            usage.cpu = 100.0 * static_cast<double>(p.cpuTime - it->second) / capacity;
        }
        result.push_back(std::move(usage));
    }
    std::stable_sort(result.begin(), result.end(), [key](const ProcessUsage& a, const ProcessUsage& b) {
        if (a.process.readable != b.process.readable) return a.process.readable;
        if (key == SortKey::Memory) return a.process.workingSet > b.process.workingSet;
        return a.cpu > b.cpu;  // an empty optional is below every number
    });
    return result;
}
