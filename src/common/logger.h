#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

// Writes log lines to a file on its own thread (the producer-consumer problem).
// Handler threads are the producers, the logger thread is the only consumer, and the
// queue is the bounded buffer. Slow disk writes therefore do not delay replies.
class Logger {
public:
    static constexpr size_t kCapacity = 256;

    // The folder is created if needed.
    explicit Logger(std::wstring path);
    ~Logger();
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void start();
    void stop();  // writes everything that is still queued, then ends the thread

    // Adds a time stamp and queues the line. If the queue stays full for 100 ms, the
    // line is dropped and counted, so that a slow disk cannot block the worker.
    void log(const std::string& text);
    unsigned long long dropped() const { return dropped_; }

private:
    void run();

    struct Line {
        std::string text;
        unsigned long long request;  // for the trace; 0 if it belongs to no request
    };

    std::wstring path_;
    std::mutex mutex_;  // log_mutex in the design; protects queue_ and stopping_
    std::condition_variable notEmpty_;
    std::condition_variable notFull_;
    std::deque<Line> queue_;
    bool stopping_ = false;
    std::atomic<unsigned long long> dropped_{0};
    std::thread thread_;
};
