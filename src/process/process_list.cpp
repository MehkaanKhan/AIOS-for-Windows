#include "process/process_list.h"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

#include "common/handle.h"
#include "common/trace.h"

std::string narrow(const std::wstring& text) {
    if (text.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                   nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                        nullptr);
    return out;
}

std::wstring widen(const std::string& text) {
    if (text.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

bool parsePid(const std::string& text, DWORD& pid) {
    if (text.empty() || text.size() > 10) return false;
    unsigned long long value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value > 0xFFFFFFFFull) return false;
    pid = static_cast<DWORD>(value);
    return true;
}

std::vector<ProcessEntry> listProcesses() {
    std::vector<ProcessEntry> list;
    trace::call("CreateToolhelp32Snapshot");
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) return list;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL more = Process32FirstW(snapshot.get(), &pe); more; more = Process32NextW(snapshot.get(), &pe)) {
        list.push_back({pe.th32ProcessID, pe.th32ParentProcessID, pe.cntThreads, narrow(pe.szExeFile)});
    }
    return list;
}

std::optional<ProcessEntry> findProcess(DWORD pid) {
    for (const ProcessEntry& e : listProcesses()) {
        if (e.pid == pid) return e;
    }
    return std::nullopt;
}

unsigned long long creationTime(HANDLE process) {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

std::string priorityName(DWORD priorityClass) {
    switch (priorityClass) {
        case IDLE_PRIORITY_CLASS: return "idle";
        case BELOW_NORMAL_PRIORITY_CLASS: return "below";
        case NORMAL_PRIORITY_CLASS: return "normal";
        case ABOVE_NORMAL_PRIORITY_CLASS: return "above";
        case HIGH_PRIORITY_CLASS: return "high";
        case REALTIME_PRIORITY_CLASS: return "realtime";
        default: return "-";
    }
}

namespace {

unsigned long long ticks(const FILETIME& t) {
    return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

std::string localTime(const FILETIME& utc) {
    FILETIME local;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &st)) return "-";
    char text[32];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    return text;
}

// The account that owns the process, from its access token.
std::string tokenUser(HANDLE process) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return "-";
    Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (size == 0) return "-";
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size)) return "-";
    PSID sid = reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
    wchar_t name[256], domain[256];
    DWORD nameLen = 256, domainLen = 256;
    SID_NAME_USE use;
    if (!LookupAccountSidW(nullptr, sid, name, &nameLen, domain, &domainLen, &use)) return "-";
    return narrow(domain) + "\\" + narrow(name);
}

}  // namespace

std::optional<ProcessDetails> processDetails(DWORD pid) {
    std::optional<ProcessEntry> entry = findProcess(pid);
    if (!entry) return std::nullopt;
    ProcessDetails d;
    d.entry = *entry;

    // The least access that still answers these questions. Anything it does not allow stays "-".
    trace::call("OpenProcess");
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) return d;

    wchar_t path[MAX_PATH * 2];
    DWORD len = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(process.get(), 0, path, &len)) d.path = narrow(std::wstring(path, len));

    d.user = tokenUser(process.get());
    d.priority = priorityName(GetPriorityClass(process.get()));

    trace::call("GetProcessTimes");
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(process.get(), &created, &exited, &kernel, &user)) {
        d.ctime = ticks(created);
        d.started = localTime(created);
        char cpu[32];
        std::snprintf(cpu, sizeof(cpu), "%.2f s", (ticks(kernel) + ticks(user)) / 1e7);
        d.cpuTime = cpu;
    }

    trace::call("GetProcessMemoryInfo");
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(process.get(), &memory, sizeof(memory))) {
        char mem[32];
        std::snprintf(mem, sizeof(mem), "%.1f MB", memory.WorkingSetSize / (1024.0 * 1024.0));
        d.memory = mem;
    }
    return d;
}

std::string formatPs(std::vector<ProcessEntry> list) {
    std::sort(list.begin(), list.end(), [](const ProcessEntry& a, const ProcessEntry& b) { return a.pid < b.pid; });
    std::string out = "    PID   PPID  THR  NAME\n";
    char row[320];
    for (const ProcessEntry& e : list) {
        std::snprintf(row, sizeof(row), "%7lu %6lu %4lu  %s\n", e.pid, e.ppid, e.threads, e.name.c_str());
        out += row;
    }
    return out;
}

std::string formatInfo(const ProcessDetails& d) {
    const std::pair<const char*, std::string> fields[] = {
        {"pid", std::to_string(d.entry.pid)},
        {"parent", std::to_string(d.entry.ppid)},
        {"name", d.entry.name},
        {"path", d.path},
        {"user", d.user},
        {"priority", d.priority},
        {"threads", std::to_string(d.entry.threads)},
        {"started", d.started},
        {"cpu time", d.cpuTime},
        {"memory", d.memory},
    };
    std::string out;
    char row[600];
    for (const auto& [key, value] : fields) {
        std::snprintf(row, sizeof(row), "%-9s %s\n", key, value.c_str());
        out += row;
    }
    return out;
}

std::string formatTree(const std::vector<ProcessEntry>& list, DWORD root) {
    std::map<DWORD, const ProcessEntry*> byPid;
    std::map<DWORD, std::vector<const ProcessEntry*>> children;
    for (const ProcessEntry& e : list) byPid[e.pid] = &e;
    for (const ProcessEntry& e : list) {
        // A parent that has exited leaves an orphan; PID 0 is its own parent. Both start a tree.
        if (e.pid != e.ppid && byPid.count(e.ppid)) children[e.ppid].push_back(&e);
    }

    std::string out;
    std::set<DWORD> seen;  // a reused parent PID could make a loop; print each process once
    std::function<void(const ProcessEntry&, int)> print = [&](const ProcessEntry& e, int depth) {
        if (!seen.insert(e.pid).second) return;
        out += std::string(depth * 2, ' ') + e.name + " (" + std::to_string(e.pid) + ")\n";
        for (const ProcessEntry* child : children[e.pid]) print(*child, depth + 1);
    };

    if (root != 0) {
        auto it = byPid.find(root);
        if (it != byPid.end()) print(*it->second, 0);
        return out;
    }
    for (const ProcessEntry& e : list) {
        if (e.pid == e.ppid || !byPid.count(e.ppid)) print(e, 0);
    }
    return out;
}
