// Processes started by AIOS (run), tracked in a job table.
#pragma once
#include <windows.h>

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/handle.h"
#include "common/types.h"

enum class JobState { Running, Suspended, Exited };

// A copy of one job, safe to use after the lock is released.
struct JobView {
    int id = 0;
    DWORD pid = 0;
    unsigned long long ctime = 0;  // with the PID, names exactly this process even after PID reuse
    std::string command;
    JobState state = JobState::Running;
    DWORD exitCode = 0;  // valid when state is Exited
};

const char* toString(JobState state);

class JobTable {
public:
    // Creates the process suspended, records it, then lets it run. Recording first means a
    // process that exits at once still has its exit code in the table.
    Response run(const std::string& program, const std::vector<std::string>& args);

    std::vector<JobView> list();
    std::optional<JobView> findByPid(DWORD pid);

    // Runs fn on the job's process handle while holding the table's mutex, so two requests
    // cannot change the same job at once. Returns false if the PID is not an AIOS job.
    bool withJob(DWORD pid, const std::function<void(HANDLE process, bool& suspended)>& fn);

private:
    struct Job {
        DWORD pid = 0;
        unsigned long long ctime = 0;
        std::string command;
        Handle process;  // kept open, so the exit code can be read after the process ends
        bool suspended = false;
    };

    JobView view(int id, const Job& job) const;  // call with mutex_ held

    std::mutex mutex_;  // guards jobs_ and nextId_; handle() runs on several pipe threads at once
    std::map<int, Job> jobs_;
    int nextId_ = 1;
};

// Builds one command line from separate arguments, quoting them the way the C runtime splits
// them again (CommandLineToArgvW rules).
std::wstring commandLine(const std::string& program, const std::vector<std::string>& args);
std::string formatJobs(const std::vector<JobView>& jobs);
