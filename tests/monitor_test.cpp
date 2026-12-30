#include <cmath>

#include "check.h"
#include "common/handle.h"
#include "monitor/monitor.h"
#include "monitor/ring_buffer.h"
#include "monitor/sampler.h"

static void testRingBuffer() {
    RingBuffer<int, 3> buffer;
    CHECK(buffer.size() == 0);

    buffer.push(1);
    buffer.push(2);
    CHECK(buffer.size() == 2);
    CHECK(buffer.fromNewest(0) == 2);
    CHECK(buffer.fromNewest(1) == 1);

    buffer.push(3);
    CHECK(buffer.size() == 3);
    CHECK(buffer.fromNewest(2) == 1);

    buffer.push(4);  // full: overwrites 1
    CHECK(buffer.size() == 3);
    CHECK(buffer.fromNewest(0) == 4);
    CHECK(buffer.fromNewest(1) == 3);
    CHECK(buffer.fromNewest(2) == 2);

    RingBuffer<int, Sampler::kCapacity> samples;
    for (int i = 0; i < 200; ++i) samples.push(i);
    CHECK(samples.size() == 60);
    CHECK(samples.fromNewest(0) == 199);
    CHECK(samples.fromNewest(59) == 140);
}

static void testCpuFormula() {
    auto isClose = [](double a, double b) { return std::fabs(a - b) < 0.001; };
    Sample a, b;
    a.idle = 1000; a.kernel = 1500; a.user = 500;

    b.idle = a.idle + 750; b.kernel = a.kernel + 800; b.user = a.user + 200;
    CHECK(isClose(cpuPercent(a, b), 25));  // 1000 in total, 750 of them idle

    b.idle = a.idle + 1000; b.kernel = a.kernel + 1000; b.user = a.user;
    CHECK(isClose(cpuPercent(a, b), 0));   // idle time is part of kernel time

    b.idle = a.idle; b.kernel = a.kernel; b.user = a.user + 1000;
    CHECK(isClose(cpuPercent(a, b), 100));

    CHECK(isClose(cpuPercent(a, a), 0));   // no time passed: no division by zero
}

static void testMemoryValues() {
    Sample s;
    CHECK(takeSample(s) == 0);

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    CHECK(GlobalMemoryStatusEx(&memory));
    CHECK(s.physicalTotal == memory.ullTotalPhys);
    double used = static_cast<double>(s.physicalTotal - s.physicalAvailable);
    double expected = static_cast<double>(memory.ullTotalPhys - memory.ullAvailPhys);
    CHECK(std::fabs(used - expected) < 0.05 * expected);
    CHECK(s.commitUsed > 0 && s.commitUsed <= s.commitLimit);
}

static void testCommands() {
    Monitor m;
    CHECK(m.canHandle({"cpu", {}}));
    CHECK(!m.canHandle({"ps", {}}));

    Handle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    auto ask = [&](const char* cmd) {
        Response reply;
        int frames = 0;
        m.handle({cmd, {}}, [&](const Response& r) { reply = r; ++frames; return true; }, stopEvent.get());
        CHECK(frames == 1);
        return reply;
    };
    CHECK(ask("cpu").code == ErrorCode::NotReady);  // the sampler has not started
    CHECK(ask("mem").code == ErrorCode::NotReady);

    m.start(stopEvent.get());
    Sleep(2500);  // samples at about 0, 1 and 2 s
    Response cpu = ask("cpu");
    CHECK(cpu.status == Status::Ok);
    CHECK(cpu.message.find('%') != std::string::npos);
    CHECK(ask("mem").status == Status::Ok);

    // The sampler must notice the stop event, not finish its one-second wait.
    ULONGLONG before = GetTickCount64();
    SetEvent(stopEvent.get());
    m.stop();
    CHECK(GetTickCount64() - before < 500);
}

int main() {
    testRingBuffer();
    testCpuFormula();
    testMemoryValues();
    testCommands();
    return finish();
}
