#include "monitor/sampler.h"

#include <psapi.h>

#include <algorithm>
#include <utility>

#include "common/trace.h"

namespace {

unsigned long long toNumber(const FILETIME& t) {
    return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

}  // namespace

double cpuPercent(const Sample& older, const Sample& newer) {
    // Signed, so a counter that goes backwards cannot wrap to a huge value.
    auto delta = [](unsigned long long from, unsigned long long to) {
        return static_cast<double>(static_cast<long long>(to - from));
    };
    double total = delta(older.kernel, newer.kernel) + delta(older.user, newer.user);
    double idle = delta(older.idle, newer.idle);
    if (total <= 0) return 0;
    return std::clamp(100.0 * (total - idle) / total, 0.0, 100.0);
}

DWORD takeSample(Sample& sample) {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return GetLastError();
    sample.idle = toNumber(idle);
    sample.kernel = toNumber(kernel);
    sample.user = toNumber(user);

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (!GlobalMemoryStatusEx(&memory)) return GetLastError();
    sample.physicalTotal = memory.ullTotalPhys;
    sample.physicalAvailable = memory.ullAvailPhys;

    PERFORMANCE_INFORMATION info{};
    if (!GetPerformanceInfo(&info, sizeof(info))) return GetLastError();
    sample.commitUsed = static_cast<unsigned long long>(info.CommitTotal) * info.PageSize;
    sample.commitLimit = static_cast<unsigned long long>(info.CommitLimit) * info.PageSize;
    return 0;
}

void Sampler::start(HANDLE stopEvent) {
    thread_ = std::thread(&Sampler::run, this, stopEvent);
}

void Sampler::stop() {
    if (thread_.joinable()) thread_.join();
}

void Sampler::run(HANDLE stopEvent) {
    trace::ThreadRole role("sampler");
    do {
        trace::activity("samples CPU and memory");
        // Read from Windows before taking the lock, so readers never wait for it.
        Sample sample;
        DWORD error = takeSample(sample);
        auto processes = std::make_shared<ProcessSnapshot>();
        if (error == 0) error = takeProcessSnapshot(*processes);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastError_ = error;
            if (error == 0) {
                samples_.push(sample);
                olderProcesses_ = std::exchange(newerProcesses_, std::move(processes));
            }
            ++round_;  // also after an error, so that waiting threads can report it
        }
        changed_.notify_all();
        trace::activity("sleeps for 1 second");
        // This wait is both the timer and the shutdown check.
    } while (WaitForSingleObject(stopEvent, kPeriodMs) == WAIT_TIMEOUT);

    // Wake the threads in waitForNext: a condition variable cannot wait for the stop event.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
    }
    changed_.notify_all();
}

std::vector<Sample> Sampler::history() const {
    std::vector<Sample> copy;
    copy.reserve(kCapacity);
    trace::lock("ring buffer");
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t age = 0; age < samples_.size(); ++age) copy.push_back(samples_.fromNewest(age));
    return copy;
}

DWORD Sampler::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastError_;
}

bool Sampler::latestProcesses(Snapshot& older, Snapshot& newer) const {
    trace::lock("ring buffer");
    std::lock_guard<std::mutex> lock(mutex_);
    older = olderProcesses_;
    newer = newerProcesses_;
    return older && newer;
}

unsigned long long Sampler::round() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return round_;
}

bool Sampler::waitForNext(unsigned long long& seen) const {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [&] { return stopped_ || round_ > seen; });
    seen = round_;
    return !stopped_;
}
