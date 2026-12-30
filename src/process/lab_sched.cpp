#include "process/lab_sched.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

#include "common/handle.h"
#include "common/trace.h"

namespace {

std::atomic<bool> spinning{false};
std::mutex oneAtATime;  // the threads share one flag, so only one experiment may run

DWORD WINAPI spin(LPVOID) {
    while (spinning.load(std::memory_order_relaxed)) {
    }
    return 0;
}

unsigned long long cpuTicks(HANDLE thread) {
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) return 0;
    auto t = [](const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return t(kernel) + t(user);
}

const char* priorityWord(int p) {
    switch (p) {
        case THREAD_PRIORITY_LOWEST: return "lowest";
        case THREAD_PRIORITY_BELOW_NORMAL: return "below";
        case THREAD_PRIORITY_NORMAL: return "normal";
        case THREAD_PRIORITY_ABOVE_NORMAL: return "above";
        default: return "?";
    }
}

// One phase: both threads are created suspended, pinned to the same CPU and given their
// priority, then started together, so neither gets a head start.
bool phase(SchedPhase& p, int cpu, DWORD ms, HANDLE stopEvent, bool& stopped) {
    spinning = true;
    trace::call("CreateThread");
    Handle a(CreateThread(nullptr, 0, spin, nullptr, CREATE_SUSPENDED, nullptr));
    Handle b(CreateThread(nullptr, 0, spin, nullptr, CREATE_SUSPENDED, nullptr));
    if (!a || !b) {
        spinning = false;
        if (a) ResumeThread(a.get());
        if (b) ResumeThread(b.get());
        return false;
    }
    DWORD_PTR mask = DWORD_PTR(1) << cpu;
    trace::call("SetThreadAffinityMask");
    SetThreadAffinityMask(a.get(), mask);
    SetThreadAffinityMask(b.get(), mask);
    trace::call("SetThreadPriority");
    SetThreadPriority(a.get(), p.priorityA);
    SetThreadPriority(b.get(), p.priorityB);
    ResumeThread(a.get());
    ResumeThread(b.get());

    // Wait on the stop event, not Sleep, so a worker shutdown ends the experiment at once.
    stopped = stopEvent && WaitForSingleObject(stopEvent, ms) == WAIT_OBJECT_0;
    if (!stopEvent) Sleep(ms);
    spinning = false;
    HANDLE both[] = {a.get(), b.get()};
    WaitForMultipleObjects(2, both, TRUE, 5000);

    trace::call("GetThreadTimes");
    double ta = static_cast<double>(cpuTicks(a.get())), tb = static_cast<double>(cpuTicks(b.get()));
    if (ta + tb <= 0) return false;
    p.shareA = 100.0 * ta / (ta + tb);
    p.shareB = 100.0 * tb / (ta + tb);
    return true;
}

std::string row(const char* name, const SchedPhase& p) {
    char text[128];
    std::snprintf(text, sizeof(text), "%-8s  %-7s %5.1f%%     %-7s %5.1f%%\n", name, priorityWord(p.priorityA), p.shareA,
                  priorityWord(p.priorityB), p.shareB);
    return text;
}

}  // namespace

SchedResult runSchedLab(DWORD msPerPhase, HANDLE stopEvent) {
    SchedResult r;
    r.ms = msPerPhase;
    // The last CPU this process may use: both threads must compete for one core.
    DWORD_PTR processMask = 0, systemMask = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask);
    for (int i = 0; i < static_cast<int>(sizeof(DWORD_PTR) * 8); ++i) {
        if (processMask & (DWORD_PTR(1) << i)) r.cpu = i;
    }

    r.equal = {THREAD_PRIORITY_NORMAL, THREAD_PRIORITY_NORMAL};
    r.unequal = {THREAD_PRIORITY_NORMAL, THREAD_PRIORITY_LOWEST};
    // Short phases on purpose: after about 4 s Windows' balance set manager briefly boosts a
    // starving thread, which would hide the starvation this experiment is meant to show.
    r.ok = phase(r.equal, r.cpu, msPerPhase, stopEvent, r.stopped) && !r.stopped &&
           phase(r.unequal, r.cpu, msPerPhase, stopEvent, r.stopped) && !r.stopped;
    return r;
}

Response labSched(const Send& send, HANDLE stopEvent) {
    std::unique_lock<std::mutex> lock(oneAtATime, std::try_to_lock);
    if (!lock.owns_lock()) return Response::error(ErrorCode::Busy, "lab sched is already running; try again in a few seconds");
    const DWORD ms = 2000;
    Response start;
    start.status = Status::More;
    start.message = "Two threads spin on one CPU for 2 s at equal priority, then 2 s with one lower...";
    if (!send(start)) return Response::ok("");  // the client has gone

    SchedResult r = runSchedLab(ms, stopEvent);
    if (r.stopped) return Response::error(ErrorCode::ShuttingDown, "The worker is stopping; experiment ended");
    if (!r.ok) return Response::error(ErrorCode::OsError, "The experiment could not run", GetLastError());

    std::string body = "CPU " + std::to_string(r.cpu) + ", " + std::to_string(ms / 1000) + " s per phase\n" +
                       "phase     thread A          thread B\n" + row("equal", r.equal) + row("unequal", r.unequal);
    char message[160];
    std::snprintf(message, sizeof(message),
                  "Equal priority shared the CPU %.0f/%.0f; the lower one got %.1f%% while the higher one was ready",
                  r.equal.shareA, r.equal.shareB, r.unequal.shareB);
    return Response::ok(message, body);
}
