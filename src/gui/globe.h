// The globe: every light on it is a process that is running on this PC.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "client/dashboard_view.h"
#include "gui/canvas.h"

class Globe {
public:
    // busy: PID -> CPU percent of the busiest processes. jobs: PIDs started with run.
    void update(const std::vector<ProcessRow>& all, double nowMs);
    void draw(Canvas& canvas, float x, float y, float radius, double nowMs,
              const std::map<DWORD, double>& busy, const std::map<DWORD, std::string>& jobs) const;

private:
    struct Point {
        float x = 0, y = 0, z = 0;
    };
    struct Light {
        Point at;
        DWORD parent = 0;
        std::string name;
        double born = 0;      // when it appeared, for a flash
        double ended = -1;    // when it disappeared; -1: still running
    };
    static Point place(unsigned seed);
    static Point beside(const Point& p, unsigned seed, float distance);

    std::map<DWORD, Light> lights_;
    bool first_ = true;
};
