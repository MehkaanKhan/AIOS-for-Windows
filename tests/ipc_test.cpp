// Runs a real pipe server inside the test, under a private pipe name.
#include "check.h"
#include "ipc/message.h"
#include "ipc/pipe_client.h"
#include "ipc/pipe_server.h"

#include <aclapi.h>

#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {

const std::wstring kName = L"\\\\.\\pipe\\aios_test_" + std::to_wstring(GetCurrentProcessId());

// Test commands: echo, big, hold (until released), stream (until the client leaves),
// throw and stop.
struct TestServer {
    Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle release{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle streamEnded{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::unique_ptr<PipeServer> server;

    TestServer() {
        PipeServerOptions options;
        options.name = kName;
        options.requestTimeoutMs = 500;
        server = std::make_unique<PipeServer>(
            stop.get(), [this](const Request& r, const Send& s) { return handle(r, s); }, options);
        CHECK(server->open() == 0);
        server->start();
    }
    PipeServer::After handle(const Request& request, const Send& send) {
        if (request.cmd == "throw") throw std::runtime_error("test");
        if (request.cmd == "hold") {
            HANDLE events[] = {stop.get(), release.get()};
            WaitForMultipleObjects(2, events, FALSE, INFINITE);
        }
        if (request.cmd == "stream") {
            Response part;
            part.status = Status::More;
            while (send(part)) Sleep(5);
            SetEvent(streamEnded.get());
            return PipeServer::After::Continue;
        }
        send(Response::ok(request.get("text"),
                          request.cmd == "big" ? std::string(300000, 'b') : ""));
        return request.cmd == "stop" ? PipeServer::After::StopServer : PipeServer::After::Continue;
    }
    ULONGLONG shutDown() {
        ULONGLONG begin = GetTickCount64();
        SetEvent(stop.get());
        server->join();
        return GetTickCount64() - begin;
    }
    bool waitForClients(int count) {
        for (int i = 0; i < 300 && server->activeClients() != count; ++i) Sleep(10);
        return server->activeClients() == count;
    }
};

Response call(const Request& request) {
    Response last;
    std::string body;
    sendRequest(request, [&](const Response& r) { last = r; body += r.body; return true; }, kName);
    last.body = body;
    return last;
}

// Connects without the client library, to send whatever we like.
Handle rawConnect() {
    Handle pipe;
    for (int i = 0; i < 100 && !pipe; ++i) {  // briefly busy between two instances
        pipe = Handle(CreateFileW(kName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
        if (!pipe) Sleep(10);
    }
    CHECK(pipe);
    DWORD mode = PIPE_READMODE_MESSAGE;
    CHECK(SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr));
    return pipe;
}

ErrorCode rawCall(const std::string& text) {
    Handle pipe = rawConnect();
    DWORD bytes = 0;
    char buffer[4096];
    Response response;
    CHECK(WriteFile(pipe.get(), text.data(), static_cast<DWORD>(text.size()), &bytes, nullptr));
    CHECK(ReadFile(pipe.get(), buffer, sizeof buffer, &bytes, nullptr));
    CHECK(decodeResponse(std::string(buffer, bytes), response));
    return response.code;
}

void noWorker() { CHECK(call({"echo", {}}).code == ErrorCode::WorkerUnavailable); }

void manyClients() {
    TestServer t;
    std::atomic<int> correct{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < PipeServer::kMaxClients; ++i) {
        threads.emplace_back([&, i] {
            for (int k = 0; k < 100; ++k) {
                std::string text = std::to_string(i) + ":" + std::to_string(k);
                Response r = call({"echo", {{"text", text}}});
                if (r.status == Status::Ok && r.message == text) ++correct;
            }
        });
    }
    for (auto& thread : threads) thread.join();
    CHECK(correct == PipeServer::kMaxClients * 100);
    CHECK(t.server->requestsServed() == PipeServer::kMaxClients * 100);
    CHECK(call({"big", {}}).body == std::string(300000, 'b'));  // several frames
    CHECK(t.shutDown() < 2000);
}

void ninthClientIsBusy() {
    TestServer t;
    std::atomic<int> correct{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < PipeServer::kMaxClients; ++i) {
        threads.emplace_back([&] { if (call({"hold", {}}).status == Status::Ok) ++correct; });
    }
    CHECK(t.waitForClients(PipeServer::kMaxClients));
    CHECK(call({"echo", {}}).code == ErrorCode::Busy);
    // A client that is already waiting gets the first slot that becomes free.
    std::thread waiting([&] { if (call({"echo", {}}).status == Status::Ok) ++correct; });
    Sleep(100);
    SetEvent(t.release.get());
    waiting.join();
    for (auto& thread : threads) thread.join();
    CHECK(correct == PipeServer::kMaxClients + 1);
}

void badClients() {
    TestServer t;
    CHECK(rawCall("hello") == ErrorCode::BadRequest);
    CHECK(rawCall("v=1\ncmd=echo\ntext=" + std::string(kMaxMessage, 'a')) == ErrorCode::TooLarge);
    CHECK(rawCall("v=1\ncmd=echo\ntext=" + std::string(1000000, 'a')) == ErrorCode::TooLarge);
    CHECK(call({"throw", {}}).code == ErrorCode::OsError);

    // Leaves without sending anything, and leaves without reading the reply.
    rawConnect();
    {
        Handle pipe = rawConnect();
        DWORD bytes = 0;
        const char text[] = "v=1\ncmd=big\n";
        CHECK(WriteFile(pipe.get(), text, sizeof text - 1, &bytes, nullptr));
    }
    // Leaves in the middle of a stream: the module must notice.
    int frames = 0;
    sendRequest({"stream", {}}, [&](const Response&) { return ++frames < 3; }, kName);
    CHECK(frames == 3);
    CHECK(WaitForSingleObject(t.streamEnded.get(), 2000) == WAIT_OBJECT_0);

    // Says nothing: dropped after the request timeout, while others are served.
    Handle silent = rawConnect();
    ULONGLONG begin = GetTickCount64();
    CHECK(call({"echo", {{"text", "ok"}}}).message == "ok");
    char c;
    DWORD bytes = 0;
    CHECK(!ReadFile(silent.get(), &c, 1, &bytes, nullptr) && GetLastError() == ERROR_BROKEN_PIPE);
    ULONGLONG waited = GetTickCount64() - begin;
    CHECK(waited >= 350 && waited < 1500);
    CHECK(PipeServerOptions().requestTimeoutMs == 5000);  // the limit used by the real worker
    CHECK(t.waitForClients(0));
}

void security() {
    TestServer t;
    // A second server cannot take the same name.
    PipeServerOptions options;
    options.name = kName;
    PipeServer second(t.stop.get(), nullptr, options);
    CHECK(second.open() == ERROR_ACCESS_DENIED);

    // The access list has exactly one entry: the current user.
    Handle pipe = rawConnect();
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    CHECK(GetSecurityInfo(pipe.get(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                          &acl, nullptr, &descriptor) == ERROR_SUCCESS);
    CHECK(acl && acl->AceCount == 1);
    HANDLE raw = nullptr;
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw));
    Handle token(raw);
    BYTE user[256];
    DWORD size = 0;
    CHECK(GetTokenInformation(token.get(), TokenUser, user, sizeof user, &size));
    ACCESS_ALLOWED_ACE* ace = nullptr;
    if (acl && GetAce(acl, 0, reinterpret_cast<void**>(&ace))) {
        CHECK(ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE);
        CHECK(EqualSid(&ace->SidStart, reinterpret_cast<TOKEN_USER*>(user)->User.Sid));
    }
    LocalFree(descriptor);
}

void shutdown() {
    {   // An idle client and a busy handler must not delay the stop.
        TestServer t;
        Handle idle = rawConnect();
        ErrorCode code = ErrorCode::Ok;
        std::thread streaming([&] { code = call({"stream", {}}).code; });
        CHECK(t.waitForClients(2));
        CHECK(t.shutDown() < 2000);
        streaming.join();
        CHECK(code == ErrorCode::ShuttingDown);
    }
    {   // The client that asks for the stop still gets its reply.
        TestServer t;
        CHECK(call({"stop", {{"text", "bye"}}}).message == "bye");
        CHECK(WaitForSingleObject(t.stop.get(), 1500) == WAIT_OBJECT_0);
        CHECK(t.shutDown() < 2000);
    }
    noWorker();
}

void noHandleLeak() {
    TestServer t;
    auto handles = [] {
        DWORD count = 0;
        GetProcessHandleCount(GetCurrentProcess(), &count);
        return static_cast<int>(count);
    };
    for (int i = 0; i < 100; ++i) call({"echo", {}});
    int before = handles();
    for (int i = 0; i < 1000; ++i) call({"echo", {}});
    int after = handles();
    std::printf("handles before %d, after 1000 requests %d\n", before, after);
    CHECK(after - before < 20);
}

}  // namespace

int main() {
    noWorker();
    manyClients();
    ninthClientIsBusy();
    badClients();
    security();
    shutdown();
    noHandleLeak();
    return finish();
}
