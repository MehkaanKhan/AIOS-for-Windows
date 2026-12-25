#include "monitor/sampler.h"

#include <psapi.h>

#include <algorithm>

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
    do {
        // Read from Windows before taking the lock, so readers never wait for it.
        Sample sample;
        DWORD error = takeSample(sample);

        std::lock_guard<std::mutex> lock(mutex_);
        lastError_ = error;
        if (error == 0) samples_.push(sample);
        // The lock is released here. The wait below is both timer and shutdown check.
    } while (WaitForSingleObject(stopEvent, kPeriodMs) == WAIT_TIMEOUT);
}

std::vector<Sample> Sampler::history() const {
    std::vector<Sample> copy;
    copy.reserve(kCapacity);
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t age = 0; age < samples_.size(); ++age) copy.push_back(samples_.fromNewest(age));
    return copy;
}

DWORD Sampler::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastError_;
}
