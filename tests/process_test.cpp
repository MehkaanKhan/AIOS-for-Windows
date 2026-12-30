#include <string>

#include "check.h"
#include "common/handle.h"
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
    return finish();
}
