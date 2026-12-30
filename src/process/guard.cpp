#include "process/guard.h"

#include <algorithm>
#include <cctype>

#include "process/process_list.h"

bool isCriticalName(const std::string& name) {
    // Ending any of these crashes Windows, logs the user out, or switches off protection.
    static const char* critical[] = {
        "system", "registry", "memory compression", "smss.exe", "csrss.exe", "wininit.exe",
        "winlogon.exe", "services.exe", "lsass.exe", "lsaiso.exe", "svchost.exe", "fontdrvhost.exe",
        "dwm.exe", "msmpeng.exe", "secure system",
    };
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::any_of(std::begin(critical), std::end(critical), [&](const char* c) { return lower == c; });
}

GuardDecision checkTarget(DWORD pid) {
    GuardDecision d;
    if (pid == 0 || pid == 4) {
        d.result = GuardResult::Protected;
        d.name = pid == 0 ? "System Idle Process" : "System";
        d.reason = "it is part of the Windows kernel";
        return d;
    }
    std::optional<ProcessEntry> entry = findProcess(pid);
    if (!entry) return d;  // NotFound
    d.name = entry->name;
    if (pid == GetCurrentProcessId()) {
        d.result = GuardResult::Protected;
        d.reason = "it is the AIOS worker itself";
    } else if (isCriticalName(entry->name)) {
        d.result = GuardResult::Protected;
        d.reason = "Windows needs it to keep running";
    } else {
        d.result = GuardResult::Allowed;
    }
    return d;
}
