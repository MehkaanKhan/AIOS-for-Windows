#include "common/logger.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <utility>

#include "common/trace.h"

namespace {

std::string timeStamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char text[32];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d.%03d", t.wYear, t.wMonth,
                  t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return text;
}

}  // namespace

Logger::Logger(std::wstring path) : path_(std::move(path)) {}

Logger::~Logger() { stop(); }

void Logger::start() {
    thread_ = std::thread([this] { run(); });
}

void Logger::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    notEmpty_.notify_all();
    notFull_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Logger::log(const std::string& text) {
    Line line{timeStamp() + "  " + text + "\n", trace::currentRequest()};
    std::size_t length = 0;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        // wait_for releases the mutex while it sleeps and checks the condition again
        // each time it wakes, because a wake-up does not guarantee free space.
        bool ready = notFull_.wait_for(lock, std::chrono::milliseconds(100), [this] {
            return queue_.size() < kCapacity || stopping_;
        });
        if (!ready || stopping_) {
            ++dropped_;
            return;
        }
        queue_.push_back(std::move(line));
        length = queue_.size();
    }
    trace::note(Step::Log, std::to_string(length));
    notEmpty_.notify_one();
}

// Logger thread.
void Logger::run() {
    trace::ThreadRole role("logger");
    std::error_code ignored;
    std::filesystem::path path(path_);
    std::filesystem::create_directories(path.parent_path(), ignored);
    std::ofstream file(path, std::ios::app | std::ios::binary);

    for (;;) {
        std::deque<Line> batch;
        trace::activity("waits for log lines");
        {
            std::unique_lock<std::mutex> lock(mutex_);
            notEmpty_.wait(lock, [this] { return !queue_.empty() || stopping_; });
            if (queue_.empty()) return;  // stopping, and everything has been written
            batch.swap(queue_);
        }
        notFull_.notify_all();
        // The mutex is not held here, so producers can continue during the disk write.
        trace::activity("writes to disk");
        for (const Line& line : batch) file << line.text;
        file.flush();
        if (!file) {  // for example a full disk: count the loss and try again next time
            dropped_ += batch.size();
            file.clear();
        } else {
            for (const Line& line : batch) trace::noteFor(line.request, Step::Written);
        }
    }
}
