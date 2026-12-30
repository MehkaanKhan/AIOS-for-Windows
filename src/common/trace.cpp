#include "common/trace.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>
#include <sstream>

#include "common/handle.h"

namespace {

const char* const kStepNames[] = {"accept", "thread", "read", "decode", "dispatch", "lock",
                                  "call", "reply", "log", "written", "close"};

struct Store {
    std::mutex mutex;  // protects everything below; held only for short copies
    std::deque<TraceEvent> events;
    std::vector<ThreadInfo> threads;
    unsigned long long lastSeq = 0;
    unsigned long long lastRequest = 0;
};

Store& store() {
    static Store s;
    return s;
}

// Each thread has its own copy of these, so they need no lock.
thread_local unsigned long long current = 0;
thread_local std::string lastUse;

unsigned long long nowUs() {
    return static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void noteOnce(Step step, const char* name) {
    if (current == 0 || lastUse == name) return;
    lastUse = name;
    trace::note(step, name);
}

}  // namespace

namespace trace {

unsigned long long newRequest() {
    std::lock_guard<std::mutex> lock(store().mutex);
    return ++store().lastRequest;
}

RequestScope::RequestScope(unsigned long long request) : previous_(current) {
    current = request;
    lastUse.clear();
}

RequestScope::~RequestScope() { current = previous_; }

unsigned long long currentRequest() { return current; }

void note(Step step, const std::string& detail) { noteFor(current, step, detail); }

void noteFor(unsigned long long request, Step step, const std::string& detail) {
    if (request == 0) return;
    TraceEvent event{0, request, step, GetCurrentThreadId(), nowUs(), detail};
    std::lock_guard<std::mutex> lock(store().mutex);
    event.seq = ++store().lastSeq;
    store().events.push_back(std::move(event));
    if (store().events.size() > kTraceCapacity) store().events.pop_front();
}

void call(const char* function) { noteOnce(Step::Call, function); }
void lock(const char* mutex) { noteOnce(Step::Lock, mutex); }

unsigned long long lastSeq() {
    std::lock_guard<std::mutex> lock(store().mutex);
    return store().lastSeq;
}

std::vector<TraceEvent> since(unsigned long long seq) {
    std::vector<TraceEvent> result;
    std::lock_guard<std::mutex> lock(store().mutex);
    for (const TraceEvent& event : store().events) {
        if (event.seq > seq) result.push_back(event);
    }
    return result;
}

ThreadRole::ThreadRole(const char* role) {
    std::lock_guard<std::mutex> lock(store().mutex);
    store().threads.push_back({GetCurrentThreadId(), role, "", 0});
}

ThreadRole::~ThreadRole() {
    DWORD id = GetCurrentThreadId();
    std::lock_guard<std::mutex> lock(store().mutex);
    auto& list = store().threads;
    list.erase(std::remove_if(list.begin(), list.end(), [id](const ThreadInfo& t) { return t.id == id; }),
               list.end());
}

void activity(const char* text) {
    DWORD id = GetCurrentThreadId();
    std::lock_guard<std::mutex> lock(store().mutex);
    for (ThreadInfo& t : store().threads) {
        if (t.id == id) t.activity = text;
    }
}

std::vector<ThreadInfo> threads() {
    std::vector<ThreadInfo> list;
    {
        std::lock_guard<std::mutex> lock(store().mutex);
        list = store().threads;
    }
    for (ThreadInfo& t : list) {
        Handle thread(OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t.id));
        FILETIME created, exited, kernel, user;
        if (!thread || !GetThreadTimes(thread.get(), &created, &exited, &kernel, &user)) continue;
        auto ticks = [](const FILETIME& f) {
            return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
        };
        t.cpuUs = (ticks(kernel) + ticks(user)) / 10;
    }
    return list;
}

std::string toLine(const TraceEvent& e) {
    return std::to_string(e.seq) + " " + std::to_string(e.request) + " " +
           kStepNames[static_cast<int>(e.step)] + " " + std::to_string(e.thread) + " " +
           std::to_string(e.us) + " " + e.detail;
}

bool fromLine(const std::string& line, TraceEvent& event) {
    std::istringstream in(line);
    TraceEvent e;
    std::string step;
    if (!(in >> e.seq >> e.request >> step >> e.thread >> e.us)) return false;
    auto found = std::find(std::begin(kStepNames), std::end(kStepNames), step);
    if (found == std::end(kStepNames)) return false;
    e.step = static_cast<Step>(found - std::begin(kStepNames));
    in.get();  // the space before the detail
    std::getline(in, e.detail);
    event = std::move(e);
    return true;
}

}  // namespace trace
