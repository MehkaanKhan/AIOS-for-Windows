#include <cmath>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "common/handle.h"
#include "monitor/lab_pagefault.h"
#include "monitor/monitor.h"
#include "monitor/process_usage.h"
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

static ProcessSample process(DWORD pid, unsigned long long ctime, unsigned long long cpuTime,
                             unsigned long long workingSet) {
    ProcessSample p;
    p.pid = pid;
    p.readable = true;
    p.ctime = ctime;
    p.cpuTime = cpuTime;
    p.workingSet = workingSet;
    return p;
}

static void testRanking() {
    ProcessSample hidden;  // could not be opened
    hidden.pid = 4;
    // One second passes. PID 30 ends and its number is reused by a new process.
    ProcessSnapshot older{0, {hidden, process(10, 1, 0, 500), process(20, 1, 0, 100), process(30, 1, 0, 1)}};
    ProcessSnapshot newer{10000000, {hidden, process(10, 1, 1000000, 500), process(20, 1, 10000000, 100),
                                     process(30, 2, 9000000, 900)}};

    auto byCpu = rankProcesses(older, newer, 4, SortKey::Cpu);
    CHECK(byCpu.size() == 4);
    CHECK(byCpu[0].process.pid == 20 && std::fabs(*byCpu[0].cpu - 25.0) < 0.001);  // one of 4 processors
    CHECK(byCpu[1].process.pid == 10 && std::fabs(*byCpu[1].cpu - 2.5) < 0.001);
    CHECK(byCpu[2].process.pid == 30 && !byCpu[2].cpu);  // another process: no false value
    CHECK(byCpu[3].process.pid == 4 && !byCpu[3].cpu);

    auto byMemory = rankProcesses(older, newer, 4, SortKey::Memory);
    CHECK(byMemory[0].process.pid == 30);
    CHECK(byMemory[1].process.pid == 10);
    CHECK(byMemory[3].process.pid == 4);

    CHECK(!rankProcesses(newer, newer, 4, SortKey::Cpu)[0].cpu);  // no time passed
}

// Starts test_child with one busy thread. It ends by itself if the test fails early.
static Handle startBusyChild(DWORD& pid) {
    std::string command = "\"" TEST_CHILD "\" spin 20";
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &info)) return Handle();
    CloseHandle(info.hThread);
    pid = info.dwProcessId;
    return Handle(info.hProcess);
}

static void testTopAndMonitor() {
    DWORD pid = 0;
    Handle child = startBusyChild(pid);
    CHECK(child);
    Handle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Monitor m;
    m.start(stopEvent.get());
    Sleep(3500);  // two samples while the child is busy

    std::vector<Response> frames;
    Send collect = [&](const Response& r) { frames.push_back(r); return true; };

    // The child has one busy thread: 100/N percent on N processors, within 2 points.
    m.handle({"top", {{"count", "100"}, {"sort", "cpu"}}}, collect, stopEvent.get());
    CHECK(frames.size() == 1 && frames[0].status == Status::Ok);
    double expected = 100.0 / GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    double measured = -1;
    std::size_t row = frames[0].body.find(" " + std::to_string(pid) + " ");
    if (row != std::string::npos) {
        std::istringstream columns(frames[0].body.substr(row));
        columns >> pid >> measured;
    }
    CHECK(std::fabs(measured - expected) <= 2);
    if (std::fabs(measured - expected) > 2) std::printf("  measured %.1f, expected %.1f\n", measured, expected);

    frames.clear();
    m.handle({"top", {{"count", "0"}}}, collect, stopEvent.get());
    m.handle({"top", {{"sort", "disk"}}}, collect, stopEvent.get());
    m.handle({"monitor", {{"seconds", "3601"}}}, collect, stopEvent.get());
    CHECK(frames.size() == 3);
    for (const Response& r : frames) CHECK(r.code == ErrorCode::BadRequest);

    // Three updates, one second apart. Only the last one is final.
    frames.clear();
    ULONGLONG before = GetTickCount64();
    m.handle({"monitor", {{"seconds", "3"}}}, collect, stopEvent.get());
    ULONGLONG elapsed = GetTickCount64() - before;
    CHECK(frames.size() == 3);
    CHECK(frames[0].status == Status::More && frames[1].status == Status::More);
    CHECK(frames[2].status == Status::Ok);
    CHECK(elapsed >= 1900 && elapsed <= 4500);  // the first sample comes within a second

    // The client leaves: no more updates.
    int updates = 0;
    m.handle({"monitor", {}}, [&](const Response&) { return ++updates < 2; }, stopEvent.get());
    CHECK(updates == 2);

    // The worker stops while a client is watching.
    frames.clear();
    std::thread watching([&] { m.handle({"monitor", {}}, collect, stopEvent.get()); });
    Sleep(200);
    before = GetTickCount64();
    SetEvent(stopEvent.get());
    watching.join();
    m.stop();
    CHECK(GetTickCount64() - before < 500);
    CHECK(!frames.empty() && frames.back().code == ErrorCode::ShuttingDown);

    if (child) TerminateProcess(child.get(), 0);
}

static void testPageFaults() {
    std::vector<PageFaultStep> steps;
    CHECK(measurePageFaults(steps) == 0);
    CHECK(steps.size() == 5);
    if (steps.size() != 5) return;
    std::size_t size = kLabPages * kLabPageSize;
    CHECK(steps[1].newFaults < kLabPages / 100);  // committing alone uses no RAM
    CHECK(steps[1].workingSet < steps[0].workingSet + size / 10);
    CHECK(steps[2].newFaults >= kLabPages && steps[2].newFaults < kLabPages * 11 / 10);
    CHECK(steps[2].workingSet >= size);
    CHECK(steps[3].newFaults < kLabPages / 100);
    CHECK(steps[4].newFaults >= kLabPages);
    CHECK(labPageFault().status == Status::Ok);
}

int main() {
    testPageFaults();
    testRanking();
    testRingBuffer();
    testCpuFormula();
    testMemoryValues();
    testCommands();
    testTopAndMonitor();
    return finish();
}
