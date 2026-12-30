// Records what the worker really does for each request, so that the dashboard can show it.
// Only the last kTraceCapacity steps are kept, and program arguments are never recorded.
#pragma once
#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

enum class Step { Accept, Thread, Read, Decode, Dispatch, Lock, Call, Reply, Log, Written, Close };

struct TraceEvent {
    unsigned long long seq = 0;      // increases by one for every event
    unsigned long long request = 0;  // which request this step belongs to
    Step step = Step::Accept;
    DWORD thread = 0;                // the thread that did it
    unsigned long long us = 0;       // time in microseconds, from a steady clock
    std::string detail;
};

struct ThreadInfo {
    DWORD id = 0;
    std::string role;
    std::string activity;
    unsigned long long cpuUs = 0;  // CPU time used so far
};

constexpr std::size_t kTraceCapacity = 512;

namespace trace {

// Every request gets a number when the listener accepts it.
unsigned long long newRequest();

// Says which request the current thread works on. 0 means none: nothing is recorded.
class RequestScope {
public:
    explicit RequestScope(unsigned long long request);
    ~RequestScope();
    RequestScope(const RequestScope&) = delete;
    RequestScope& operator=(const RequestScope&) = delete;

private:
    unsigned long long previous_;
};
unsigned long long currentRequest();

void note(Step step, const std::string& detail = "");
void noteFor(unsigned long long request, Step step, const std::string& detail = "");

// A Windows call or a mutex used for the current request. Repeats in a row count once.
void call(const char* function);
void lock(const char* mutex);

unsigned long long lastSeq();
std::vector<TraceEvent> since(unsigned long long seq);  // events after seq, oldest first

// Lists the current thread while the object exists.
class ThreadRole {
public:
    explicit ThreadRole(const char* role);
    ~ThreadRole();
    ThreadRole(const ThreadRole&) = delete;
    ThreadRole& operator=(const ThreadRole&) = delete;
};
void activity(const char* text);  // what the current thread is doing now
std::vector<ThreadInfo> threads();

// One event as one line of text, for sending it through the pipe.
std::string toLine(const TraceEvent& event);
bool fromLine(const std::string& line, TraceEvent& event);

}  // namespace trace
