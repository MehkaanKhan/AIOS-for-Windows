// Replays, slowly enough to watch, the steps that the worker recorded for each request.
#pragma once
#include <windows.h>

#include <deque>
#include <string>
#include <vector>

#include "client/screen.h"
#include "common/trace.h"

// The stations of the picture, from left to right.
enum class Station { User, Parser, Pipe, Listener, Handler, Module, Windows, Logger };
constexpr int kStations = 8;

struct Scene {
    Station station = Station::User;
    std::string text;          // what happens, in plain words
    Color color = theme::kCyan;
    bool below = false;        // travels on the lower lane: replies and log lines
    long long us = -1;         // microseconds since the listener accepted; -1: not measured
    DWORD thread = 0;
    std::string label;         // short text shown inside the station
    std::string brief;         // for the list of steps; empty: use text
};

struct Play {
    unsigned long long request = 0;  // 0: the command never reached the worker
    std::string command;
    DWORD client = 0;
    std::vector<Scene> scenes;
    bool complete = false;           // no more scenes will come
    unsigned long long startUs = 0;
};

// Which part of the worker answers a command, and what it teaches.
struct CommandNote {
    const char* command;
    const char* module;
    const char* concept_;
};
const CommandNote& noteFor(const std::string& command);

class Pipeline {
public:
    explicit Pipeline(DWORD ownPid) : ownPid_(ownPid) {}

    void add(const TraceEvent& event);
    // A command that ends inside the client: help, start, lab pagefault, or a syntax error.
    void addLocal(const std::string& command, const std::string& explanation, bool failed);
    void workerGone();  // no more events will come for unfinished requests

    void update(double nowMs);
    void nextSpeed();
    const char* speedName() const;

    // The packet on its way between two stations. Returns false while nothing moves.
    struct Travel {
        int from = 0, to = 0;
        bool below = false;
        double part = 0;  // 0 at the start, 1 at the end
        Color color = 0;
    };
    bool travel(double nowMs, Travel& travel) const;
    double progress(double nowMs) const;  // of the current scene; 1: arrived

    // The play on screen, or nullptr before the first one.
    const Play* current() const { return hasCurrent_ ? &current_ : nullptr; }
    std::size_t scene() const { return scene_; }
    bool finished() const { return finished_; }
    int skipped() const { return skipped_; }

    void draw(Screen& screen, const Rect& area, double nowMs) const;
    void drawSteps(Screen& screen, const Rect& area) const;

private:
    Play* find(unsigned long long request);
    double duration() const;

    DWORD ownPid_;
    std::deque<Play> waiting_;
    Play current_;
    bool hasCurrent_ = false;
    bool finished_ = false;
    std::size_t scene_ = 0;
    double sceneStart_ = 0;
    int speed_ = 1;
    int skipped_ = 0;
};
