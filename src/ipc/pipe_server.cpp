#include "ipc/pipe_server.h"

#include <sddl.h>

#include <exception>
#include <system_error>
#include <vector>

#include "common/trace.h"
#include "ipc/message.h"

namespace {

// Builds a security descriptor whose access list contains only the current user.
DWORD currentUserOnly(PSECURITY_DESCRIPTOR* descriptor) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return GetLastError();
    Handle token(raw);

    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size)) {
        return GetLastError();
    }
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &sid)) {
        return GetLastError();
    }
    // D:P = access list that inherits nothing. A;;GA;;;SID = allow all access to SID.
    std::wstring sddl = std::wstring(L"D:P(A;;GA;;;") + sid + L")";
    LocalFree(sid);
    return ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                                descriptor, nullptr)
               ? 0
               : GetLastError();
}

}  // namespace

PipeServer::PipeServer(HANDLE stopEvent, Handler handler, PipeServerOptions options)
    : stopEvent_(stopEvent), handler_(std::move(handler)), options_(std::move(options)) {}

PipeServer::~PipeServer() {
    if (listener_.joinable()) {
        SetEvent(stopEvent_);
        listener_.join();
    }
}

DWORD PipeServer::open() {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (DWORD error = currentUserOnly(&descriptor)) return error;
    security_.reset(descriptor);

    // The first instance below takes one of the slots.
    slots_ = Handle(CreateSemaphoreW(nullptr, kMaxClients - 1, kMaxClients, nullptr));
    if (!slots_) return GetLastError();
    first_ = createInstance(true);
    return first_ ? 0 : GetLastError();
}

void PipeServer::start() {
    listener_ = std::thread([this] { listen(); });
}

void PipeServer::join() {
    if (listener_.joinable()) listener_.join();
}

Handle PipeServer::createInstance(bool first) {
    SECURITY_ATTRIBUTES attributes{sizeof attributes, security_.get(), FALSE};
    DWORD open = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first) open |= FILE_FLAG_FIRST_PIPE_INSTANCE;  // fail if the name exists
    return Handle(CreateNamedPipeW(
        options_.name.c_str(), open,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, kMaxClients, 4096,
        4096, 0, &attributes));
}

// Waits for a free slot or the stop event. The stop event is first in the array, so it
// wins if both are signalled.
bool PipeServer::waitForSlot(DWORD timeoutMs) {
    HANDLE events[] = {stopEvent_, slots_.get()};
    return WaitForMultipleObjects(2, events, FALSE, timeoutMs) == WAIT_OBJECT_0 + 1;
}

// Listener thread. Only this thread uses the list of clients, so it needs no lock.
void PipeServer::listen() {
    trace::ThreadRole role("listener");
    std::list<Client> clients;
    Handle pipe = std::move(first_);

    while (WaitForSingleObject(stopEvent_, 0) == WAIT_TIMEOUT) {
        if (!pipe) {
            trace::activity("waits for a free slot");
            if (!waitForSlot(INFINITE)) break;
            pipe = createInstance(false);
            if (!pipe) {  // for example out of memory: give the slot back, try again soon
                ReleaseSemaphore(slots_.get(), 1, nullptr);
                WaitForSingleObject(stopEvent_, 100);
                continue;
            }
        }
        trace::activity("waits for a client");
        DWORD error = connectClient(pipe.get(), stopEvent_);
        if (error == ERROR_OPERATION_ABORTED) break;
        unsigned long long request = 0;
        if (!error) {
            ULONG pid = 0;
            GetNamedPipeClientProcessId(pipe.get(), &pid);
            request = trace::newRequest();
            trace::noteFor(request, Step::Accept, std::to_string(pid));
        }

        // Create the next instance before serving this one. Otherwise the pipe name
        // could disappear for a moment and a new client would find no worker.
        Handle next;
        if (waitForSlot(0)) {
            next = createInstance(false);
            if (!next) ReleaseSemaphore(slots_.get(), 1, nullptr);
        }
        if (error) {  // the client left before we accepted it
            pipe.reset();
            ReleaseSemaphore(slots_.get(), 1, nullptr);
        } else {
            addClient(clients, std::move(pipe), request);
        }
        pipe = std::move(next);

        for (auto it = clients.begin(); it != clients.end();) {
            if (it->finished) {
                it->thread.join();
                it = clients.erase(it);
            } else {
                ++it;
            }
        }
    }
    pipe.reset();
    for (Client& client : clients) client.thread.join();
}

void PipeServer::addClient(std::list<Client>& clients, Handle pipe, unsigned long long request) {
    clients.emplace_back();
    Client& client = clients.back();
    auto shared = std::make_shared<Handle>(std::move(pipe));
    ++activeClients_;
    try {
        client.thread = std::thread([this, &client, shared, request] {
            trace::ThreadRole role("handler");
            trace::RequestScope scope(request);
            trace::note(Step::Thread);
            serve(shared->get());
            // Close the instance before giving back the slot, so that the listener
            // never tries to create a ninth instance.
            shared->reset();
            --activeClients_;
            ReleaseSemaphore(slots_.get(), 1, nullptr);
            trace::note(Step::Close);
            client.finished = true;
        });
    } catch (const std::system_error&) {  // Windows could not create a thread
        clients.pop_back();
        shared->reset();
        --activeClients_;
        ReleaseSemaphore(slots_.get(), 1, nullptr);
    }
}

// Handler thread: one request, its replies, then the connection ends.
void PipeServer::serve(HANDLE pipe) {
    Send send = [&](const Response& response) {
        for (const std::string& frame : encodeResponse(response)) {
            if (writeMessage(pipe, stopEvent_, options_.writeTimeoutMs, frame)) return false;
        }
        std::string result = toString(response.status);
        if (response.code != ErrorCode::Ok) result += std::string(" ") + toString(response.code);
        trace::note(Step::Reply, result);
        return true;
    };

    After after = After::Continue;
    std::string text;
    trace::activity("reads the request");
    DWORD error = readMessage(pipe, stopEvent_, options_.requestTimeoutMs, text);
    if (error && error != ERROR_BUFFER_OVERFLOW) return;  // silent, gone, or stopping

    trace::note(Step::Read, std::to_string(text.size()));
    trace::activity("handles a request");

    if (error) {
        send(Response::error(ErrorCode::TooLarge, "The request is larger than 64 KiB"));
    } else {
        Request request;
        std::string reason;
        ErrorCode code = decodeRequest(text, request, reason);
        if (code != ErrorCode::Ok) {
            send(Response::error(code, reason));
        } else {
            ++requestsServed_;
            trace::note(Step::Decode, request.cmd);
            try {
                after = handler_(request, send);
            } catch (const std::exception& e) {  // one bad request must not end the worker
                send(Response::error(ErrorCode::OsError, std::string("Internal error: ") + e.what()));
            }
        }
    }
    // Wait until the client has read the reply and closed its end.
    readMessage(pipe, stopEvent_, 1000, text);
    if (after == After::StopServer) SetEvent(stopEvent_);
}
