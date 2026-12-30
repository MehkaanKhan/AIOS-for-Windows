#include "gui/gui_view.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace {

constexpr Color kBack = 0x090B0D, kPanel = 0x13171A, kRaised = 0x1D2327, kWhite = 0xFFFFFF;
constexpr Color kText = 0xE6EAED, kDim = 0x8B969E, kFaint = 0x59636B;
constexpr Color kGreen = 0x34D399, kTeal = 0x5EEAD4, kAmber = 0xFBBF24, kRed = 0xF87171;

// The shared code uses the terminal's colours. This gives the matching one for the window.
Color tone(Color c) {
    switch (c) {
        case theme::kCyan: return kTeal;
        case theme::kBlue: return 0x7CC8F2;
        case theme::kViolet: return 0xB9ACF5;
        case theme::kDim: return kDim;
        case theme::kText: return kText;
        default: return c;
    }
}

Style sans(float size, Color color, bool bold = false, Align align = Align::Left) { return {size, color, Font::Sans, bold, align}; }
Style mono(float size, Color color, bool bold = false, Align align = Align::Left) { return {size, color, Font::Mono, bold, align}; }

std::string format(const char* pattern, double number) {
    char text[40];
    std::snprintf(text, sizeof text, pattern, number);
    return text;
}

std::string duration(long long us) {
    if (us < 0) return "";
    if (us < 1000) return std::to_string(us) + " \xC2\xB5s";
    return us < 1000000 ? format("%.1f ms", us / 1000.0) : format("%.2f s", us / 1000000.0);
}

bool waiting(const ThreadInfo& t) {
    return t.activity.rfind("waits", 0) == 0 || t.activity.rfind("sleeps", 0) == 0;
}

Color loadColor(double percent) { return percent >= 85 ? kRed : percent >= 65 ? kAmber : kGreen; }

}  // namespace

const Button* GuiView::hit(float x, float y) const {
    for (const Button& b : buttons_) {
        if (b.box.contains(x, y)) return &b;
    }
    return nullptr;
}

void GuiView::read(const DashboardState& s) {
    jobs_.clear();
    busy_.clear();
    for (const std::string& line : s.jobs) {  // job, PID, state, exit code, command
        std::istringstream in(line);
        Job job;
        if (!(in >> job.id >> job.pid >> job.state >> job.code)) continue;
        std::getline(in >> std::ws, job.command);
        jobs_.insert(jobs_.begin(), job);
    }
    // Jobs that still exist are more useful than ended ones.
    std::stable_partition(jobs_.begin(), jobs_.end(), [](const Job& j) { return j.state != "exited"; });
    for (const std::string& line : s.processes) {  // PID, CPU %, three numbers, name
        std::istringstream in(line);
        std::string pid, cpu, skip;
        if (!(in >> pid >> cpu >> skip >> skip >> skip) || !std::isdigit(static_cast<unsigned char>(pid[0])) ||
            !std::isdigit(static_cast<unsigned char>(cpu[0]))) continue;  // no number yet, or the note under the table
        Busy p;
        p.pid = std::strtoul(pid.c_str(), nullptr, 10);
        p.cpu = std::strtod(cpu.c_str(), nullptr);
        std::getline(in >> std::ws, p.name);
        busy_.push_back(p);
    }
}

void GuiView::draw(Canvas& canvas, float w, float h, const DashboardState& s, double nowMs, float mouseX, float mouseY) {
    c_ = &canvas;
    mouseX_ = mouseX;
    mouseY_ = mouseY;
    buttons_.clear();
    tip_.clear();
    read(s);
    globe_.update(s.all, nowMs);

    c_->background(w, h, kBack, kWhite, 0.055f);

    const float gap = 10, left = 12 + 50 + gap, sideWidth = 292;
    const float mainX = left + sideWidth + gap, mainWidth = w - 12 - mainX, bottom = h - 12;
    const float terminalHeight = std::clamp(h * 0.25f, 170.0f, 300.0f), metricHeight = 92;
    const float terminalY = bottom - terminalHeight, metricY = terminalY - gap - metricHeight;
    center({mainX, 62, mainWidth, metricY - gap - 62}, s, nowMs);
    rail({12, 12, 50, h - 24}, s);
    header({left, 12, w - 12 - left, 40}, s, nowMs);
    side({left, 62, sideWidth, bottom - 62}, s);
    metrics({mainX, metricY, mainWidth, metricHeight}, s);
    terminal_ = {mainX, terminalY, mainWidth * 0.6f - gap, terminalHeight};
    commandLine(terminal_, s, nowMs);
    timeline({mainX + mainWidth * 0.6f, terminalY, mainWidth * 0.4f, terminalHeight}, s);
    if (!tip_.empty()) {
        float width = c_->textWidth(tip_, sans(12, kText)) + 20;
        Box b{tipX_, tipY_ - 14, width, 28};
        c_->fill(b, kRaised, 1, 7);
        c_->outline(b, kWhite, 0.14f, 7);
        c_->text({b.x + 10, b.y, b.w, b.h}, tip_, sans(12, kText));
    }
    if (!s.question.empty()) dialog(w, h, s);
    c_ = nullptr;
}

void GuiView::panel(const Box& b, const std::string& title, const std::string& right) {
    c_->gradient(b, 0x191E22, 0.90f, kPanel, 0.88f, 12);
    c_->outline(b, kWhite, 0.075f, 12);
    if (!title.empty()) c_->text({b.x + 14, b.y + 8, b.w - 28, 22}, title, sans(13, kText, true));
    if (!right.empty()) c_->text({b.x + b.w / 2, b.y + 8, b.w / 2 - 14, 22}, right, mono(11, kDim, false, Align::Right));
}

bool GuiView::button(const Box& b, const std::string& action, bool enabled) {
    if (enabled) buttons_.push_back({b, action});
    return enabled && b.contains(mouseX_, mouseY_);
}

void GuiView::textButton(const Box& b, const std::string& label, const std::string& action, Color color, bool enabled) {
    bool over = button(b, action, enabled);
    c_->fill(b, over ? mix(kRaised, color, 0.25) : kRaised, 1, 7);
    c_->outline(b, over ? color : kWhite, over ? 0.6f : 0.09f, 7);
    Style style = sans(11.5f, over ? kWhite : color, false, Align::Center);
    style.alpha = enabled ? 1 : 0.4f;
    c_->text(b, label, style);
}

void GuiView::segments(const Box& b, int count, int lit, Color color) {
    float step = b.w / count;
    for (int i = 0; i < count; ++i) {
        c_->fill({b.x + i * step, b.y, std::max(1.0f, step - 2), b.h}, i < lit ? color : kWhite, i < lit ? 0.95f : 0.10f, 1);
    }
}

void GuiView::rail(const Box& b, const DashboardState& s) {
    panel(b);
    // The mark: a process with its threads around it.
    float x = b.midX(), y = b.y + 27;
    c_->glow(x, y, 24, kGreen, 0.35f);
    c_->arc(x, y, 12, -60, 200, kGreen, 1, 2.4f);
    c_->disc(x, y, 4.2f, kWhite);
    c_->disc(x + 12 * std::cos(-1.9f), y + 12 * std::sin(-1.9f), 2.4f, kTeal);

    const bool free = !s.busy && s.question.empty();
    float at = b.y + 62;
    auto item = [&](const char* icon, const std::string& tip, const std::string& action, Color color, bool enabled) {
        Box r{b.x + 7, at, b.w - 14, 36};
        bool over = button(r, action, enabled);
        c_->fill(r, over ? kGreen : kWhite, over ? 0.18f : 0.045f, 9);
        c_->text(r, icon, {15, over ? kWhite : color, Font::Icon, false, Align::Center, enabled ? 1 : 0.4f});
        if (over) {
            tip_ = tip;
            tipX_ = b.right() + 8;
            tipY_ = r.midY();
        }
        at += 44;
    };
    const bool question = !s.question.empty();
    item("\xEE\x9F\xA8", s.online ? "Stop the worker" : "Start the worker", s.online ? "stop" : "start", s.online ? kGreen : kRed, free);
    item("\xEE\xB1\x8A", std::string("Replay speed: ") + s.pipeline.speedName() + " (F2)", "@speed", kText, !question);
    item("\xEE\x9D\x9C", "Clear the command line", "@clear", kText, !question);
    item("\xEE\xA2\x97", "Show all commands", "help", kText, free);
}

void GuiView::header(const Box& b, const DashboardState& s, double nowMs) {
    c_->text({b.x + 4, b.y, 200, b.h}, "AIOS Command Center", sans(17, kText, true));
    float x = b.x + 196;
    const std::string status = s.online ? "Worker running" : s.offline;
    const Color color = s.online ? kGreen : kRed;
    Box pill{x, b.y + 8, c_->textWidth(status, sans(12, color)) + 36, 24};
    c_->fill(pill, color, 0.12f, 12);
    c_->outline(pill, color, 0.35f, 12);
    float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(nowMs / 350));
    c_->glow(pill.x + 14, pill.midY(), 9, color, 0.4f + 0.5f * pulse);
    c_->disc(pill.x + 14, pill.midY(), 3, color);
    c_->text({pill.x + 25, pill.y, pill.w, pill.h}, status, sans(12, color));

    float right = b.right() - 4;
    auto value = [&](const char* name, const std::string& text) {
        float width = c_->textWidth(text, mono(13, kText));
        c_->text({right - width - 2, b.y, width + 4, b.h}, text, mono(13, kText));
        right -= width + 8;
        width = c_->textWidth(name, sans(11.5f, kDim));
        c_->text({right - width - 2, b.y, width + 4, b.h}, name, sans(11.5f, kDim));
        right -= width + 24;
    };
    SYSTEMTIME t;
    GetLocalTime(&t);
    char text[32];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    value("Time", text);
    if (!s.online) return;
    long up = std::strtol(valueOf(s, "uptime", "0").c_str(), nullptr, 10);
    std::snprintf(text, sizeof text, "%02ld:%02ld:%02ld", up / 3600, up / 60 % 60, up % 60);
    value("Uptime", text);
    value("Worker PID", valueOf(s, "pid"));
    if (!s.all.empty()) value("Processes on this PC", std::to_string(s.all.size()));
}

void GuiView::side(const Box& b, const DashboardState& s) {
    const bool free = !s.busy && s.question.empty() && s.online;
    const float x = b.x + 12, width = b.w - 24;

    // My jobs: about a third of the height.
    const int slots = std::max(2, static_cast<int>((b.h * 0.40f - 40) / 64));
    Box jobs{b.x, b.y, b.w, 40.0f + slots * 64};
    panel(jobs, "My jobs", std::to_string(jobs_.size()));
    float y = jobs.y + 36;
    if (jobs_.empty()) {
        c_->text({x + 2, y, width, 40}, "Programs that you start appear here. Press Run Notepad below, or type run and a name.",
                 {12, kDim, Font::Sans, false, Align::Left, 1, true});
    }
    for (int i = 0; i < slots && i < static_cast<int>(jobs_.size()); ++i, y += 64) {
        const Job& job = jobs_[static_cast<std::size_t>(i)];
        const bool ended = job.state == "exited", paused = job.state == "suspended";
        const Color color = ended ? kFaint : paused ? kAmber : kGreen;
        Box r{x, y, width, 58};
        c_->fill(r, kWhite, 0.04f, 8);
        c_->fill({r.x, r.y + 10, 3, 38}, color, 1, 1.5f);
        c_->text({r.x + 12, r.y + 6, width - 100, 20}, job.command, sans(13, ended ? kDim : kText, true));
        c_->text({r.x + 12, r.y + 30, 110, 20}, "PID " + std::to_string(job.pid), mono(11, kDim));
        c_->text({r.right() - 98, r.y + 6, 88, 20}, ended ? "exited, " + job.code : job.state, sans(11.5f, color, false, Align::Right));
        if (ended) continue;
        const std::string pid = std::to_string(job.pid);
        textButton({r.right() - 134, r.y + 29, 70, 22}, paused ? "Resume" : "Suspend", (paused ? "resume " : "suspend ") + pid, paused ? kGreen : kAmber, free);
        textButton({r.right() - 58, r.y + 29, 50, 22}, "End", "kill " + pid, kRed, free);
    }

    // Commands to try.
    struct Quick {
        const char *label, *command;
        Color color;
    };
    static const Quick quick[] = {{"Run Notepad", "run notepad", kGreen}, {"List processes", "ps", kText},
                                  {"Scheduling lab", "lab sched", kTeal}, {"Page fault lab", "lab pagefault", kTeal},
                                  {"Process tree", "tree", kText},        {"Try to kill System", "kill 4", kRed}};
    Box tryBox{b.x, jobs.bottom() + 10, b.w, 138};
    panel(tryBox, "Quick commands");
    for (int i = 0; i < 6; ++i) {
        Box r{x + (i % 2) * (width / 2 + 3), tryBox.y + 36 + static_cast<float>(i / 2) * 32, width / 2 - 3, 27};
        textButton(r, quick[i].label, quick[i].command, quick[i].color, free);
    }

    Box busy{b.x, tryBox.bottom() + 10, b.w, b.bottom() - tryBox.bottom() - 10};
    panel(busy, "Busiest processes", "CPU");
    y = busy.y + 36;
    const float legend = busy.bottom() - 30;
    for (const Busy& p : busy_) {
        if (y + 24 > legend - 4) break;
        c_->text({x + 2, y, width - 142, 22}, p.name, sans(12, kText));
        c_->text({x + width - 140, y, 46, 22}, std::to_string(p.pid), mono(10.5f, kFaint, false, Align::Right));
        segments({x + width - 86, y + 7, 40, 8}, 8, std::min(8, static_cast<int>(std::ceil(p.cpu / 3))), loadColor(p.cpu * 3));  // full at 24 %
        c_->text({x + width - 46, y, 46, 22}, format("%.1f%%", p.cpu), mono(11, kText, false, Align::Right));
        y += 24;
    }
    // What the lights on the globe mean.
    c_->line(x, legend, x + width, legend, kWhite, 0.08f);
    float at = x + 6;
    auto entry = [&](const char* name, Color color, bool ring) {
        if (ring) c_->ring(at, legend + 15, 3.6f, color, 1, 2);
        else c_->disc(at, legend + 15, 2, color);
        c_->text({at + 8, legend + 4, 70, 22}, name, sans(11, kDim));
        at += c_->textWidth(name, sans(11, kDim)) + 23;
    };
    entry("Process", 0xBFE9DC, false);
    entry("Busy or a job", kGreen, true);
    entry("Suspended", kAmber, true);
    entry("Ended", kRed, true);
}

void GuiView::center(const Box& b, const DashboardState& s, double nowMs) {
    const float radius = std::min((b.h - 84) / 2.26f, b.w * 0.24f);
    const float cx = b.midX(), cy = b.y + radius * 1.14f + std::max(0.0f, (b.h - 84 - radius * 2.26f) / 2);
    const float orbitY = cy + radius * 0.36f, orbitX = b.w / 2 - 24, orbitDepth = radius * 0.74f;
    const float first = 0.5f * std::min(130.0f, b.w / kStations), span = b.w - 2 * first;
    // A place on the orbit; at 0 is the first station and 7 the last one.
    auto stationX = [&](float at) { return b.x + first + span * at / (kStations - 1); };
    auto orbitAt = [&](float x) {
        float u = std::clamp((x - cx) / orbitX, -1.0f, 1.0f);
        return orbitY + orbitDepth * std::sqrt(1 - u * u);
    };
    constexpr float kLane = 62;  // replies and log lines travel below the stations

    const float pi = 3.14159265f;
    for (int i = 0; i < 48; ++i) {  // the far half of the orbit goes behind the globe
        float a = pi + pi * i / 48, n = pi + pi * (i + 1) / 48;
        c_->line(cx + orbitX * std::cos(a), orbitY + orbitDepth * std::sin(a), cx + orbitX * std::cos(n), orbitY + orbitDepth * std::sin(n), kTeal, 0.10f);
    }
    std::map<DWORD, double> busy;
    std::map<DWORD, std::string> jobs;
    for (const Busy& p : busy_) busy[p.pid] = p.cpu;
    for (const Job& j : jobs_) {
        if (j.state != "exited") jobs[j.pid] = j.state;
    }
    globe_.draw(*c_, cx, cy, radius, nowMs, busy, jobs);

    const float cardHeight = orbitY - 14 - b.y;
    commandCard({b.x, b.y, std::min(286.0f, b.w * 0.31f), cardHeight}, s);
    const float threadWidth = std::min(262.0f, b.w * 0.29f);
    threadCard({b.right() - threadWidth, b.y, threadWidth, cardHeight}, s);

    // The near half, with the return lane.
    auto path = [&](float fromX, float toX, float below, Color color, float alpha, float width) {
        const int steps = 40;
        for (int i = 0; i < steps; ++i) {
            float x1 = fromX + (toX - fromX) * i / steps, x2 = fromX + (toX - fromX) * (i + 1) / steps;
            c_->line(x1, orbitAt(x1) + below, x2, orbitAt(x2) + below, color, alpha, width);
        }
    };
    path(stationX(0), stationX(kStations - 1), 0, kTeal, 0.30f, 1.2f);
    path(stationX(0), stationX(kStations - 1), kLane, kWhite, 0.09f, 1);

    const Pipeline& line = s.pipeline;
    const Play* play = line.current();
    const Scene* latest[kStations] = {};
    const Scene* now = nullptr;
    const double progress = line.progress(nowMs);
    if (play) {
        for (std::size_t i = 0; i <= line.scene() && i < play->scenes.size(); ++i) {
            if (i < line.scene() || progress > 0.8) latest[static_cast<int>(play->scenes[i].station)] = &play->scenes[i];
        }
        if (!line.finished()) now = &play->scenes[line.scene()];
    }
    static const char* const names[] = {"You", "Parser", "Named pipe", "Listener", "Handler", "Module", "Windows", "Logger"};
    static const char* const roles[] = {"the client", "fixed grammar", "\\\\.\\pipe\\aios", "one thread", "one per client", "C++ code", "Win32 API", "one thread"};
    const float pillWidth = std::min(120.0f, span / (kStations - 1) - 8);
    const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(nowMs / 140));
    for (int i = 0; i < kStations; ++i) {
        const float x = stationX(static_cast<float>(i)), y = orbitAt(x);
        const Scene* seen = latest[i];
        const bool active = now && static_cast<int>(now->station) == i && progress > 0.8;
        const Color color = seen ? tone(seen->color) : kFaint;
        if (active) c_->glow(x, y, 26 + 8 * pulse, color, 0.9f);
        c_->disc(x, y, 5.5f, kBack);
        c_->ring(x, y, 5, color, 1, 2);
        if (seen) c_->disc(x, y, 2.4f, color);
        Box pill{x - pillWidth / 2, y + 12, pillWidth, 40};
        c_->fill(pill, active ? mix(kPanel, color, 0.22) : kPanel, 0.94f, 9);
        c_->outline(pill, seen ? color : kWhite, active ? 0.9f : seen ? 0.35f : 0.09f, 9);
        c_->text({pill.x + 4, pill.y + 3, pill.w - 8, 18}, names[i], sans(11.5f, seen ? kWhite : kDim, true, Align::Center));
        std::string label = roles[i];
        if (seen) {
            label = seen->label.empty() ? play->command : seen->label;
            if (seen->thread && (i == 3 || i == 4)) label = "thread " + std::to_string(seen->thread);
        }
        c_->text({pill.x + 4, pill.y + 19, pill.w - 8, 17}, label, sans(10.5f, seen ? color : kFaint, false, Align::Center));
    }

    if (Pipeline::Travel move; line.travel(nowMs, move)) {
        const Color color = tone(move.color);
        const float below = move.below ? kLane : 0;
        const float from = stationX(static_cast<float>(move.from)), to = stationX(static_cast<float>(move.to));
        path(from, to, below, color, 0.35f, 1.6f);
        for (int tail = 16; tail >= 0; --tail) {
            float part = static_cast<float>(move.part) - tail * 0.014f;
            if (part < 0) continue;
            float x = from + (to - from) * part, y = orbitAt(x) + below;
            float strength = 1 - tail / 17.0f;
            if (tail == 0) c_->glow(x, y, 24, color, 1);
            c_->disc(x, y, 1.2f + 3.6f * strength, tail == 0 ? kWhite : color, strength);
        }
    }
}

void GuiView::commandCard(const Box& b, const DashboardState& s) {
    panel(b);
    const float x = b.x + 14, width = b.w - 28;
    const Play* play = s.pipeline.current();
    if (!play) {
        c_->text({x, b.y + 10, width, 24}, "Every light is a real process", sans(14, kText, true));
        c_->text({x, b.y + 38, width, b.h - 44},
                 "This globe is your PC. Type a command below or press a button, and follow it from you, through the "
                 "named pipe, to a new thread in the worker and on to Windows.",
                 {12.5f, kDim, Font::Sans, false, Align::Left, 1, true});
        return;
    }
    const std::size_t last = std::min(s.pipeline.scene(), play->scenes.size() - 1);
    const Scene& scene = play->scenes[last];
    const Scene* reply = nullptr;
    for (std::size_t i = 0; i <= last; ++i) {
        if (play->scenes[i].station == Station::User && play->scenes[i].below) reply = &play->scenes[i];
    }
    const std::string status = reply ? reply->label : "running";
    const Color color = reply ? tone(reply->color) : kTeal;
    float chip = std::min(width * 0.55f, c_->textWidth(status, sans(11, color)) + 18);
    c_->text({x, b.y + 9, width - chip - 6, 24}, play->command.empty() ? "command" : play->command, mono(15, kWhite, true));
    Box pill{b.right() - 14 - chip, b.y + 11, chip, 20};
    c_->fill(pill, color, 0.14f, 10);
    c_->outline(pill, color, 0.35f, 10);
    c_->text(pill, status, sans(11, color, false, Align::Center));

    std::string from = play->request ? "Request " + std::to_string(play->request) + ", PID " + std::to_string(play->client) : "Handled inside the client";
    c_->text({x, b.y + 33, width, 18}, from, mono(10.5f, kDim));
    c_->text({x, b.y + 55, width, 36}, scene.text, {12.5f, tone(scene.color), Font::Sans, false, Align::Left, 1, true});
    if (play->request) {
        c_->text({x, b.y + 92, width, 18}, std::string("OS concept: ") + noteFor(play->command).concept_, sans(11, kDim));
    }
    c_->line(x, b.y + 114, b.right() - 14, b.y + 114, kWhite, 0.09f);

    // The newest steps with the real time, measured in the worker.
    int rows = std::max(0, static_cast<int>((b.h - 122) / 19));
    std::size_t start = last + 1 > static_cast<std::size_t>(rows) ? last + 1 - static_cast<std::size_t>(rows) : 0;
    float y = b.y + 118;
    for (std::size_t i = start; i <= last; ++i, y += 19) {
        const Scene& step = play->scenes[i];
        const bool newest = i == last && !s.pipeline.finished();
        c_->disc(x + 3, y + 9.5f, 2.5f, tone(step.color));
        c_->text({x + 13, y, width - 72, 19}, step.brief.empty() ? step.text : step.brief, sans(11.5f, newest ? kWhite : kDim));
        c_->text({x + width - 60, y, 60, 19}, duration(step.us), mono(10, newest ? kText : kFaint, false, Align::Right));
    }
}

void GuiView::threadCard(const Box& b, const DashboardState& s) {
    panel(b, "Worker threads", std::to_string(s.threads.size()));
    const float x = b.x + 14, width = b.w - 28;
    float y = b.y + 36;
    auto row = [&](DWORD id, const std::string& role, const std::string& activity, Color color) {
        if (y + 34 > b.bottom() - 4) return;
        c_->fill({b.x + 8, y, b.w - 16, 32}, kWhite, 0.035f, 7);
        c_->glow(x + 5, y + 16, 9, color, 0.5f);
        c_->disc(x + 5, y + 16, 2.8f, color);
        c_->text({x + 17, y + 1, width - 70, 16}, role, sans(11.5f, kText, true));
        c_->text({x + 17, y + 15, width - 17, 15}, activity, sans(10.5f, mix(color, kDim, 0.45)));
        c_->text({x + width - 60, y + 1, 60, 16}, std::to_string(id), mono(10.5f, kDim, false, Align::Right));
        y += 36;
    };
    // The handler being replayed has usually ended already, so it comes from the recording.
    DWORD replayed = 0;
    if (const Play* play = s.pipeline.current(); play && !s.pipeline.finished()) {
        bool ended = false;
        for (std::size_t i = 0; i <= s.pipeline.scene() && i < play->scenes.size(); ++i) {
            if (play->scenes[i].station == Station::Handler) replayed = play->scenes[i].thread;
            if (play->scenes[i].label == "ended") ended = true;
        }
        if (replayed) row(replayed, "handler (replay)", ended ? "ended" : "works on " + play->command, ended ? kFaint : kAmber);
    }
    if (s.threads.empty()) {
        c_->text({x, y, width, 40}, "The worker is not running, so it has no threads.", {12, kDim, Font::Sans, false, Align::Left, 1, true});
    }
    for (const ThreadInfo& t : s.threads) {
        if (t.id != replayed) row(t.id, t.role, t.activity, waiting(t) ? 0x7CC8F2 : kGreen);
    }
}

void GuiView::metrics(const Box& b, const DashboardState& s) {
    const float gap = 10, width = (b.w - 4 * gap) / 5;
    auto card = [&](int i) {
        Box r{b.x + i * (width + gap), b.y, width, b.h};
        panel(r);
        return r;
    };
    auto gauge = [&](const Box& r, const char* name, double percent, const std::string& detail) {
        const float x = r.x + 44, y = r.midY() + 4;
        const Color color = loadColor(percent);
        c_->arc(x, y, 28, 135, 405, kWhite, 0.10f, 6);
        if (percent >= 0) c_->arc(x, y, 28, 135, 135 + 2.7f * static_cast<float>(std::clamp(percent, 1.0, 100.0)), color, 1, 6);
        c_->text({x - 28, y - 11, 56, 22}, percent < 0 ? "-" : format("%.0f", percent), mono(16, kText, true, Align::Center));
        c_->text({r.x + 84, r.y + 20, r.w - 92, 20}, name, sans(12.5f, kText, true));
        c_->text({r.x + 84, r.y + 41, r.w - 92, 34}, detail, {11, kDim, Font::Sans, false, Align::Left, 1, true});
    };
    auto numbers = [&](const Box& r, const char* name, const std::string& big, const std::string& detail) {
        c_->text({r.x + 14, r.y + 8, r.w - 28, 20}, name, sans(12.5f, kText, true));
        c_->text({r.x + 14, r.y + 28, r.w - 28, 28}, big, mono(20, kText, true));
        float used = c_->textWidth(big, mono(20, kText, true));
        c_->text({r.x + 22 + used, r.y + 34, r.w - 34 - used, 20}, detail, sans(11, kDim));
    };
    gauge(card(0), "CPU", percentIn(valueOf(s, "cpu", "")), "percent busy");
    std::string memory = valueOf(s, "mem", ""), amount = "in use";
    std::size_t start = memory.find(": ");
    if (start != std::string::npos) amount = memory.substr(start + 2, memory.find(" (") - start - 2);
    gauge(card(1), "Memory", percentIn(memory), amount);

    Box r = card(2);
    int sleeping = static_cast<int>(std::count_if(s.threads.begin(), s.threads.end(), waiting));
    int threads = static_cast<int>(s.threads.size());
    numbers(r, "Threads", std::to_string(threads), std::to_string(threads - sleeping) + " working, " + std::to_string(sleeping) + " waiting");
    segments({r.x + 14, r.bottom() - 22, r.w - 28, 9}, std::max(threads, 12), threads - sleeping, kGreen);

    r = card(3);
    unsigned long long total = s.answered + s.refused;
    numbers(r, "Commands", std::to_string(total), std::to_string(s.refused) + " refused");
    const int bars = 24;
    int bad = total ? static_cast<int>(std::lround(static_cast<double>(s.refused) * bars / static_cast<double>(total))) : 0;
    if (s.refused && bad == 0) bad = 1;
    Box strip{r.x + 14, r.bottom() - 22, r.w - 28, 9};
    segments(strip, bars, total ? bars : 0, kGreen);
    if (bad) {
        float step = strip.w / bars;
        for (int i = bars - bad; i < bars; ++i) c_->fill({strip.x + i * step, strip.y, step - 2, strip.h}, kRed, 1, 1);
    }

    r = card(4);
    int clients = std::atoi(valueOf(s, "clients", "0").c_str());
    if (!s.online) clients = 0;
    numbers(r, "Pipe clients", std::to_string(clients), "of 8 slots");
    segments({r.x + 14, r.bottom() - 22, r.w - 28, 9}, 8, clients, clients >= 8 ? kRed : kTeal);
}

void GuiView::timeline(const Box& b, const DashboardState& s) {
    panel(b, "Last 60 seconds");
    float right = b.right() - 14;
    auto key = [&](const char* name, Color color) {
        float width = c_->textWidth(name, sans(11, kDim));
        c_->text({right - width - 2, b.y + 8, width + 4, 22}, name, sans(11, kDim));
        c_->disc(right - width - 9, b.y + 19.5f, 2.8f, color);
        right -= width + 24;
    };
    key("refused", kRed);
    key("command", kGreen);
    key("CPU", 0x7CC8F2);

    const float x = b.x + 44, width = b.w - 58, top = b.y + 42, axis = b.bottom() - 62, height = axis - top;
    for (int percent = 0; percent <= 100; percent += 50) {
        float y = axis - height * percent / 100;
        c_->line(x, y, x + width, y, kWhite, percent ? 0.06f : 0.18f);
        c_->text({b.x + 4, y - 9, 34, 18}, std::to_string(percent) + "%", mono(9.5f, kFaint, false, Align::Right));
    }
    // Two samples a second, so 120 bars.
    const float step = width / 120;
    for (std::size_t i = 0; i < s.cpuHistory.size() && i < 120; ++i) {
        double percent = std::clamp(s.cpuHistory[s.cpuHistory.size() - 1 - i], 0.0, 100.0);
        float bar = std::max(1.0f, height * static_cast<float>(percent) / 100);
        c_->fill({x + width - (static_cast<float>(i) + 1) * step, axis - bar, std::max(1.0f, step - 1), bar},
                 mix(0x2F6F8F, 0x7CC8F2, percent / 100 + 0.2), 0.95f, 0.8f);
    }
    // Commands hang below the axis; several at the same moment make a longer bar.
    const unsigned long long tick = GetTickCount64();
    std::map<int, std::pair<int, int>> counts;
    for (const Answer& a : s.answers) {
        unsigned long long age = tick - a.tick;
        if (age < 60000) ++(a.refused ? counts[static_cast<int>(age / 500)].second : counts[static_cast<int>(age / 500)].first);
    }
    for (const auto& [slot, count] : counts) {
        float at = x + width - (static_cast<float>(slot) + 1) * step, y = axis + 4;
        const float unit = 8;
        float good = std::min(26.0f, count.first * unit), bad = std::min(26.0f - std::min(good, 18.0f), count.second * unit);
        if (count.second) good = std::min(good, 18.0f);
        c_->fill({at, y, std::max(2.5f, step - 1), good}, kGreen, 1, 1);
        c_->fill({at, y + good, std::max(2.5f, step - 1), bad}, kRed, 1, 1);
    }
    for (int i = 0; i <= 4; ++i) {
        std::string text = i == 4 ? "now" : "-" + std::to_string(60 - i * 15) + " s";
        float at = x + width * i / 4;
        c_->text({i == 4 ? at - 60 : i == 0 ? at : at - 30, b.bottom() - 26, 60, 18}, text,
                 mono(9.5f, kFaint, false, i == 4 ? Align::Right : i == 0 ? Align::Left : Align::Center));
    }
}

void GuiView::commandLine(const Box& b, const DashboardState& s, double nowMs) {
    panel(b, "Command line", s.scroll ? "scrolled up " + std::to_string(s.scroll) : "");
    const float x = b.x + 14, width = b.w - 28, lineHeight = 17;
    const Style text = mono(12, kText);
    const float letter = c_->textWidth("MMMMMMMMMM", text) / 10;
    Box input{b.x + 8, b.bottom() - 40, b.w - 16, 32};

    const float top = b.y + 34;
    const std::size_t rows = static_cast<std::size_t>(std::max(0.0f, (input.y - 6 - top) / lineHeight));
    const std::vector<OutputLine> lines = visibleOutput(s, static_cast<std::size_t>(std::max(10.0f, width / letter)), rows);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        c_->text({x, input.y - 6 - (static_cast<float>(i) + 1) * lineHeight, width + 8, lineHeight}, lines[i].text, mono(12, tone(lines[i].color)));
    }

    c_->fill(input, 0x07090A, 0.9f, 8);
    c_->outline(input, s.busy ? kAmber : kGreen, 0.45f, 8);
    c_->text({input.x + 11, input.y, 20, input.h}, "\xE2\x9D\xAF", mono(13, s.busy ? kAmber : kGreen, true));
    const float at = input.x + 30, room = input.w - 44;
    if (s.input.empty()) {
        c_->text({at + 8, input.y, room, input.h}, s.busy ? "Working. Press Esc to cancel" : "Type a command, for example: top 5", sans(12.5f, kFaint));
    }
    // A long line shows its end, where the user is typing.
    std::u32string all = decodeUtf8(s.input);
    const Style typed = mono(13, kText);
    std::size_t fit = static_cast<std::size_t>(room / (c_->textWidth("MMMMMMMMMM", typed) / 10));
    if (all.size() > fit) all.erase(0, all.size() - fit);
    std::string shown;
    for (char32_t ch : all) appendUtf8(shown, ch);
    c_->text({at, input.y, room + 8, input.h}, shown, typed);
    if (static_cast<long long>(nowMs / 530) % 2 == 0) {
        c_->fill({at + (shown.empty() ? 0 : c_->textWidth(shown, typed)) + 1, input.y + 8, 1.6f, input.h - 16}, kGreen);
    }
}

void GuiView::dialog(float width, float height, const DashboardState& s) {
    buttons_.clear();  // nothing else can be pressed now
    c_->fill({0, 0, width, height}, 0x000000, 0.62f);
    Box b{width / 2 - 230, height / 2 - 92, 460, 184};
    c_->glow(b.midX(), b.midY(), 330, kAmber, 0.14f);
    c_->fill(b, 0x171C1F, 1, 14);
    c_->outline(b, kAmber, 0.45f, 14);
    c_->text({b.x + 22, b.y + 18, 30, 26}, "\xEE\x9E\xBA", {19, kAmber, Font::Icon});
    c_->text({b.x + 54, b.y + 18, b.w - 76, 26}, "Please confirm", sans(16, kText, true));
    std::string question = s.question;
    std::size_t hint = question.find(" [y/N]");
    if (hint != std::string::npos) question.erase(hint, 6);
    c_->text({b.x + 22, b.y + 56, b.w - 44, 68}, question, {13.5f, kText, Font::Sans, false, Align::Left, 1, true});
    c_->text({b.x + 22, b.bottom() - 46, 180, 30}, "Or press Y or N", sans(11.5f, kDim));
    textButton({b.right() - 212, b.bottom() - 48, 92, 32}, "No, keep it", "@no", kText, true);
    textButton({b.right() - 112, b.bottom() - 48, 90, 32}, "Yes", "@yes", kAmber, true);
}
