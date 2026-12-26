// Starts the real aiosd.exe under a private pipe name.
#include "check.h"
#include "common/handle.h"
#include "ipc/pipe_client.h"
#include "ipc/worker_launcher.h"

#include <cstdlib>
#include <thread>
#include <vector>

namespace {

const std::wstring kName =
    L"\\\\.\\pipe\\aios_worker_test_" + std::to_wstring(GetCurrentProcessId());

Response call(const std::string& cmd) {
    Response last;
    sendRequest({cmd, {}}, [&](const Response& r) { last = r; return true; }, kName);
    return last;
}

DWORD pidFrom(const Response& response) {
    size_t at = response.body.find("pid ");
    return at == std::string::npos ? 0 : std::strtoul(response.body.c_str() + at + 4, nullptr, 10);
}

void lifecycle() {
    CHECK(call("status").code == ErrorCode::WorkerUnavailable);

    Response first = startWorker(kName);
    CHECK(first.status == Status::Ok);
    DWORD pid = pidFrom(first);
    CHECK(pid != 0 && pid != GetCurrentProcessId());
    Handle worker(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    CHECK(worker);

    CHECK(pidFrom(startWorker(kName)) == pid);  // a second start changes nothing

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
    for (DWORD& pid : pids) threads.emplace_back([&pid] { pid = pidFrom(startWorker(kName)); });
    for (auto& thread : threads) thread.join();
    for (DWORD pid : pids) CHECK(pid != 0 && pid == pids[0]);
    Handle worker(OpenProcess(SYNCHRONIZE, FALSE, pids[0]));
    CHECK(call("stop").status == Status::Ok);
    CHECK(worker && WaitForSingleObject(worker.get(), 2000) == WAIT_OBJECT_0);
}

}  // namespace

int main() {
    lifecycle();
    lifecycle();  // a stopped worker can be started again
    simultaneousStart();
    return finish();
}
