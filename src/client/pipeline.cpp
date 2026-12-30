#include "client/pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace {

constexpr std::size_t kMaxWaiting = 4;   // more than this and old ones are skipped
constexpr std::size_t kMaxScenes = 400;  // a long monitor must not grow without limit
const double kSpeeds[] = {2.0, 1.0, 0.35};
const char* const kSpeedNames[] = {"slow", "normal", "fast"};

const CommandNote kNotes[] = {
    {"ps", "Processes", "Process table (PCB)"},
    {"info", "Processes", "Process control block, access rights"},
    {"tree", "Processes", "Parent and child processes"},
    {"run", "Processes", "Process creation, handles"},
    {"jobs", "Processes", "Exit status, mutual exclusion"},
    {"kill", "Processes", "Termination, protection, PID reuse"},
    {"suspend", "Processes", "Process states: running to suspended"},
    {"resume", "Processes", "Process states: suspended to running"},
    {"priority", "Processes", "Priority scheduling"},
    {"lab", "Processes", "Scheduling and starvation"},
    {"svc", "System info", "Windows services"},
    {"whoami", "System info", "Access token, user and admin mode"},
    {"cpu", "Monitor", "CPU time, shared ring buffer"},
    {"mem", "Monitor", "Physical and virtual memory"},
    {"top", "Monitor", "CPU time and working set per process"},
    {"monitor", "Monitor", "Condition variable, producer and consumer"},
    {"status", "Worker", "Threads and concurrency"},
    {"stop", "Worker", "Events and clean shutdown"},
};
const CommandNote kUnknown = {"", "Worker", "Inter-process communication"};

int column(Station s) { return static_cast<int>(s); }

Color replyColor(const std::string& result) {
    if (result.rfind("ERR", 0) == 0) return theme::kRed;
    if (result.rfind("CONFIRM", 0) == 0) return theme::kAmber;
    return theme::kGreen;
}

std::string timeText(long long us) {
    char text[32];
    if (us < 0) return "";
    if (us < 1000) std::snprintf(text, sizeof text, "%lld \xC2\xB5s", us);
    else if (us < 1000000) std::snprintf(text, sizeof text, "%.1f ms", us / 1000.0);
    else std::snprintf(text, sizeof text, "%.2f s", us / 1000000.0);
    return text;
}

}  // namespace

const CommandNote& noteFor(const std::string& command) {
    for (const CommandNote& note : kNotes) {
        if (command == note.command) return note;
    }
    return kUnknown;
}

Play* Pipeline::find(unsigned long long request) {
    if (hasCurrent_ && current_.request == request) return &current_;
    for (Play& p : waiting_) {
        if (p.request == request) return &p;
    }
    return nullptr;
}

void Pipeline::add(const TraceEvent& e) {
    if (e.step == Step::Accept) {
        Play p;
        p.request = e.request;
        p.client = std::strtoul(e.detail.c_str(), nullptr, 10);
        p.startUs = e.us;
        std::string who = p.client == ownPid_ ? "You typed a command here"
                                              : "Another program (PID " + e.detail + ") sent a command";
        p.scenes.push_back({Station::User, who, theme::kCyan, false, -1, 0, ""});
        p.scenes.push_back({Station::Parser, "The client checked it against the fixed grammar", theme::kCyan, false, -1, 0, "grammar ok", "Parser accepted the command"});
        p.scenes.push_back({Station::Pipe, "The client opened \\\\.\\pipe\\aios and sent the message", theme::kViolet, false, -1, 0, "message", "Message sent into the pipe"});
        p.scenes.push_back({Station::Listener, "Listener thread " + std::to_string(e.thread) + " accepted the client",
                            theme::kBlue, false, 0, e.thread, "accepted", "Listener accepted the client"});
        waiting_.push_back(std::move(p));
        if (waiting_.size() > kMaxWaiting) {
            waiting_.pop_front();
            ++skipped_;
        }
        return;
    }

    Play* p = find(e.request);
    if (!p || p->scenes.size() >= kMaxScenes) {
        if (p && e.step == Step::Close) p->complete = true;
        return;
    }
    std::string id = std::to_string(e.thread);
    Scene s;
    s.us = e.us >= p->startUs ? static_cast<long long>(e.us - p->startUs) : 0;
    s.thread = e.thread;
    s.station = Station::Handler;
    s.color = theme::kBlue;
    switch (e.step) {
        case Step::Accept: return;
        case Step::Thread:
            s.text = "A new handler thread " + id + " was created for this client";
            s.label = "created";
            s.brief = "Handler thread " + id + " created";
            break;
        case Step::Read:
            s.text = "The handler read " + e.detail + " bytes from the pipe";
            s.label = e.detail + " bytes";
            s.brief = "Handler read " + e.detail + " bytes";
            break;
        case Step::Decode:
            p->command = e.detail;
            s.text = "It checked and decoded the message: " + e.detail;
            s.brief = "Message decoded: " + e.detail;
            s.label = e.detail;
            break;
        case Step::Dispatch:
            s.station = Station::Module;
            s.color = theme::kViolet;
            s.text = std::string("It called the module: ") + ::noteFor(p->command).module;
            s.label = p->command;
            s.brief = std::string("Module called: ") + ::noteFor(p->command).module;
            break;
        case Step::Lock:
            s.station = Station::Module;
            s.color = theme::kAmber;
            s.text = "It takes the mutex of the " + e.detail + " (critical section)";
            s.label = "mutex";
            s.brief = "Mutex: " + e.detail;
            break;
        case Step::Call:
            s.station = Station::Windows;
            s.color = theme::kAmber;
            s.text = "Windows call: " + e.detail;
            s.label = e.detail;
            break;
        case Step::Reply:
            s.station = Station::User;
            s.below = true;
            s.color = replyColor(e.detail);
            s.text = "The reply went back through the pipe: " + e.detail;
            s.label = e.detail.rfind("ERR ", 0) == 0 ? e.detail.substr(4) : e.detail;
            s.brief = "Reply sent: " + e.detail;
            break;
        case Step::Log:
            s.station = Station::Logger;
            s.below = true;
            s.color = theme::kViolet;
            s.text = "The handler put a log line in the bounded queue (" + e.detail + " of 256)";
            s.label = "queued";
            s.brief = "Log line queued (" + e.detail + " of 256)";
            break;
        case Step::Written:
            s.station = Station::Logger;
            s.below = true;
            s.color = theme::kGreen;
            s.text = "Logger thread " + id + " wrote the line to disk";
            s.label = "written";
            s.brief = "Logger thread wrote it to disk";
            break;
        case Step::Close:
            s.color = theme::kDim;
            s.text = "The handler closed the pipe, freed its semaphore slot and ended";
            s.label = "ended";
            s.brief = "Slot freed, handler thread ended";
            p->complete = true;
            break;
    }
    // The dashboard's own data stream must not fill the picture.
    if (p->command == "watch") {
        if (p != &current_) {
            waiting_.erase(std::find_if(waiting_.begin(), waiting_.end(),
                                        [&](const Play& w) { return w.request == e.request; }));
        }
        return;
    }
    p->scenes.push_back(std::move(s));
}

void Pipeline::addLocal(const std::string& command, const std::string& explanation, bool failed) {
    Play p;
    p.command = command;
    p.client = ownPid_;
    p.complete = true;
    Color color = failed ? theme::kRed : theme::kGreen;
    p.scenes.push_back({Station::User, "You typed a command here", theme::kCyan, false, -1, 0, ""});
    p.scenes.push_back({Station::Parser, explanation, color, false, -1, 0, failed ? "refused" : "runs here"});
    p.scenes.push_back({Station::User, "Nothing was sent to the worker", color, true, -1, 0, failed ? "error" : "done"});
    waiting_.push_back(std::move(p));
}

void Pipeline::workerGone() {
    current_.complete = true;
    for (Play& p : waiting_) p.complete = true;
}

double Pipeline::duration() const {
    // Longer jumps take a little longer. A repeated station only needs time to read the text.
    int from = scene_ == 0 ? 0 : column(current_.scenes[scene_ - 1].station);
    int distance = std::abs(column(current_.scenes[scene_].station) - from);
    return (distance == 0 ? 420 : 520 + 60 * distance) * kSpeeds[speed_];
}

void Pipeline::update(double nowMs) {
    // An unfinished request that was not decoded yet may still turn out to be a data stream.
    bool ready = !waiting_.empty() && (!waiting_.front().command.empty() || waiting_.front().complete);
    if (!hasCurrent_ || (finished_ && ready)) {
        if (!ready) return;
        current_ = std::move(waiting_.front());
        waiting_.pop_front();
        hasCurrent_ = true;
        finished_ = false;
        scene_ = 0;
        sceneStart_ = nowMs;
        return;
    }
    if (finished_ || nowMs - sceneStart_ < duration()) return;
    if (scene_ + 1 < current_.scenes.size()) {
        ++scene_;
        sceneStart_ = nowMs;
    } else if (current_.complete) {
        finished_ = true;
    }
}

double Pipeline::progress(double nowMs) const {
    if (!hasCurrent_ || finished_) return 1;
    return std::clamp((nowMs - sceneStart_) / (duration() * 0.6), 0.0, 1.0);
}

bool Pipeline::travel(double nowMs, Travel& t) const {
    double part = progress(nowMs);
    if (!hasCurrent_ || scene_ == 0 || part >= 1) return false;
    const Scene& now = current_.scenes[scene_];
    t.from = column(current_.scenes[scene_ - 1].station);
    t.to = column(now.station);
    if (now.below) {  // replies and log lines always leave from the handler
        t.from = current_.request ? column(Station::Handler) : column(Station::Parser);
        if (now.label == "written") t.from = t.to;
    }
    t.below = now.below;
    t.color = now.color;
    t.part = part * part * (3 - 2 * part);  // slow start, slow end
    return t.from != t.to;
}

void Pipeline::nextSpeed() { speed_ = (speed_ + 1) % 3; }
const char* Pipeline::speedName() const { return kSpeedNames[speed_]; }

void Pipeline::draw(Screen& screen, const Rect& area, double nowMs) const {
    std::string title = "LIVE PIPELINE";
    if (hasCurrent_) {
        title += "  \xE2\x94\x80  " + (current_.command.empty() ? std::string("unknown") : current_.command);
        if (current_.request) title += "  \xE2\x94\x80  request " + std::to_string(current_.request);
        title += current_.client == ownPid_ ? " from this window" : " from PID " + std::to_string(current_.client);
    }
    screen.panel(area, title, theme::kCyan);
    std::string right = std::string(" replay: ") + speedName() + " (F2) ";
    screen.text(area.x + area.width - 2 - static_cast<int>(right.size()), area.y, right, theme::kDim);

    static const char* const names[] = {"YOU", "PARSER", "NAMED PIPE", "LISTENER", "HANDLER", "MODULE", "WINDOWS", "LOGGER"};
    static const char* const roles[] = {"aios.exe", "grammar", "pipe\\aios", "1 thread", "per client", "C++ code", "Win32 API", "1 thread"};
    const int inner = area.width - 4;
    const int boxWidth = std::min(16, (inner - 7 * 2) / kStations);
    const double gap = (inner - boxWidth * kStations) / 7.0;
    const int top = area.y + 1, lane = top + 5;
    auto left = [&](int i) { return area.x + 2 + static_cast<int>(std::lround(i * (boxWidth + gap))); };
    auto center = [&](int i) { return left(i) + boxWidth / 2; };

    // What each station shows: the latest scene that touched it.
    const Scene* latest[kStations] = {};
    const double progress = this->progress(nowMs);
    if (hasCurrent_) {
        for (std::size_t i = 0; i <= scene_; ++i) {
            const Scene& s = current_.scenes[i];
            if (i < scene_ || finished_ || nowMs - sceneStart_ > duration() * 0.5) latest[column(s.station)] = &s;
        }
    }
    const Scene* now = hasCurrent_ && !finished_ ? &current_.scenes[scene_] : nullptr;
    double pulse = 0.5 + 0.5 * std::sin(nowMs / 140);

    for (int i = 0; i < kStations; ++i) {
        const Scene* s = latest[i];
        bool active = now && column(now->station) == i && progress > 0.7;
        Color line = active ? mix(now->color, 0xFFFFFF, 0.35 * pulse) : s ? mix(s->color, theme::kLine, 0.45) : theme::kLine;
        Color back = active ? mix(theme::kPanel, now->color, 0.16 + 0.10 * pulse) : theme::kPanel;
        screen.box({left(i), top, boxWidth, 5}, line, back);
        int width = boxWidth - 2;
        auto centered = [&](int row, const std::string& text, Color color) {
            int length = std::min(width, static_cast<int>(decodeUtf8(text).size()));
            screen.text(left(i) + 1 + (width - length) / 2, top + row, text, color, width);
        };
        centered(1, names[i], active ? 0xFFFFFF : s ? theme::kText : theme::kDim);
        std::string second = s && s->thread && (i == 3 || i == 4 || i == 7) ? "tid " + std::to_string(s->thread) : roles[i];
        if (i == 5 && s) second = ::noteFor(current_.command).module;
        if (i == 0 && hasCurrent_ && current_.client != ownPid_) second = "PID " + std::to_string(current_.client);
        centered(2, second, theme::kDim);
        if (s) centered(3, s->label.empty() ? current_.command : s->label, s->color);
        if (i + 1 < kStations - 1) {
            for (int x = left(i) + boxWidth; x < left(i + 1); ++x) screen.put(x, top + 2, U'\u2500', theme::kLine);
        }
    }
    for (int x = center(0); x <= center(kStations - 1); ++x) screen.put(x, lane, U'\u00B7', theme::kLine);
    screen.text(center(0) + 2, lane, " replies ", theme::kDim);
    screen.text(center(6) - 4, lane, " log ", theme::kDim);

    // The moving packet with its tail.
    if (Travel move; travel(nowMs, move)) {
        double from = center(move.from), to = center(move.to);
        int row = move.below ? lane : top + 2;
        for (int tail = 7; tail >= 0; --tail) {
            double part = std::max(0.0, move.part - tail * 0.02);
            int x = static_cast<int>(std::lround(from + (to - from) * part));
            screen.put(x, row, tail == 0 ? U'\u25CF' : U'\u2501', mix(move.color, theme::kPanel, tail / 8.0));
        }
    }

    // Two lines of explanation.
    int row = lane + 1;
    if (!hasCurrent_) {
        screen.text(area.x + 3, row, "Type a command below, or run aios in another window, and watch it travel.", theme::kText, inner);
        return;
    }
    const Scene& shown = current_.scenes[scene_];
    int x = screen.text(area.x + 3, row, finished_ ? "\xE2\x9C\x93 " : "\xE2\x96\xB6 ", shown.color);
    screen.text(x, row, shown.text, finished_ ? theme::kDim : theme::kText, area.width - 40);
    if (!finished_ && scene_ + 1 == current_.scenes.size() && !current_.complete) {
        screen.text(area.x + 3, row + 1, std::string("still working") + std::string(1 + static_cast<int>(nowMs / 300) % 3, '.'), theme::kAmber);
    } else {
        screen.text(area.x + 3, row + 1, std::string("OS concept: ") + ::noteFor(current_.command).concept_, theme::kDim, area.width - 40);
    }
    long long reply = -1;
    for (const Scene& s : current_.scenes) {
        if (s.station == Station::User && s.below) reply = s.us;
    }
    if (reply >= 0) {
        std::string real = "answered in " + timeText(reply);
        int width = static_cast<int>(decodeUtf8(real).size());
        screen.text(area.x + area.width - 3 - width, row, real, theme::kGreen);
        screen.text(area.x + area.width - 3 - 25, row + 1, "replayed in slow motion  ", theme::kDim);
    }
}

void Pipeline::drawSteps(Screen& screen, const Rect& area) const {
    screen.panel(area, "WHAT HAPPENED, STEP BY STEP", theme::kViolet);
    if (!hasCurrent_) return;
    int rows = area.height - 2;
    int last = static_cast<int>(scene_), first = std::max(0, last - rows + 1);
    for (int i = first; i <= last; ++i) {
        const Scene& s = current_.scenes[static_cast<std::size_t>(i)];
        bool now = i == last && !finished_;
        int y = area.y + 1 + i - first;
        std::string time = timeText(s.us);
        char column[24];
        std::snprintf(column, sizeof column, "%*s", 8 + static_cast<int>(time.size() - decodeUtf8(time).size()), time.c_str());
        screen.text(area.x + 1, y, column, theme::kDim);
        screen.put(area.x + 10, y, now ? U'\u25CF' : U'\u2022', s.color);
        screen.text(area.x + 12, y, s.brief.empty() ? s.text : s.brief, now ? theme::kText : mix(theme::kText, theme::kDim, 0.6), area.width - 14);
    }
}
