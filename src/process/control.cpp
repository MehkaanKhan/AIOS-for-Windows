#include "process/control.h"

#include <tlhelp32.h>

#include <set>

#include "common/handle.h"
#include "common/trace.h"
#include "process/guard.h"
#include "process/process_list.h"

int suspendThreads(DWORD pid, bool suspend) {
    // Windows suspends threads, not processes: a process is suspended when all its threads are.
    // A second pass catches a thread the process created while the first pass was running.
    std::set<DWORD> done;
    trace::call("CreateToolhelp32Snapshot");
    for (int pass = 0; pass < 2; ++pass) {
        Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));
        if (!snapshot) break;
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        for (BOOL more = Thread32First(snapshot.get(), &te); more; more = Thread32Next(snapshot.get(), &te)) {
            if (te.th32OwnerProcessID != pid || done.count(te.th32ThreadID)) continue;
            Handle thread(OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID));
            if (!thread) continue;
            trace::call(suspend ? "SuspendThread" : "ResumeThread");
            DWORD result = suspend ? SuspendThread(thread.get()) : ResumeThread(thread.get());
            if (result != static_cast<DWORD>(-1)) done.insert(te.th32ThreadID);
        }
    }
    return static_cast<int>(done.size());
}

namespace {

Response changeJob(JobTable& jobs, const Request& request, bool suspend) {
    const char* verb = suspend ? "suspend" : "resume";
    DWORD pid = 0;
    if (!parsePid(request.get("pid"), pid)) {
        return Response::error(ErrorCode::BadRequest, std::string(verb) + " needs pid=NUMBER");
    }
    Response reply;
    // Under the job table's mutex: two requests cannot suspend and resume the same job at once.
    bool managed = jobs.withJob(pid, [&](HANDLE, bool& suspended) {
        if (suspended == suspend) {
            reply = Response::error(ErrorCode::InvalidState,
                                    "Job " + std::to_string(pid) + " is already " + (suspend ? "suspended" : "running"));
            return;
        }
        int threads = suspendThreads(pid, suspend);
        if (threads == 0) {
            reply = Response::error(ErrorCode::OsError, std::string("Could not ") + verb + " PID " + std::to_string(pid),
                                    GetLastError());
            return;
        }
        suspended = suspend;
        reply = Response::ok((suspend ? "Suspended PID " : "Resumed PID ") + std::to_string(pid) + " (" +
                             std::to_string(threads) + " threads)");
    });
    if (!managed) {
        if (jobs.findByPid(pid)) {  // our job, but it is no longer running
            return Response::error(ErrorCode::InvalidState, "Job " + std::to_string(pid) + " has already ended");
        }
        return Response::error(ErrorCode::NotManaged, "PID " + std::to_string(pid) +
                                                          " is not an AIOS job; only processes started with run can be " +
                                                          (suspend ? "suspended" : "resumed"));
    }
    return reply;
}

bool priorityClass(const std::string& level, DWORD& value) {
    if (level == "idle") value = IDLE_PRIORITY_CLASS;
    else if (level == "below") value = BELOW_NORMAL_PRIORITY_CLASS;
    else if (level == "normal") value = NORMAL_PRIORITY_CLASS;
    else if (level == "above") value = ABOVE_NORMAL_PRIORITY_CLASS;
    else if (level == "high") value = HIGH_PRIORITY_CLASS;
    else return false;
    return true;
}

}  // namespace

Response suspendJob(JobTable& jobs, const Request& request) { return changeJob(jobs, request, true); }
Response resumeJob(JobTable& jobs, const Request& request) { return changeJob(jobs, request, false); }

void resumeAllJobs(JobTable& jobs) {
    for (const JobView& job : jobs.list()) {
        if (job.state != JobState::Suspended) continue;
        jobs.withJob(job.pid, [&](HANDLE, bool& suspended) {
            if (suspended && suspendThreads(job.pid, false) > 0) suspended = false;
        });
    }
}

Response setPriority(const Request& request) {
    DWORD pid = 0;
    if (!parsePid(request.get("pid"), pid)) return Response::error(ErrorCode::BadRequest, "priority needs pid=NUMBER level=LEVEL");
    std::string level = request.get("level");
    if (level == "realtime") {
        return Response::error(ErrorCode::BadRequest, "Real-time is not offered: it can starve Windows itself. Use high.");
    }
    DWORD wanted = 0;
    if (!priorityClass(level, wanted)) {
        return Response::error(ErrorCode::BadRequest, "level must be idle, below, normal, above or high");
    }
    std::string target = "PID " + std::to_string(pid);

    GuardDecision guard = checkTarget(pid);  // before OpenProcess, as for kill
    if (guard.result == GuardResult::NotFound) return Response::error(ErrorCode::NotFound, "No process with " + target);
    if (guard.result == GuardResult::Protected) {
        return Response::error(ErrorCode::Protected, "Will not change " + guard.name + " (" + target + "): " + guard.reason);
    }

    trace::call("OpenProcess");
    Handle process(OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) {
        return Response::error(ErrorCode::AccessDenied, "Windows refused to let AIOS change " + guard.name, GetLastError());
    }
    unsigned long long ctime = creationTime(process.get());
    std::string now = priorityName(GetPriorityClass(process.get()));

    if (request.get("confirm") != "1") {
        return Response::confirm("Change " + guard.name + " (" + target + ") from " + now + " to " + level + "?", ctime);
    }
    std::string agreed = request.get("ctime");
    if (agreed.empty() || agreed.find_first_not_of("0123456789") != std::string::npos) {
        return Response::error(ErrorCode::BadRequest, "A confirmed priority needs the ctime from the CONFIRM reply");
    }
    if (agreed != std::to_string(ctime)) {
        return Response::error(ErrorCode::StaleTarget, target + " is now a different process; nothing was changed");
    }
    trace::call("SetPriorityClass");
    if (!SetPriorityClass(process.get(), wanted)) {
        return Response::error(ErrorCode::AccessDenied, "Windows refused to change the priority of " + guard.name, GetLastError());
    }
    // Read it back rather than assume: Windows may grant a different class than asked for.
    trace::call("GetPriorityClass");
    std::string result = priorityName(GetPriorityClass(process.get()));
    return Response::ok("Priority of " + guard.name + " (" + target + ") is now " + result + " (read back from Windows)");
}
