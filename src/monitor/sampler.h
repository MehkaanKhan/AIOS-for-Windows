// Background thread that samples CPU time and memory once per second.
#pragma once
#include <windows.h>

#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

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

private:
    void run(HANDLE stopEvent);

    mutable std::mutex mutex_;  // samples_mutex in the design: protects the two fields below
    RingBuffer<Sample, kCapacity> samples_;
    DWORD lastError_ = 0;

    std::thread thread_;
};
