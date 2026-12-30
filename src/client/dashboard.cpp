#include "client/dashboard.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "client/dashboard_view.h"
#include "client/parser.h"
#include "ipc/pipe_client.h"
#include "ipc/worker_launcher.h"
#include "monitor/lab_pagefault.h"

namespace {

// Puts the console in drawing mode and restores it afterwards.
class ConsoleMode {
public:
    ConsoleMode() : in_(GetStdHandle(STD_INPUT_HANDLE)), out_(GetStdHandle(STD_OUTPUT_HANDLE)) {
        ok_ = GetConsoleMode(in_, &inMode_) && GetConsoleMode(out_, &outMode_);
        if (!ok_) return;
        // No ENABLE_PROCESSED_INPUT: Ctrl+C arrives as a key, so the screen can be restored.
        ok_ = SetConsoleMode(out_, outMode_ | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                                       DISABLE_NEWLINE_AUTO_RETURN) &&
              SetConsoleMode(in_, ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
        if (ok_) write("\x1b[?1049h\x1b[?25l\x1b[2J");  // second screen, no cursor
        else restore();
    }
    ~ConsoleMode() {
        if (!ok_) return;
        write("\x1b[0m\x1b[?25h\x1b[?1049l");
        restore();
    }
    ConsoleMode(const ConsoleMode&) = delete;
    ConsoleMode& operator=(const ConsoleMode&) = delete;

    bool ok() const { return ok_; }
    HANDLE input() const { return in_; }
    void size(int& width, int& height) const {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(out_, &info)) return;
        width = info.srWindow.Right - info.srWindow.Left + 1;
        height = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
    void write(const std::string& text) const {
        DWORD done = 0;
        for (std::size_t at = 0; at < text.size(); at += done) {
            if (!WriteFile(out_, text.data() + at, static_cast<DWORD>(text.size() - at), &done, nullptr) || done == 0) return;
        }
    }

private:
    void restore() {
        SetConsoleMode(in_, inMode_);
        SetConsoleMode(out_, outMode_);
    }
    HANDLE in_, out_;
    DWORD inMode_ = 0, outMode_ = 0;
    bool ok_ = false;
};

// Three threads: this one draws and reads keys, one receives the worker's live data, and
// one runs the user's command. They share state_, which is used only under mutex_.
class Dashboard {
public:
    Dashboard() : state_(GetCurrentProcessId()) {}

    int run() {
        ConsoleMode console;
        if (!console.ok()) {
            std::fputs("The dashboard needs a console window\n", stderr);
            return 1;
        }
        addOutput(state_, "Welcome. Type a command and watch it travel above.\n"
                          "Try: ps, top 5, run notepad, kill 4, lab sched", theme::kDim);
        launch({"start", {}});
        std::thread watcher([this] { watch(); });

        Screen screen;
        while (!leaving_) {
            int width = screen.width(), height = screen.height();
            console.size(width, height);
            if (width != screen.width() || height != screen.height()) {
                screen.resize(width, height);
                console.write("\x1b[0m\x1b[2J");
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                double now = static_cast<double>(GetTickCount64() - began_);
                state_.busy = running_;
                state_.pipeline.update(now);
                drawDashboard(screen, state_, now);
            }
            console.write(screen.render());
            if (WaitForSingleObject(console.input(), 33) == WAIT_OBJECT_0) readKeys(console.input());
        }
        cancel_ = true;
        if (command_.joinable()) command_.join();
        watcher.join();
        return 0;
    }

private:
    // Thread 2: the live data. Reconnects when the worker is started again.
    void watch() {
        while (!leaving_) {
            sendRequest({"watch", {}}, [&](const Response& r) {
                std::lock_guard<std::mutex> lock(mutex_);
                state_.online = r.status == Status::More;
                state_.offline = r.code == ErrorCode::UnknownCommand
                    ? "An older worker is running. Type stop, then start"
                    : r.code == ErrorCode::Busy ? "The worker is serving too many clients"
                                                : "The worker is not running. Type start";
                if (state_.online) applyUpdate(state_, r.body);
                return !leaving_;
            });
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_.online = false;
                state_.threads.clear();
                state_.jobs.clear();
                state_.processes.clear();
                state_.pipeline.workerGone();
            }
            for (int i = 0; i < 5 && !leaving_; ++i) Sleep(100);
        }
    }

    void print(const Response& r) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (r.status == Status::Err) {
            std::string text = std::string(toString(r.code)) + ": " + r.message;
            if (r.win32) text += " (Windows error " + std::to_string(r.win32) + ")";
            addOutput(state_, text, theme::kRed);
        } else {
            addOutput(state_, r.message, theme::kGreen);
        }
        addOutput(state_, r.body, theme::kText);
    }

    // Thread 3: one command at a time.
    void launch(Request request) {
        if (command_.joinable()) command_.join();
        cancel_ = false;
        running_ = true;
        command_ = std::thread([this, request] {
            execute(request);
            running_ = false;
        });
    }

    void execute(Request request) {
        const std::string& c = request.cmd;
        if (c == "help" || c == "start" || (c == "lab" && request.get("name") == "pagefault")) {
            if (c == "help") {
                print(Response::ok("Commands:", helpText()));
                local(c, "help is answered by the client itself", false);
            } else if (c == "start") {
                Response reply = startWorker();
                reply.body.clear();
                print(reply);
                local(c, "The client starts aiosd.exe, because there is no worker to ask yet", reply.status == Status::Err);
            } else {
                print(labPageFault());
                local("lab pagefault", "The client touches its own memory, page by page", false);
            }
            return;
        }
        for (;;) {
            Response last;
            sendRequest(request, [&](const Response& r) {
                if (cancel_) return false;
                last = r;
                if (r.status != Status::Confirm) print(r);
                return true;
            });
            if (cancel_) {
                std::lock_guard<std::mutex> lock(mutex_);
                addOutput(state_, "Cancelled", theme::kAmber);
                return;
            }
            if (last.code == ErrorCode::WorkerUnavailable) local(c, "There is no worker to connect to", true);
            if (last.status != Status::Confirm || request.args.count("confirm")) return;
            // The creation time lets the worker check that the PID is still the same process.
            request.args.emplace("ctime", std::to_string(last.ctime));
            request.args.emplace("confirm", "1");
            if (request.get("yes") == "1") continue;
            std::lock_guard<std::mutex> lock(mutex_);
            state_.question = last.message;
            pending_ = request;
            return;
        }
    }

    void local(const std::string& command, const std::string& explanation, bool failed) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.pipeline.addLocal(command, explanation, failed);
    }

    void enter() {  // mutex_ is held
        std::string line = std::move(state_.input);
        state_.input.clear();
        state_.scroll = 0;
        if (!state_.question.empty()) {
            addOutput(state_, state_.question + " " + line, theme::kAmber);
            state_.question.clear();
            if (line == "y" || line == "Y" || line == "yes") next_.push_back(pending_);
            else addOutput(state_, "Cancelled, nothing was changed", theme::kDim);
            return;
        }
        if (line.find_first_not_of(" \t") == std::string::npos) return;
        history_.push_back(line);
        historyAt_ = history_.size();
        addOutput(state_, "\xE2\x9D\xAF " + line, theme::kCyan);
        Request request;
        std::string error;
        if (!parseCommand(line, request, error)) {
            addOutput(state_, "BAD_SYNTAX: " + error, theme::kRed);
            state_.pipeline.addLocal(line.substr(0, line.find(' ')), "The parser refused it: " + error.substr(0, error.find('\n')), true);
        } else if (request.cmd == "exit") {
            leaving_ = true;
        } else if (request.cmd == "dashboard") {
            addOutput(state_, "You are already in the dashboard", theme::kDim);
        } else {
            next_.push_back(request);
        }
    }

    void readKeys(HANDLE input) {
        INPUT_RECORD records[64];
        DWORD count = 0;
        if (!ReadConsoleInputW(input, records, 64, &count)) {
            leaving_ = true;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (DWORD i = 0; i < count; ++i) {
                if (records[i].EventType != KEY_EVENT || !records[i].Event.KeyEvent.bKeyDown) continue;
                // Windows may join equal key presses into one event with a count.
                for (WORD n = 0; n < records[i].Event.KeyEvent.wRepeatCount; ++n) key(records[i].Event.KeyEvent);
            }
        }
        if (!next_.empty() && !running_) {  // launch() joins a thread, so not under the mutex
            Request request = next_.front();
            next_.clear();
            launch(request);
        }
    }

    void key(const KEY_EVENT_RECORD& k) {  // mutex_ is held
        wchar_t ch = k.uChar.UnicodeChar;
        switch (k.wVirtualKeyCode) {
            case VK_F2: state_.pipeline.nextSpeed(); return;
            case VK_PRIOR: state_.scroll = std::min(state_.scroll + 5, static_cast<int>(state_.output.size())); return;
            case VK_NEXT: state_.scroll = std::max(state_.scroll - 5, 0); return;
            case VK_UP:
            case VK_DOWN:
                if (k.wVirtualKeyCode == VK_UP && historyAt_ > 0) --historyAt_;
                if (k.wVirtualKeyCode == VK_DOWN && historyAt_ < history_.size()) ++historyAt_;
                state_.input = historyAt_ < history_.size() ? history_[historyAt_] : "";
                return;
            case VK_BACK:
                while (!state_.input.empty() && (state_.input.back() & 0xC0) == 0x80) state_.input.pop_back();
                if (!state_.input.empty()) state_.input.pop_back();
                return;
            default: break;
        }
        if (ch == 27 || ch == 3) {  // Esc or Ctrl+C: cancel; Ctrl+C with nothing to cancel leaves
            bool nothing = !running_ && state_.question.empty() && state_.input.empty();
            if (running_) cancel_ = true;
            if (!state_.question.empty()) addOutput(state_, "Cancelled, nothing was changed", theme::kDim);
            state_.question.clear();
            state_.input.clear();
            if (nothing && ch == 3) leaving_ = true;
        } else if (ch == L'\r') {
            if (running_) return;  // the line stays until the running command ends
            enter();
        } else if (ch >= 32 && ch != 127 && (ch < 0xD800 || ch > 0xDFFF) && state_.input.size() < 1000) {
            appendUtf8(state_.input, static_cast<char32_t>(ch));
        }
    }

    std::mutex mutex_;  // protects state_ and pending_
    DashboardState state_;
    Request pending_;   // waits for the answer to state_.question

    // Used only by the drawing thread.
    std::vector<std::string> history_;
    std::size_t historyAt_ = 0;
    std::vector<Request> next_;
    ULONGLONG began_ = GetTickCount64();

    std::atomic<bool> leaving_{false};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> running_{false};
    std::thread command_;
};

}  // namespace

int runDashboard() { return Dashboard().run(); }
