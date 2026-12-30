// Background thread that samples CPU time and memory once per second.
#pragma once
#include <windows.h>

#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "monitor/process_usage.h"
#include "monitor/ring_buffer.h"

struct Sample {
    // Accumulated CPU time of all processors since boot, in 100 ns units.
    // Windows includes the idle time in the kernel time.
    unsigned long long idle = 0;
    unsigned long long kernel = 0;
    unsigned long long user = 0;

    // Bytes.
    unsigned long long physicalTotal = 0;
    unsigned long long physicalAvailable = 0;
    unsigned long long commitUsed = 0;
    unsigned long long commitLimit = 0;
};

// Total CPU use between two samples, from 0 to 100.
double cpuPercent(const Sample& older, const Sample& newer);

// Reads the current values. Returns 0, or the Windows error code.
DWORD takeSample(Sample& sample);

class Sampler {
public:
    static constexpr std::size_t kCapacity = 60;
    static constexpr DWORD kPeriodMs = 1000;

    void start(HANDLE stopEvent);
    void stop();  // stopEvent must already be set

    // Copies the stored samples, newest first, under one lock.
    std::vector<Sample> history() const;
    DWORD lastError() const;  // of the latest attempt; 0 if it succeeded

    // The two latest process snapshots. Returns false if there are fewer than two.
    using Snapshot = std::shared_ptr<const ProcessSnapshot>;
    bool latestProcesses(Snapshot& older, Snapshot& newer) const;

    // Number of sampling attempts so far.
    unsigned long long round() const;
    // Waits until round() is above `seen`, then updates `seen`. Returns false if the
    // sampler has stopped.
    bool waitForNext(unsigned long long& seen) const;

private:
    void run(HANDLE stopEvent);

    mutable std::mutex mutex_;  // samples_mutex in the design: protects all fields below
    mutable std::condition_variable changed_;  // a new round, or stopped
    RingBuffer<Sample, kCapacity> samples_;
    DWORD lastError_ = 0;
    // Per-process data is large, so only the two snapshots that top needs are kept.
    // They never change once stored: readers share them instead of copying under the lock.
    Snapshot olderProcesses_;
    Snapshot newerProcesses_;
    unsigned long long round_ = 0;
    bool stopped_ = false;

    std::thread thread_;
};
