// Starts the real aiosd.exe under a private pipe name.
#include "check.h"
#include "common/handle.h"
#include "ipc/pipe_client.h"
#include "ipc/worker_launcher.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

namespace {

const std::wstring kName =
    L"\\\\.\\pipe\\aios_worker_test_" + std::to_wstring(GetCurrentProcessId());

const std::filesystem::path kLog =
    std::filesystem::temp_directory_path() /
    ("aios_worker_test_" + std::to_string(GetCurrentProcessId()) + ".log");

Response start() { return startWorker(kName, kLog.wstring()); }

Response call(const std::string& cmd, std::multimap<std::string, std::string> args = {}) {
    Response last;
    sendRequest({cmd, std::move(args)}, [&](const Response& r) { last = r; return true; }, kName);
    return last;
}

DWORD pidFrom(const Response& response) {
    size_t at = response.body.find("pid ");
    return at == std::string::npos ? 0 : std::strtoul(response.body.c_str() + at + 4, nullptr, 10);
}

void lifecycle() {
    CHECK(call("status").code == ErrorCode::WorkerUnavailable);

    Response first = start();
    CHECK(first.status == Status::Ok);
    DWORD pid = pidFrom(first);
    CHECK(pid != 0 && pid != GetCurrentProcessId());
    Handle worker(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    CHECK(worker);

    CHECK(pidFrom(start()) == pid);  // a second start changes nothing

    Response status = call("status");
    CHECK(status.status == Status::Ok && pidFrom(status) == pid);
    CHECK(status.body.find("clients   1 ") != std::string::npos);
    // Served so far: status from the first start, from the second start, and this one.
    CHECK(status.body.find("requests  3\n") != std::string::npos);

    CHECK(call("nonsense").code == ErrorCode::UnknownCommand);
    CHECK(call("ps").code != ErrorCode::UnknownCommand);  // reaches the process module
    CHECK(call("whoami").code != ErrorCode::UnknownCommand);
    CHECK(call("cpu").code != ErrorCode::UnknownCommand);

    // Stop with a second client connected that says nothing.
    Handle idle(CreateFileW(kName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            0, nullptr));
    CHECK(idle);
    ULONGLONG begin = GetTickCount64();
    CHECK(call("stop").status == Status::Ok);
    CHECK(WaitForSingleObject(worker.get(), 5000) == WAIT_OBJECT_0);
    ULONGLONG took = GetTickCount64() - begin;
    std::printf("stopped in %llu ms\n", took);
    CHECK(took < 2000);
    DWORD code = 1;
    CHECK(GetExitCodeProcess(worker.get(), &code) && code == 0);
    CHECK(call("status").code == ErrorCode::WorkerUnavailable);
}

// Four terminals run "start" at the same moment: all must find the same worker.
void simultaneousStart() {
    DWORD pids[4] = {};
    std::vector<std::thread> threads;
    for (DWORD& pid : pids) threads.emplace_back([&pid] { pid = pidFrom(start()); });
    for (auto& thread : threads) thread.join();
    for (DWORD pid : pids) CHECK(pid != 0 && pid == pids[0]);
    Handle worker(OpenProcess(SYNCHRONIZE, FALSE, pids[0]));
    CHECK(call("stop").status == Status::Ok);
    CHECK(worker && WaitForSingleObject(worker.get(), 2000) == WAIT_OBJECT_0);
}

// Every action must be in the log after the worker has stopped, including the last ones.
void logContents() {
    std::filesystem::remove(kLog);
    DWORD pid = pidFrom(start());
    Handle worker(OpenProcess(SYNCHRONIZE, FALSE, pid));
    CHECK(worker);
    call("run", {{"program", "no-such-program.exe"}, {"arg", "secret"}});
    // PID 0 is never a real target, so these requests cannot affect any process.
    for (const char* cmd : {"kill", "suspend", "resume"}) call(cmd, {{"pid", "0"}});
    call("priority", {{"pid", "0"}, {"level", "low"}});
    call("nonsense");
    call("stop");
    CHECK(WaitForSingleObject(worker.get(), 2000) == WAIT_OBJECT_0);

    std::ifstream file(kLog);
    std::string log((std::istreambuf_iterator<char>(file)), {});
    for (const char* expected :
         {"worker started, pid=", "run program=no-such-program.exe -> ERR", "kill pid=0 -> ERR",
          "suspend pid=0 -> ERR", "resume pid=0 -> ERR", "priority pid=0 level=low -> ERR",
          "nonsense -> ERR UNKNOWN_COMMAND", "stop -> OK", "worker stopped"}) {
        if (log.find(expected) == std::string::npos) std::printf("missing: %s\n", expected);
        CHECK(log.find(expected) != std::string::npos);
    }
    CHECK(log.find("secret") == std::string::npos);
}

// The dashboard's stream shows the real steps of another client's request, in order.
void watchStream() {
    DWORD pid = pidFrom(start());
    Handle worker(OpenProcess(SYNCHRONIZE, FALSE, pid));
    std::string stream;
    bool asked = false;
    ULONGLONG end = GetTickCount64() + 5000;
    sendRequest({"watch", {}}, [&](const Response& r) {
        CHECK(r.status == Status::More);
        stream += r.body;
        if (!asked) {
            asked = true;
            CHECK(call("kill", {{"pid", "4"}}).code == ErrorCode::Protected);
        }
        // Stop when the logger has written the line and the handler has ended.
        bool complete = stream.find(" written ") != std::string::npos && stream.find(" close ") != std::string::npos;
        return !complete && GetTickCount64() < end;
    }, kName);
    std::size_t at = 0;
    for (const char* step : {" accept ", " thread ", " read ", " decode ", " dispatch ", " reply ", " log "}) {
        std::size_t found = stream.find(step, at);
        CHECK(found != std::string::npos);
        if (found == std::string::npos) std::printf("missing step: %s\n", step);
        else at = found;
    }
    CHECK(stream.find(" written ") != std::string::npos);
    CHECK(stream.find("ERR PROTECTED") != std::string::npos);
    CHECK(stream.find("OpenProcess") == std::string::npos);  // the guard answered first
    for (const char* role : {" main ", " listener ", " handler ", " sampler ", " logger "}) {
        CHECK(stream.find(role) != std::string::npos);
    }

    // A dashboard that stays connected must not prevent a stop.
    Response last;
    bool stopped = false;
    sendRequest({"watch", {}}, [&](const Response& r) {
        last = r;
        if (!stopped) {
            stopped = true;
            CHECK(call("stop").status == Status::Ok);
        }
        return true;
    }, kName);
    CHECK(last.code == ErrorCode::ShuttingDown);
    CHECK(WaitForSingleObject(worker.get(), 2000) == WAIT_OBJECT_0);
}

}  // namespace

int main() {
    watchStream();
    lifecycle();
    lifecycle();  // a stopped worker can be started again
    simultaneousStart();
    logContents();
    std::error_code ignored;
    std::filesystem::remove(kLog, ignored);
    return finish();
}
