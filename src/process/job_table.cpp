#include "process/job_table.h"

#include <cstdio>
#include <cwchar>

#include "common/trace.h"
#include "process/process_list.h"

const char* toString(JobState state) {
    switch (state) {
        case JobState::Running: return "running";
        case JobState::Suspended: return "suspended";
        case JobState::Exited: return "exited";
    }
    return "-";
}

namespace {

// One argument, quoted only when needed. Backslashes are doubled only before a quote.
std::wstring quote(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        if (c == L'"') out.append(slashes * 2 + 1, L'\\');
        else out.append(slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');  // before the closing quote
    return out + L"\"";
}

// Full path of a program, found the way Windows searches (.exe is added if there is no
// extension). Returns 0, or the Windows error code.
DWORD findProgram(const std::wstring& program, std::wstring& path) {
    DWORD size = SearchPathW(nullptr, program.c_str(), L".exe", 0, nullptr, nullptr);
    if (size == 0) return GetLastError();
    path.resize(size);
    DWORD length = SearchPathW(nullptr, program.c_str(), L".exe", size, path.data(), nullptr);
    if (length == 0) return GetLastError();
    if (length >= size) return ERROR_FILE_NOT_FOUND;  // the search result changed in between
    path.resize(length);
    return 0;
}

bool isExe(const std::wstring& path) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".exe") == 0;
}

std::string exitText(DWORD code) {
    char text[16];
    // NTSTATUS-style codes (0xC000013A when a console is closed) read better in hex.
    std::snprintf(text, sizeof(text), code > 0x7FFFFFFF ? "0x%08lX" : "%lu", code);
    return text;
}

}  // namespace

std::wstring commandLine(const std::string& program, const std::vector<std::string>& args) {
    std::wstring line = quote(widen(program));
    for (const std::string& arg : args) line += L" " + quote(widen(arg));
    return line;
}

Response JobTable::run(const std::string& program, const std::vector<std::string>& args) {
    std::wstring path;
    if (DWORD error = findProgram(widen(program), path)) {
        return Response::error(ErrorCode::NotFound, "Program not found: " + program, error);
    }
    // CreateProcess would pass a .bat or .cmd file to cmd.exe, which reads its arguments as
    // shell text. Only .exe files are started, so no input ever reaches a shell.
    if (!isExe(path)) return Response::error(ErrorCode::BadRequest, "run starts only .exe files, not " + program);

    std::wstring line = commandLine(program, args);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // CREATE_NO_WINDOW: console programs run in the background; GUI programs still open normally.
    trace::call("CreateProcessW");
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return Response::error(ErrorCode::NotFound, "Program not found: " + program, error);
        }
        if (error == ERROR_ACCESS_DENIED || error == ERROR_ELEVATION_REQUIRED) {
            return Response::error(ErrorCode::AccessDenied, "Windows refused to start " + program, error);
        }
        return Response::error(ErrorCode::OsError, "Could not start " + program, error);
    }
    Handle thread(pi.hThread);

    int id;
    {
        trace::lock("job table");
        std::lock_guard<std::mutex> lock(mutex_);
        id = nextId_++;
        Job& job = jobs_[id];
        job.pid = pi.dwProcessId;
        job.ctime = creationTime(pi.hProcess);
        job.command = narrow(line);
        job.process = Handle(pi.hProcess);
    }

    // Only now may it run: it is already in the table.
    trace::call("ResumeThread");
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        DWORD error = GetLastError();
        trace::lock("job table");
        std::lock_guard<std::mutex> lock(mutex_);
        TerminateProcess(jobs_[id].process.get(), 1);  // never leave it stuck suspended
        return Response::error(ErrorCode::OsError, "Started " + program + " but could not resume it", error);
    }
    return Response::ok("Started job " + std::to_string(id) + ": " + program + " (pid " +
                        std::to_string(pi.dwProcessId) + ")");
}

JobView JobTable::view(int id, const Job& job) const {
    JobView v{id, job.pid, job.ctime, job.command, job.suspended ? JobState::Suspended : JobState::Running, 0};
    if (WaitForSingleObject(job.process.get(), 0) == WAIT_OBJECT_0) {
        v.state = JobState::Exited;
        GetExitCodeProcess(job.process.get(), &v.exitCode);
    }
    return v;
}

std::vector<JobView> JobTable::list() {
    trace::lock("job table");
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<JobView> out;
    for (const auto& [id, job] : jobs_) out.push_back(view(id, job));
    return out;
}

std::optional<JobView> JobTable::findByPid(DWORD pid) {
    trace::lock("job table");
    std::lock_guard<std::mutex> lock(mutex_);
    // Newest first: if an old job's PID was reused by a new job, the new one is meant.
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->second.pid == pid) return view(it->first, it->second);
    }
    return std::nullopt;
}

bool JobTable::withJob(DWORD pid, const std::function<void(HANDLE, bool&)>& fn) {
    trace::lock("job table");
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->second.pid == pid && WaitForSingleObject(it->second.process.get(), 0) == WAIT_TIMEOUT) {
            fn(it->second.process.get(), it->second.suspended);
            return true;
        }
    }
    return false;
}

std::string formatJobs(const std::vector<JobView>& jobs) {
    std::string out = "JOB     PID  STATE       EXIT  COMMAND\n";
    char row[64];
    for (const JobView& j : jobs) {
        std::string exit = j.state == JobState::Exited ? exitText(j.exitCode) : "-";
        std::snprintf(row, sizeof(row), "%3d %7lu  %-10s %5s  ", j.id, j.pid, toString(j.state), exit.c_str());
        out += row + j.command + "\n";  // added separately, because a command can be of any length
    }
    return out;
}
