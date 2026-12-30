// What the dashboard shows. Only drawing: no pipe, keyboard or threads here.
#pragma once
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "client/pipeline.h"
#include "client/screen.h"
#include "common/trace.h"

struct OutputLine {
    std::string text;
    Color color = theme::kText;
};

// One process of the whole PC, for the globe.
struct ProcessRow {
    DWORD pid = 0, parent = 0;
    std::string name;
};

// A command that was answered: when, and whether it was refused.
struct Answer {
    unsigned long long tick = 0;
    bool refused = false;
};

struct DashboardState {
    explicit DashboardState(DWORD ownPid) : pipeline(ownPid) {}

    bool online = false;
    std::string offline = "The worker is not running. Type start";  // shown while not online
    std::map<std::string, std::string> values;  // pid, uptime, clients, requests, cpu, mem
    std::vector<ThreadInfo> threads;
    std::vector<std::string> processes;  // rows of top
    std::vector<std::string> jobs;       // rows of jobs
    std::deque<double> cpuHistory;       // percent, newest last
    std::vector<ProcessRow> all;         // every process, updated every 2 seconds
    std::deque<Answer> answers;          // newest last
    unsigned long long answered = 0, refused = 0;
    Pipeline pipeline;

    std::deque<OutputLine> output;
    int scroll = 0;  // lines above the newest
    std::string input;
    std::string question;  // not empty: waiting for y or n
    bool busy = false;     // a command is still running
};

// Adds one update of the worker's "watch" stream.
void applyUpdate(DashboardState& state, const std::string& body);
void addOutput(DashboardState& state, const std::string& text, Color color);

// The rows of output that fit, newest first. Long lines are broken between words.
std::vector<OutputLine> visibleOutput(const DashboardState& state, std::size_t width, std::size_t rows);

// The number before the last % sign, or -1.
double percentIn(const std::string& text);
std::string valueOf(const DashboardState& state, const char* key, const char* fallback = "-");

void drawDashboard(Screen& screen, const DashboardState& state, double nowMs);
