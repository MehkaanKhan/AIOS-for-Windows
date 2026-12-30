#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "common/handle.h"
#include "process/control.h"
#include "process/guard.h"
#include "process/lab_sched.h"
#include "process/process_list.h"
#include "process/process_manager.h"
#include "process/system_info.h"

// Tests start, suspend and stop only test_child.exe, never another process.
namespace {

// A test_child started by this test. It is stopped when the object goes out of scope.
struct Child {
    Handle process;
    DWORD pid = 0;

    explicit Child(const std::string& args) {
        std::string line = std::string("\"") + TEST_CHILD + "\" " + args;
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi)) {
            CloseHandle(pi.hThread);
            process = Handle(pi.hProcess);
            pid = pi.dwProcessId;
        }
    }
    ~Child() {
        if (process) {
            TerminateProcess(process.get(), 0);
            WaitForSingleObject(process.get(), 5000);
        }
    }
};

// Runs one request and returns the last reply.
Response call(IModule& module, const Request& request) {
    Response last;
    module.handle(request, [&](const Response& r) { last = r; return true; }, nullptr);
    return last;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void testRouting() {
    ProcessManager m;
    CHECK(m.canHandle({"ps", {}}));
    CHECK(m.canHandle({"lab", {{"name", "sched"}}}));
    CHECK(!m.canHandle({"cpu", {}}));
    SystemInfo info;
    CHECK(info.canHandle({"whoami", {}}));
    CHECK(!info.canHandle({"ps", {}}));
}

void testPidParsing() {
    DWORD pid = 0;
    CHECK(parsePid("1234", pid) && pid == 1234);
    CHECK(parsePid("0", pid) && pid == 0);
    CHECK(!parsePid("", pid));
    CHECK(!parsePid("12a", pid));
    CHECK(!parsePid("-5", pid));
    CHECK(!parsePid("99999999999", pid));
}

// B1: a child we start shows up with this test as its parent, in ps, info and tree.
void testProcessTable() {
    Child child("sleep 20");
    CHECK(child.pid != 0);

    std::optional<ProcessEntry> entry = findProcess(child.pid);
    CHECK(entry.has_value());
    if (entry) {
        CHECK(entry->ppid == GetCurrentProcessId());
        CHECK(entry->name == "test_child.exe");
    }

    ProcessManager m;
    Response ps = call(m, {"ps", {}});
    CHECK(ps.status == Status::Ok);
    CHECK(contains(ps.body, " " + std::to_string(child.pid) + " "));

    Response info = call(m, {"info", {{"pid", std::to_string(child.pid)}}});
    CHECK(info.status == Status::Ok);
    CHECK(contains(info.body, "parent    " + std::to_string(GetCurrentProcessId())));
    CHECK(contains(info.body, "test_child.exe"));
    CHECK(contains(info.body, "priority  normal"));

    Response tree = call(m, {"tree", {{"pid", std::to_string(GetCurrentProcessId())}}});
    CHECK(tree.status == Status::Ok);
    CHECK(contains(tree.body, "  test_child.exe (" + std::to_string(child.pid) + ")"));  // indented under us

    std::optional<ProcessDetails> details = processDetails(child.pid);
    CHECK(details && details->ctime != 0);
}

void testInfoErrors() {
    ProcessManager m;
    CHECK(call(m, {"info", {}}).code == ErrorCode::BadRequest);
    CHECK(call(m, {"info", {{"pid", "abc"}}}).code == ErrorCode::BadRequest);
    // PIDs are multiples of 4 on Windows, so an odd one never exists.
    CHECK(call(m, {"info", {{"pid", "4294967295"}}}).code == ErrorCode::NotFound);
}

// Fields Windows refuses stay "-" instead of being left empty or made up. The System process
// (PID 4) has no image file, so at least its path is refused.
void testRefusedFieldsShowDash() {
    std::optional<ProcessDetails> system = processDetails(4);
    CHECK(system.has_value());
    if (system) {
        CHECK(system->path == "-");
        for (const std::string* field : {&system->path, &system->user, &system->priority, &system->started,
                                         &system->cpuTime, &system->memory}) {
            CHECK(!field->empty());
        }
    }
}

void testTreeFormat() {
    std::vector<ProcessEntry> list = {{10, 0, 1, "root.exe"}, {20, 10, 1, "child.exe"}, {30, 20, 1, "grand.exe"},
                                      {40, 999, 1, "orphan.exe"}};
    std::string all = formatTree(list, 0);
    CHECK(contains(all, "root.exe (10)\n  child.exe (20)\n    grand.exe (30)\n"));
    CHECK(contains(all, "orphan.exe (40)\n"));  // parent gone: starts its own tree
    CHECK(formatTree(list, 20) == "child.exe (20)\n  grand.exe (30)\n");
    // A reused PID can make two processes each other's parent: still printed once each.
    std::vector<ProcessEntry> loop = {{50, 60, 1, "a.exe"}, {60, 50, 1, "b.exe"}};
    CHECK(formatTree(loop, 50) == "a.exe (50)\n  b.exe (60)\n");
}

void testServices() {
    SystemInfo info;
    Response spooler = call(info, {"svc", {{"name", "Spooler"}}});
    CHECK(spooler.status == Status::Ok);
    CHECK(contains(spooler.body, "display    Print Spooler"));
    CHECK(contains(spooler.body, "status     "));
    CHECK(call(info, {"svc", {{"name", "NoSuchServiceAios"}}}).code == ErrorCode::NotFound);
    CHECK(call(info, {"svc", {}}).code == ErrorCode::BadRequest);
}

// whoami reports the same elevation as this process's own token (the test runs the module itself).
void testWhoami() {
    HANDLE raw = nullptr;
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw));
    Handle token(raw);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    CHECK(GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size));

    SystemInfo info;
    Response me = call(info, {"whoami", {}});
    CHECK(me.status == Status::Ok);
    CHECK(contains(me.body, elevation.TokenIsElevated ? "elevated   yes" : "elevated   no"));
    CHECK(contains(me.body, "pid        " + std::to_string(GetCurrentProcessId())));
}

// B2: run a child, then jobs shows its state and exit code.
Request runRequest(std::vector<std::string> args) {
    Request r{"run", {{"program", TEST_CHILD}}};
    for (const std::string& a : args) r.args.emplace("arg", a);
    return r;
}

void waitForExit(ProcessManager& m, DWORD pid) {
    for (int i = 0; i < 100; ++i) {
        std::optional<JobView> job = m.jobs().findByPid(pid);
        if (job && job->state == JobState::Exited) return;
        Sleep(50);
    }
}

DWORD pidFrom(const Response& r) {  // "Started job 1: ... (pid 1234)"
    size_t at = r.message.rfind("(pid ");
    return at == std::string::npos ? 0 : std::stoul(r.message.substr(at + 5));
}

void testRunAndJobs() {
    ProcessManager m;
    CHECK(call(m, {"jobs", {}}).message == "No jobs yet. Start one with run.");

    Response started = call(m, runRequest({"exit", "7"}));
    CHECK(started.status == Status::Ok);
    DWORD pid = pidFrom(started);
    CHECK(pid != 0);
    waitForExit(m, pid);
    std::optional<JobView> job = m.jobs().findByPid(pid);
    CHECK(job && job->state == JobState::Exited && job->exitCode == 7);

    Response sleeping = call(m, runRequest({"sleep", "20"}));
    DWORD sleeper = pidFrom(sleeping);
    Response jobs = call(m, {"jobs", {}});
    CHECK(jobs.status == Status::Ok);
    CHECK(contains(jobs.body, "exited         7"));  // state column, then the exit code
    CHECK(contains(jobs.body, "running"));
    std::optional<ProcessEntry> entry = findProcess(sleeper);
    CHECK(entry && entry->ppid == GetCurrentProcessId());  // the job is our child

    // Clean up: stop only the test_child we started.
    Handle h(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, sleeper));
    if (h) {
        TerminateProcess(h.get(), 0);
        WaitForSingleObject(h.get(), 5000);
    }
}

// The process is recorded before it may run, so even one that exits at once keeps its exit
// code. Without CREATE_SUSPENDED some of these would finish before being recorded.
void testExitCodeAlwaysRecorded() {
    ProcessManager m;
    std::vector<DWORD> pids;
    for (int i = 0; i < 10; ++i) pids.push_back(pidFrom(call(m, runRequest({"exit", "3"}))));
    for (DWORD pid : pids) {
        waitForExit(m, pid);
        std::optional<JobView> job = m.jobs().findByPid(pid);
        CHECK(job && job->state == JobState::Exited && job->exitCode == 3);
    }
}

// Several pipe threads run commands at once: the mutex keeps job ids unique and none lost.
void testConcurrentRuns() {
    ProcessManager m;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 3; ++i) {
                call(m, runRequest({"exit", "0"}));
                call(m, {"jobs", {}});
            }
        });
    }
    for (std::thread& t : threads) t.join();
    std::vector<JobView> list = m.jobs().list();
    CHECK(list.size() == 12);
    for (size_t i = 0; i < list.size(); ++i) CHECK(list[i].id == static_cast<int>(i) + 1);
}

void testRunErrors() {
    ProcessManager m;
    CHECK(call(m, {"run", {}}).code == ErrorCode::BadRequest);
    Response missing = call(m, {"run", {{"program", "C:\\no\\such\\program_aios.exe"}}});
    CHECK(missing.code == ErrorCode::NotFound);
    CHECK(missing.win32 != 0);

    // A batch file would run through cmd.exe, so it is refused and never becomes a job.
    { std::ofstream("aios_test.bat") << "@exit /b 9\n"; }
    CHECK(call(m, {"run", {{"program", ".\\aios_test.bat"}}}).code == ErrorCode::BadRequest);
    CHECK(m.jobs().list().empty());
    DeleteFileA("aios_test.bat");
}

// A long command must not cut off its row, or the next job would land on the same line.
void testLongJobRow() {
    std::string command = "a.exe " + std::string(2000, 'x');
    std::string table = formatJobs({{1, 100, 0, command, JobState::Running, 0}, {2, 104, 0, "b.exe", JobState::Running, 0}});
    CHECK(contains(table, command + "\n"));
    CHECK(contains(table, "\n  2     104  running"));
}

void testCommandLineQuoting() {
    CHECK(commandLine("a.exe", {"x", "two words"}) == L"a.exe x \"two words\"");
    CHECK(commandLine("a.exe", {"say \"hi\""}) == L"a.exe \"say \\\"hi\\\"\"");
    CHECK(commandLine("a.exe", {"C:\\dir with space\\"}) == L"a.exe \"C:\\dir with space\\\\\"");
    CHECK(commandLine("a.exe", {""}) == L"a.exe \"\"");
}

// B3: kill asks first, refuses protected processes before opening them, and refuses a PID that
// now belongs to a different process. Only test_child is ever actually killed.
bool alive(const Child& c) { return WaitForSingleObject(c.process.get(), 0) == WAIT_TIMEOUT; }

void testKillConfirmAndStale() {
    Child child("sleep 20");
    ProcessManager m;
    std::string pid = std::to_string(child.pid);

    Response ask = call(m, {"kill", {{"pid", pid}}});
    CHECK(ask.status == Status::Confirm);
    CHECK(ask.ctime != 0);
    CHECK(alive(child));  // the first request changes nothing

    Response stale = call(m, {"kill", {{"pid", pid}, {"confirm", "1"}, {"ctime", std::to_string(ask.ctime + 1)}}});
    CHECK(stale.code == ErrorCode::StaleTarget);
    CHECK(alive(child));

    CHECK(call(m, {"kill", {{"pid", pid}, {"confirm", "1"}}}).code == ErrorCode::BadRequest);  // no ctime
    CHECK(alive(child));

    Response done = call(m, {"kill", {{"pid", pid}, {"confirm", "1"}, {"ctime", std::to_string(ask.ctime)}}});
    CHECK(done.status == Status::Ok);
    CHECK(WaitForSingleObject(child.process.get(), 5000) == WAIT_OBJECT_0);
    DWORD code = 0;
    GetExitCodeProcess(child.process.get(), &code);
    CHECK(code == 1);
}

// These requests carry no confirm, so even a broken guard could not end anything: the worst
// it could return is CONFIRM. PROTECTED proves the guard answered first.
void testKillProtected() {
    ProcessManager m;
    for (const char* pid : {"0", "4"}) CHECK(call(m, {"kill", {{"pid", pid}}}).code == ErrorCode::Protected);
    CHECK(call(m, {"kill", {{"pid", std::to_string(GetCurrentProcessId())}}}).code == ErrorCode::Protected);
    // csrss and lsass refuse OpenProcess to normal users; PROTECTED (not ACCESS_DENIED) shows
    // the guard ran before OpenProcess.
    int checked = 0;
    for (const ProcessEntry& e : listProcesses()) {
        if (e.name == "csrss.exe" || e.name == "lsass.exe" || e.name == "winlogon.exe") {
            CHECK(call(m, {"kill", {{"pid", std::to_string(e.pid)}}}).code == ErrorCode::Protected);
            ++checked;
        }
    }
    CHECK(checked >= 2);
    CHECK(isCriticalName("CSRSS.EXE"));
    CHECK(!isCriticalName("test_child.exe"));
    CHECK(checkTarget(4).result == GuardResult::Protected);
}

void testKillErrors() {
    ProcessManager m;
    CHECK(call(m, {"kill", {}}).code == ErrorCode::BadRequest);
    CHECK(call(m, {"kill", {{"pid", "4294967295"}}}).code == ErrorCode::NotFound);
}

// B4: suspend and resume only AIOS jobs; a suspended job gets no CPU time.
unsigned long long processCpu(DWORD pid) {
    Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    FILETIME c, e, k, u;
    if (!h || !GetProcessTimes(h.get(), &c, &e, &k, &u)) return 0;
    auto t = [](const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return t(k) + t(u);
}

void testSuspendResume() {
    ProcessManager m;
    DWORD pid = pidFrom(call(m, runRequest({"spin", "15"})));
    CHECK(pid != 0);
    std::string p = std::to_string(pid);
    Sleep(300);

    CHECK(call(m, {"suspend", {{"pid", p}}}).status == Status::Ok);
    CHECK(m.jobs().findByPid(pid)->state == JobState::Suspended);
    CHECK(call(m, {"suspend", {{"pid", p}}}).code == ErrorCode::InvalidState);
    unsigned long long before = processCpu(pid);
    Sleep(800);
    CHECK(processCpu(pid) == before);  // suspended: not one tick of CPU

    CHECK(call(m, {"resume", {{"pid", p}}}).status == Status::Ok);
    CHECK(m.jobs().findByPid(pid)->state == JobState::Running);
    Sleep(500);
    CHECK(processCpu(pid) > before);  // running again
    CHECK(call(m, {"resume", {{"pid", p}}}).code == ErrorCode::InvalidState);

    // Not started by AIOS: refused, even though it is a harmless test_child.
    Child outsider("sleep 20");
    CHECK(call(m, {"suspend", {{"pid", std::to_string(outsider.pid)}}}).code == ErrorCode::NotManaged);
    CHECK(call(m, {"resume", {{"pid", std::to_string(outsider.pid)}}}).code == ErrorCode::NotManaged);
    CHECK(call(m, {"suspend", {}}).code == ErrorCode::BadRequest);

    Handle h(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid));
    if (h) {
        TerminateProcess(h.get(), 0);
        WaitForSingleObject(h.get(), 5000);
    }
    // It is still our job, but it has ended.
    CHECK(call(m, {"suspend", {{"pid", p}}}).code == ErrorCode::InvalidState);
    CHECK(call(m, {"resume", {{"pid", p}}}).code == ErrorCode::InvalidState);
}

// When the worker stops, a suspended job must continue instead of staying frozen.
void testStopResumesJobs() {
    ProcessManager m;
    DWORD pid = pidFrom(call(m, runRequest({"spin", "15"})));
    CHECK(pid != 0);
    Sleep(300);
    CHECK(call(m, {"suspend", {{"pid", std::to_string(pid)}}}).status == Status::Ok);
    unsigned long long before = processCpu(pid);
    m.stop();
    CHECK(m.jobs().findByPid(pid)->state == JobState::Running);
    Sleep(500);
    CHECK(processCpu(pid) > before);

    Handle h(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid));
    if (h) {
        TerminateProcess(h.get(), 0);
        WaitForSingleObject(h.get(), 5000);
    }
}

// priority: confirmed like kill, read back after each change, no real-time.
void testPriority() {
    Child child("sleep 20");
    ProcessManager m;
    std::string pid = std::to_string(child.pid);
    for (const char* level : {"below", "above", "idle", "normal"}) {
        Response ask = call(m, {"priority", {{"pid", pid}, {"level", level}}});
        CHECK(ask.status == Status::Confirm);
        Response done = call(m, {"priority", {{"pid", pid}, {"level", level}, {"confirm", "1"}, {"ctime", std::to_string(ask.ctime)}}});
        CHECK(done.status == Status::Ok);
        CHECK(contains(done.message, std::string("is now ") + level + " (read back"));
        CHECK(priorityName(GetPriorityClass(child.process.get())) == level);  // really changed
    }
    CHECK(call(m, {"priority", {{"pid", pid}, {"level", "realtime"}}}).code == ErrorCode::BadRequest);
    CHECK(call(m, {"priority", {{"pid", pid}, {"level", "fast"}}}).code == ErrorCode::BadRequest);
    CHECK(call(m, {"priority", {{"pid", "4"}, {"level", "high"}}}).code == ErrorCode::Protected);
    Response stale = call(m, {"priority", {{"pid", pid}, {"level", "high"}, {"confirm", "1"}, {"ctime", "1"}}});
    CHECK(stale.code == ErrorCode::StaleTarget);
    CHECK(call(m, {"priority", {{"pid", pid}, {"level", "high"}, {"confirm", "1"}}}).code == ErrorCode::BadRequest);  // no ctime
    CHECK(priorityName(GetPriorityClass(child.process.get())) == "normal");  // unchanged
}

// lab sched: equal priority shares one CPU 40-60%; unequal leaves the lower one under 10%.
void testSchedLab() {
    SchedResult r = runSchedLab(1500, nullptr);
    CHECK(r.ok);
    std::printf("lab sched: equal %.1f/%.1f, unequal %.1f/%.1f on CPU %d\n", r.equal.shareA, r.equal.shareB,
                r.unequal.shareA, r.unequal.shareB, r.cpu);
    CHECK(r.equal.shareA >= 40 && r.equal.shareA <= 60);
    CHECK(r.unequal.shareB < 10);
}

}  // namespace

int main() {
    CHECK(GetFileAttributesA(TEST_CHILD) != INVALID_FILE_ATTRIBUTES);
    testRouting();
    testPidParsing();
    testProcessTable();
    testInfoErrors();
    testRefusedFieldsShowDash();
    testTreeFormat();
    testServices();
    testWhoami();
    testRunAndJobs();
    testExitCodeAlwaysRecorded();
    testConcurrentRuns();
    testRunErrors();
    testLongJobRow();
    testCommandLineQuoting();
    testKillConfirmAndStale();
    testKillProtected();
    testKillErrors();
    testSuspendResume();
    testStopResumesJobs();
    testPriority();
    testSchedLab();
    return finish();
}
