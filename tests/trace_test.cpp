#include <thread>
#include <vector>

#include "check.h"
#include "common/trace.h"

static void testEvents() {
    unsigned long long before = trace::lastSeq();
    trace::note(Step::Read, "ignored");  // no request: nothing is recorded
    CHECK(trace::lastSeq() == before);

    unsigned long long id = trace::newRequest();
    {
        trace::RequestScope scope(id);
        trace::note(Step::Decode, "kill");
        trace::call("OpenProcess");
        trace::call("OpenProcess");  // a repeat counts once
        trace::call("TerminateProcess");
        {
            trace::RequestScope quiet(0);
            trace::call("Hidden");
        }
        CHECK(trace::currentRequest() == id);
    }
    CHECK(trace::currentRequest() == 0);
    std::vector<TraceEvent> events = trace::since(before);
    CHECK(events.size() == 3);
    if (events.size() != 3) return;
    CHECK(events[0].detail == "kill" && events[0].request == id);
    CHECK(events[1].step == Step::Call && events[1].detail == "OpenProcess");
    CHECK(events[2].detail == "TerminateProcess");
    CHECK(events[0].us <= events[2].us && events[0].thread == GetCurrentThreadId());
}

static void testText() {
    TraceEvent e{7, 3, Step::Reply, 42, 1000, "ERR PROTECTED"}, copy;
    CHECK(trace::fromLine(trace::toLine(e), copy));
    CHECK(copy.seq == 7 && copy.request == 3 && copy.step == Step::Reply && copy.thread == 42);
    CHECK(copy.us == 1000 && copy.detail == "ERR PROTECTED");
    CHECK(trace::fromLine("1 2 close 3 4 ", copy) && copy.detail.empty());
    CHECK(!trace::fromLine("1 2 nonsense 3 4 x", copy));
    CHECK(!trace::fromLine("", copy));
}

// Many threads record at once: every event gets its own number and memory stays bounded.
static void testThreads() {
    unsigned long long before = trace::lastSeq();
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([] {
            trace::ThreadRole role("handler");
            trace::RequestScope scope(trace::newRequest());
            for (int i = 0; i < 1000; ++i) trace::note(Step::Read, "x");
        });
    }
    for (std::thread& t : threads) t.join();
    CHECK(trace::lastSeq() == before + 8000);
    std::vector<TraceEvent> events = trace::since(0);
    CHECK(events.size() == kTraceCapacity);
    for (std::size_t i = 1; i < events.size(); ++i) CHECK(events[i].seq == events[i - 1].seq + 1);
    CHECK(trace::threads().empty());  // ended threads are no longer listed

    trace::ThreadRole role("main");
    trace::activity("testing");
    CHECK(trace::threads().size() == 1 && trace::threads()[0].activity == "testing");
}

int main() {
    testEvents();
    testText();
    testThreads();
    return finish();
}
