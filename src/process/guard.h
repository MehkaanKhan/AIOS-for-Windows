// Protection: which processes AIOS must never terminate or change.
#pragma once
#include <windows.h>

#include <string>

enum class GuardResult { Allowed, Protected, NotFound };

struct GuardDecision {
    GuardResult result = GuardResult::NotFound;
    std::string name;    // image name from the snapshot
    std::string reason;  // why it is protected
};

// Decides from the process snapshot alone, before any OpenProcess, so a protected process is
// never even opened. Protected: PID 0 and 4, the worker itself, and processes Windows needs to
// keep running (csrss, lsass, services, winlogon and others).
GuardDecision checkTarget(DWORD pid);
bool isCriticalName(const std::string& name);
