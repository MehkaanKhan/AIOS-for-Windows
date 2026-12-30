#include "client/dashboard_view.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace {

constexpr int kMinWidth = 110, kMinHeight = 28;
constexpr std::size_t kMaxOutput = 2000;
constexpr std::size_t kHistory = 120;

std::string fixed(const char* format, double number) {
    char text[32];
    std::snprintf(text, sizeof text, format, number);
    return text;
}

void drawHeader(Screen& screen, const DashboardState& s, double nowMs) {
    screen.fill({0, 0, screen.width(), 1}, 0x141D3A);
    const std::string name = "AIOS";
    int x = 2;
    for (std::size_t i = 0; i < name.size(); ++i) {
        screen.put(x++, 0, static_cast<char32_t>(name[i]), mix(theme::kCyan, theme::kViolet, i / 3.0));
    }
    x = screen.text(x + 1, 0, "for Windows", theme::kDim);
    bool blink = static_cast<long long>(nowMs / 600) % 2 == 0;
    Color light = s.online ? (blink ? theme::kGreen : mix(theme::kGreen, theme::kBack, 0.5)) : theme::kRed;
    screen.put(x + 3, 0, U'\u25CF', light);
    if (!s.online) {
        screen.text(x + 5, 0, s.offline, theme::kRed);
        return;
    }
    screen.text(x + 5, 0, "worker running", theme::kGreen);
    long seconds = std::strtol(valueOf(s, "uptime", "0").c_str(), nullptr, 10);
    char right[128];
    std::snprintf(right, sizeof right, "PID %s   up %02ld:%02ld:%02ld   clients %s of 8   requests %s", valueOf(s, "pid").c_str(),
                  seconds / 3600, seconds / 60 % 60, seconds % 60, valueOf(s, "clients").c_str(), valueOf(s, "requests").c_str());
    screen.text(screen.width() - 2 - static_cast<int>(std::string(right).size()), 0, right, theme::kText);
}

void drawThreads(Screen& screen, const Rect& r, const DashboardState& s) {
    screen.panel(r, "THREADS IN THE WORKER", theme::kBlue);
    int y = r.y + 1, bottom = r.y + r.height - 1;
    auto row = [&](DWORD id, const std::string& role, const std::string& activity, const std::string& cpu, Color color) {
        if (y >= bottom) return;
        screen.put(r.x + 2, y, U'\u25CF', color);
        screen.text(r.x + 4, y, role, theme::kText, 8);
        screen.text(r.x + 13, y, std::to_string(id), theme::kDim, 6);
        screen.text(r.x + 20, y, activity, mix(color, theme::kText, 0.3), r.width - 29);
        screen.text(r.x + r.width - 2 - static_cast<int>(cpu.size()), y, cpu, theme::kDim);
        ++y;
    };
    // The handler of the command being replayed comes first. It usually ended long ago,
    // so it is drawn from the recorded steps, not from the live list.
    DWORD replayed = 0;
    if (const Play* play = s.pipeline.current(); play && !s.pipeline.finished()) {
        bool ended = false;
        for (std::size_t i = 0; i <= s.pipeline.scene() && i < play->scenes.size(); ++i) {
            const Scene& scene = play->scenes[i];
            if (scene.station == Station::Handler) replayed = scene.thread;
            if (scene.label == "ended") ended = true;
        }
        if (replayed) {
            row(replayed, "handler", ended ? "ended" : "replay: " + play->command, "new", ended ? theme::kDim : theme::kAmber);
        }
    }
    for (const ThreadInfo& t : s.threads) {
        if (t.id == replayed) continue;
        bool waits = t.activity.rfind("waits", 0) == 0 || t.activity.rfind("sleeps", 0) == 0;
        row(t.id, t.role, t.activity, fixed("%.0f ms", t.cpuUs / 1000.0), waits ? theme::kBlue : theme::kGreen);
    }
}

void drawPerformance(Screen& screen, const Rect& r, const DashboardState& s) {
    screen.panel(r, "CPU AND MEMORY", theme::kGreen);
    int x = r.x + 2, width = r.width - 4, barWidth = width - 12;
    double cpu = percentIn(valueOf(s, "cpu")), mem = percentIn(valueOf(s, "mem"));
    auto gauge = [&](int y, const char* name, double percent) {
        screen.text(x, y, name, theme::kText);
        screen.bar(x + 4, y, barWidth, std::max(percent, 0.0), theme::kGreen, theme::kRed);
        screen.text(x + 5 + barWidth, y, percent < 0 ? "      -" : fixed("%6.1f%%", percent), theme::kText);
    };
    gauge(r.y + 1, "CPU", cpu);
    // CPU history: every column is one sample, drawn in eighths of a row.
    int rows = r.height - 5;
    for (int i = 0; i < width && i < static_cast<int>(s.cpuHistory.size()); ++i) {
        double percent = s.cpuHistory[s.cpuHistory.size() - 1 - static_cast<std::size_t>(i)];
        int eighths = std::max(1, static_cast<int>(percent / 100 * rows * 8 + 0.5));
        for (int k = 0; k < rows && eighths > 0; ++k, eighths -= 8) {
            Color color = mix(theme::kCyan, theme::kViolet, rows > 1 ? static_cast<double>(k) / (rows - 1) : 0);
            screen.put(x + width - 1 - i, r.y + 1 + rows - k, static_cast<char32_t>(0x2580 + std::min(eighths, 8)), color);
        }
    }
    gauge(r.y + r.height - 3, "RAM", mem);
    std::string text = valueOf(s, "mem", "");
    std::size_t start = text.find(": ");
    if (start != std::string::npos) screen.text(x + 4, r.y + r.height - 2, text.substr(start + 2, text.find(" (") - start - 2), theme::kDim, width - 4);
}

void drawProcesses(Screen& screen, const Rect& r, const DashboardState& s) {
    screen.panel(r, "BUSIEST PROCESSES", theme::kAmber);
    int x = r.x + 2, width = r.width - 4, y = r.y + 1;
    int jobRows = std::min(static_cast<int>(s.jobs.size()), (r.height - 3) / 2);
    int processRows = r.height - 3 - std::max(jobRows, 1);
    for (const std::string& line : s.processes) {
        if (processRows == 0) break;
        std::istringstream in(line);  // PID, CPU %, working set, private, faults, name
        std::string pid, cpu, skip, name;
        if (!(in >> pid >> cpu >> skip >> skip >> skip) || !std::isdigit(static_cast<unsigned char>(pid[0])) ||
            !std::isdigit(static_cast<unsigned char>(cpu[0]))) continue;  // no number yet, or the note under the table
        std::getline(in >> std::ws, name);
        double percent = std::strtod(cpu.c_str(), nullptr);
        bool wide = width >= 36;  // room for a small bar
        screen.text(x, y, name, theme::kText, width - (wide ? 21 : 14));
        screen.text(x + width - (wide ? 20 : 13), y, pid, theme::kDim, 6);
        if (wide) screen.bar(x + width - 13, y, 6, percent * 4, theme::kGreen, theme::kRed);  // full at 25 %
        screen.text(x + width - 6, y, fixed("%5.1f%%", percent), theme::kText);
        ++y;
        --processRows;
    }
    y = r.y + r.height - 2 - std::max(jobRows, 1);
    for (int i = 1; i < r.width - 1; ++i) screen.put(r.x + i, y, U'\u2500', theme::kLine);
    screen.text(x, y++, " YOUR JOBS ", theme::kAmber);
    if (jobRows == 0) screen.text(x, y, "none yet, try: run notepad", theme::kDim, width);
    for (std::size_t i = s.jobs.size() - static_cast<std::size_t>(jobRows); i < s.jobs.size(); ++i, ++y) {
        std::istringstream in(s.jobs[i]);  // job, PID, state, exit code, command
        std::string id, pid, state, code, command;
        in >> id >> pid >> state >> code;
        std::getline(in >> std::ws, command);
        std::size_t slash = command.find_last_of("\\/");
        if (slash != std::string::npos) command = command.substr(slash + 1);
        Color color = state == "running" ? theme::kGreen : state == "suspended" ? theme::kAmber : theme::kDim;
        screen.put(x, y, U'\u25CF', color);
        screen.text(x + 2, y, pid, theme::kDim, 6);
        int next = screen.text(x + 9, y, state == "exited" ? "exited " + code : state, color, 14);
        screen.text(next + 1, y, command, theme::kText, x + width - next - 1);
    }
}

void drawOutput(Screen& screen, const Rect& r, const DashboardState& s) {
    screen.panel(r, s.scroll > 0 ? "OUTPUT (scrolled, PgDn to return)" : "OUTPUT", theme::kCyan);
    if (r.width <= 4 || r.height <= 2) return;
    std::vector<OutputLine> rows = visibleOutput(s, static_cast<std::size_t>(r.width - 4), static_cast<std::size_t>(r.height - 2));
    for (std::size_t i = 0; i < rows.size(); ++i) {
        screen.text(r.x + 2, r.y + static_cast<int>(rows.size() - i), rows[i].text, rows[i].color);
    }
}

void drawPrompt(Screen& screen, const DashboardState& s, double nowMs) {
    int y = screen.height() - 1;
    screen.fill({0, y, screen.width(), 1}, 0x141D3A);
    std::string hint = s.busy || !s.question.empty() ? "Esc cancels" : "help   PgUp/PgDn scroll   F2 speed   exit";
    int hintAt = screen.width() - 2 - static_cast<int>(hint.size());
    int x = s.question.empty() ? screen.text(1, y, "aios \xE2\x9D\xAF ", theme::kCyan)
                               : screen.text(1, y, s.question, theme::kAmber, hintAt - 16);
    if (!s.question.empty()) x = screen.text(x, y, " [y/N] ", 0xFFFFFF);
    // Show the end of a long line, where the user is typing.
    std::u32string typed = decodeUtf8(s.input);
    int room = std::max(1, hintAt - x - 3);
    std::size_t start = typed.size() > static_cast<std::size_t>(room) ? typed.size() - static_cast<std::size_t>(room) : 0;
    for (std::size_t i = start; i < typed.size(); ++i) screen.put(x++, y, typed[i], 0xFFFFFF);
    if (static_cast<long long>(nowMs / 500) % 2 == 0) screen.put(x, y, U'\u2588', theme::kCyan);
    screen.text(hintAt, y, hint, theme::kDim);
}

}  // namespace

std::string valueOf(const DashboardState& s, const char* key, const char* fallback) {
    auto it = s.values.find(key);
    return it == s.values.end() ? fallback : it->second;
}

double percentIn(const std::string& text) {
    std::size_t end = text.rfind('%');
    if (end == std::string::npos) return -1;
    std::size_t start = end;
    while (start > 0 && (std::isdigit(static_cast<unsigned char>(text[start - 1])) || text[start - 1] == '.')) --start;
    return start == end ? -1 : std::strtod(text.c_str() + start, nullptr);
}

std::vector<OutputLine> visibleOutput(const DashboardState& s, std::size_t width, std::size_t rows) {
    std::vector<OutputLine> result;
    if (width == 0) return result;
    std::size_t skip = static_cast<std::size_t>(std::max(s.scroll, 0));
    skip = std::min(skip, s.output.size() > rows ? s.output.size() - rows : 0);
    for (std::size_t i = s.output.size() - skip; i-- > 0 && result.size() < rows;) {
        std::u32string text = decodeUtf8(s.output[i].text);
        std::vector<OutputLine> lines;
        do {
            std::size_t length = std::min(width, text.size());
            if (length < text.size()) {  // break at a space, unless that leaves a very short row
                std::size_t space = text.rfind(U' ', length);
                if (space != std::u32string::npos && space > width / 2) length = space;
            }
            OutputLine line{"", s.output[i].color};
            for (std::size_t k = 0; k < length; ++k) appendUtf8(line.text, text[k]);
            lines.push_back(std::move(line));
            text.erase(0, length);
            if (!text.empty() && text[0] == U' ') text.erase(0, 1);
        } while (!text.empty());
        result.insert(result.end(), lines.rbegin(), lines.rend());
    }
    if (result.size() > rows) result.resize(rows);
    return result;
}

void applyUpdate(DashboardState& s, const std::string& body) {
    std::vector<ThreadInfo> threads;
    std::vector<std::string> processes, jobs;
    std::vector<ProcessRow> all;
    bool snapshot = false;
    std::istringstream in(body);
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() < 2 || line[1] != ' ') continue;
        std::string rest = line.substr(2);
        if (line[0] == 'E') {
            TraceEvent event;
            if (!trace::fromLine(rest, event)) continue;
            s.pipeline.add(event);
            if (event.step != Step::Reply || event.detail == "MORE") continue;
            bool refused = event.detail.rfind("ERR", 0) == 0;
            s.answers.push_back({GetTickCount64(), refused});
            if (s.answers.size() > 1000) s.answers.pop_front();
            ++(refused ? s.refused : s.answered);
        } else if (line[0] == 'S') {
            snapshot = true;
            std::size_t space = rest.find(' ');
            if (space != std::string::npos) s.values[rest.substr(0, space)] = rest.substr(space + 1);
        } else if (line[0] == 'T') {
            std::istringstream fields(rest);
            ThreadInfo t;
            if (!(fields >> t.id >> t.role >> t.cpuUs)) continue;
            std::getline(fields >> std::ws, t.activity);
            threads.push_back(std::move(t));
        } else if (line[0] == 'P') {
            processes.push_back(rest);
        } else if (line[0] == 'J') {
            jobs.push_back(rest);
        } else if (line[0] == 'A') {
            std::istringstream fields(rest);  // PID, parent, threads, name
            ProcessRow p;
            int count = 0;
            if (!(fields >> p.pid >> p.parent >> count)) continue;
            std::getline(fields >> std::ws, p.name);
            all.push_back(std::move(p));
        }
    }
    if (!all.empty()) s.all = std::move(all);
    if (!snapshot) return;
    s.threads = std::move(threads);
    s.processes = std::move(processes);
    s.jobs = std::move(jobs);
    double cpu = percentIn(s.values["cpu"]);
    if (cpu >= 0) s.cpuHistory.push_back(cpu);
    if (s.cpuHistory.size() > kHistory) s.cpuHistory.pop_front();
}

void addOutput(DashboardState& s, const std::string& text, Color color) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        s.output.push_back({line, color});
        if (s.scroll > 0) ++s.scroll;  // keep the lines that the user is reading in place
        if (s.output.size() > kMaxOutput) s.output.pop_front();
    }
}

void drawDashboard(Screen& screen, const DashboardState& s, double nowMs) {
    screen.clear();
    int width = screen.width(), height = screen.height();
    if (width < kMinWidth || height < kMinHeight) {
        screen.text(2, 1, "Please make this window larger", theme::kAmber);
        screen.text(2, 2, "It is " + std::to_string(width) + " x " + std::to_string(height) + ", the dashboard needs " +
                    std::to_string(kMinWidth) + " x " + std::to_string(kMinHeight), theme::kDim);
        return;
    }
    const int pipelineHeight = 10;
    int rest = height - 2 - pipelineHeight;
    int middle = std::min(14, 8 + std::max(0, rest - 18) / 3), bottom = rest - middle;
    drawHeader(screen, s, nowMs);
    s.pipeline.draw(screen, {0, 1, width, pipelineHeight}, nowMs);
    int y = 1 + pipelineHeight, a = width * 43 / 100, b = width * 28 / 100;
    drawThreads(screen, {0, y, a, middle}, s);
    drawPerformance(screen, {a, y, b, middle}, s);
    drawProcesses(screen, {a + b, y, width - a - b, middle}, s);
    y += middle;
    int output = width * 55 / 100;
    drawOutput(screen, {0, y, output, bottom}, s);
    s.pipeline.drawSteps(screen, {output, y, width - output, bottom});
    drawPrompt(screen, s, nowMs);
}
