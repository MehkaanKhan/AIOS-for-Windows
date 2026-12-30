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

struct DashboardState {
    explicit DashboardState(DWORD ownPid) : pipeline(ownPid) {}

    bool online = false;
    std::string offline = "The worker is not running. Type start";  // shown while not online
    std::map<std::string, std::string> values;  // pid, uptime, clients, requests, cpu, mem
    std::vector<ThreadInfo> threads;
    std::vector<std::string> processes;  // rows of top
    std::vector<std::string> jobs;       // rows of jobs
    std::deque<double> cpuHistory;       // percent, newest last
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

void drawDashboard(Screen& screen, const DashboardState& state, double nowMs);
