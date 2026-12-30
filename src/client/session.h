// The logic behind both live views (terminal and window): it receives the worker's data
// stream, runs the user's commands and keeps the state that the views draw.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "client/dashboard_view.h"
#include "common/types.h"

// Three threads share the state: the view's own thread, one that receives live data, and
// one that runs the current command. The state is used only while lock() is held.
class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void open(const std::string& welcome);  // starts the worker and the data stream

    std::unique_lock<std::mutex> lock() { return std::unique_lock<std::mutex>(mutex_); }
    DashboardState& state() { return state_; }  // hold lock()

    // Called by the view's thread, without the lock. tick() is needed once per frame.
    void tick(double nowMs);
    void submit(const std::string& line);  // as if the user had typed it
    void enter();
    void type(char32_t ch);
    void backspace();
    void history(int direction);  // -1 older, +1 newer
    void answer(bool yes);        // to state().question
    void cancel();                // Esc

    bool running() const { return running_; }
    bool leaving() const { return leaving_; }  // the user typed exit
    void leave() { leaving_ = true; }

private:
    void watch();
    void launch(Request request);
    void execute(Request request);
    void print(const Response& reply);
    void local(const std::string& command, const std::string& explanation, bool failed);
    void accept(const std::string& line);  // lock is held
    void reply(bool yes);                  // lock is held

    std::mutex mutex_;  // protects state_ and pending_
    DashboardState state_;
    Request pending_;   // waits for the answer to state_.question

    // Used only by the view's thread.
    std::vector<std::string> history_;
    std::size_t historyAt_ = 0;
    std::vector<Request> next_;

    std::atomic<bool> leaving_{false};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> running_{false};
    std::thread command_;
    std::thread watcher_;
};
