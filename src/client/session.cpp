#include "client/session.h"

#include <utility>

#include "client/parser.h"
#include "ipc/pipe_client.h"
#include "ipc/worker_launcher.h"
#include "monitor/lab_pagefault.h"

Session::Session() : state_(GetCurrentProcessId()) {}

Session::~Session() {
    leaving_ = true;
    cancel_ = true;
    if (command_.joinable()) command_.join();
    if (watcher_.joinable()) watcher_.join();
}

void Session::open(const std::string& welcome) {
    {
        auto held = lock();
        addOutput(state_, welcome, theme::kDim);
    }
    launch({"start", {}});
    watcher_ = std::thread([this] { watch(); });
}

// Receives the live data. Connects again when the worker is started again.
void Session::watch() {
    while (!leaving_) {
        sendRequest({"watch", {}}, [&](const Response& r) {
            auto held = lock();
            state_.online = r.status == Status::More;
            state_.offline = r.code == ErrorCode::UnknownCommand
                ? "An older worker is running. Type stop, then start"
                : r.code == ErrorCode::Busy ? "The worker is serving too many clients"
                                            : "The worker is not running. Type start";
            if (state_.online) applyUpdate(state_, r.body);
            return !leaving_;
        });
        {
            auto held = lock();
            state_.online = false;
            state_.values.clear();  // old numbers would look like live ones
            state_.all.clear();
            state_.threads.clear();
            state_.jobs.clear();
            state_.processes.clear();
            state_.pipeline.workerGone();
        }
        for (int i = 0; i < 5 && !leaving_; ++i) Sleep(100);
    }
}

void Session::print(const Response& r) {
    auto held = lock();
    if (r.status == Status::Err) {
        std::string text = std::string(toString(r.code)) + ": " + r.message;
        if (r.win32) text += " (Windows error " + std::to_string(r.win32) + ")";
        addOutput(state_, text, theme::kRed);
    } else {
        addOutput(state_, r.message, theme::kGreen);
    }
    addOutput(state_, r.body, theme::kText);
}

void Session::local(const std::string& command, const std::string& explanation, bool failed) {
    auto held = lock();
    state_.pipeline.addLocal(command, explanation, failed);
}

// One command at a time, on its own thread, so that the view never waits.
void Session::launch(Request request) {
    if (command_.joinable()) command_.join();
    cancel_ = false;
    running_ = true;
    command_ = std::thread([this, request] {
        execute(request);
        running_ = false;
    });
}

void Session::execute(Request request) {
    const std::string c = request.cmd;
    if (c == "help") {
        print(Response::ok("Commands:", helpText()));
        local(c, "help is answered by the client itself", false);
        return;
    }
    if (c == "start") {
        Response r = startWorker();
        r.body.clear();
        print(r);
        local(c, "The client starts aiosd.exe, because there is no worker to ask yet", r.status == Status::Err);
        return;
    }
    if (c == "lab" && request.get("name") == "pagefault") {
        print(labPageFault());
        local("lab pagefault", "The client touches its own memory, page by page", false);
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
            auto held = lock();
            addOutput(state_, "Cancelled", theme::kAmber);
            return;
        }
        if (last.code == ErrorCode::WorkerUnavailable) local(c, "There is no worker to connect to", true);
        if (last.status != Status::Confirm || request.args.count("confirm")) return;
        // The creation time lets the worker check that the PID is still the same process.
        request.args.emplace("ctime", std::to_string(last.ctime));
        request.args.emplace("confirm", "1");
        if (request.get("yes") == "1") continue;
        auto held = lock();
        state_.question = last.message;
        pending_ = request;
        return;
    }
}

void Session::accept(const std::string& line) {
    if (line.find_first_not_of(" \t") == std::string::npos) return;
    history_.push_back(line);
    historyAt_ = history_.size();
    state_.scroll = 0;
    addOutput(state_, "\xE2\x9D\xAF " + line, theme::kCyan);
    Request request;
    std::string error;
    if (!parseCommand(line, request, error)) {
        addOutput(state_, "BAD_SYNTAX: " + error, theme::kRed);
        state_.pipeline.addLocal(line.substr(0, line.find(' ')),
                                 "The parser refused it: " + error.substr(0, error.find('\n')), true);
    } else if (request.cmd == "exit") {
        leaving_ = true;
    } else if (request.cmd == "dashboard") {
        addOutput(state_, "You are already in the live view", theme::kDim);
    } else {
        next_.push_back(request);
    }
}

void Session::reply(bool yes) {
    if (state_.question.empty()) return;
    addOutput(state_, state_.question + (yes ? " y" : " n"), theme::kAmber);
    state_.question.clear();
    if (yes) next_.push_back(pending_);
    else addOutput(state_, "Cancelled, nothing was changed", theme::kDim);
}

void Session::submit(const std::string& line) {
    if (running_) return;
    auto held = lock();
    if (state_.question.empty()) accept(line);
}

void Session::enter() {
    if (running_) return;  // the line stays until the running command ends
    auto held = lock();
    std::string line = std::move(state_.input);
    state_.input.clear();
    if (state_.question.empty()) accept(line);
    else reply(line == "y" || line == "Y" || line == "yes");
}

void Session::answer(bool yes) {
    auto held = lock();
    state_.input.clear();
    reply(yes);
}

void Session::type(char32_t ch) {
    auto held = lock();
    if (ch >= 32 && ch != 127 && (ch < 0xD800 || ch > 0xDFFF) && state_.input.size() < 1000) {
        appendUtf8(state_.input, ch);
    }
}

void Session::backspace() {
    auto held = lock();
    std::string& s = state_.input;
    while (!s.empty() && (s.back() & 0xC0) == 0x80) s.pop_back();  // the rest of a UTF-8 character
    if (!s.empty()) s.pop_back();
}

void Session::history(int direction) {
    auto held = lock();
    if (direction < 0 && historyAt_ > 0) --historyAt_;
    if (direction > 0 && historyAt_ < history_.size()) ++historyAt_;
    state_.input = historyAt_ < history_.size() ? history_[historyAt_] : "";
}

void Session::cancel() {
    if (running_) cancel_ = true;
    auto held = lock();
    reply(false);
    state_.input.clear();
}

void Session::tick(double nowMs) {
    if (!next_.empty() && !running_) {  // launch() joins a thread, so not under the lock
        Request request = next_.front();
        next_.erase(next_.begin());
        launch(request);
    }
    auto held = lock();
    state_.busy = running_;
    state_.pipeline.update(nowMs);
}
