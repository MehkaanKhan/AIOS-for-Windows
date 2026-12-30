// Read-only view of the process table: ps, info and tree.
#pragma once
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

// One row of the process table, from a Toolhelp snapshot. The snapshot needs no access to each
// process, so every process is listed, even the ones Windows will not let us open.
struct ProcessEntry {
    DWORD pid = 0;
    DWORD ppid = 0;  // parent when this process was created; that parent may have exited since
    DWORD threads = 0;
    std::string name;
};

// What info shows: the PCB-like fields Windows exposes. Fields Windows refuses to give us
// (protected processes, other users' processes when not elevated) stay "-".
struct ProcessDetails {
    ProcessEntry entry;
    std::string path = "-";
    std::string user = "-";
    std::string priority = "-";
    std::string started = "-";
    std::string cpuTime = "-";
    std::string memory = "-";
    unsigned long long ctime = 0;  // creation time as FILETIME ticks, 0 when unknown
};

std::vector<ProcessEntry> listProcesses();
std::optional<ProcessEntry> findProcess(DWORD pid);  // from the snapshot only, no OpenProcess
std::optional<ProcessDetails> processDetails(DWORD pid);

// Creation time of an open process as FILETIME ticks, 0 on failure. A PID can be reused after a
// process exits, but (PID, creation time) names exactly one process.
unsigned long long creationTime(HANDLE process);
std::string priorityName(DWORD priorityClass);

std::string formatPs(std::vector<ProcessEntry> list);
std::string formatInfo(const ProcessDetails& details);
// root 0 prints every tree; otherwise only the subtree under root.
std::string formatTree(const std::vector<ProcessEntry>& list, DWORD root);

bool parsePid(const std::string& text, DWORD& pid);
std::string narrow(const std::wstring& text);  // UTF-16 -> UTF-8
std::wstring widen(const std::string& text);   // UTF-8 -> UTF-16
