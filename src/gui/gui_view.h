// Draws the command centre and knows where its buttons are. No pipe or threads here.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "client/dashboard_view.h"
#include "gui/canvas.h"
#include "gui/globe.h"

struct Button {
    Box box;
    std::string action;  // a command to type for the user, or one of: @speed @clear @yes @no
};

class GuiView {
public:
    static constexpr float kMinWidth = 1180, kMinHeight = 740;

    // Hold the session's lock while calling this.
    void draw(Canvas& canvas, float width, float height, const DashboardState& state, double nowMs,
              float mouseX, float mouseY);
    const std::vector<Button>& buttons() const { return buttons_; }
    const Button* hit(float x, float y) const;
    const Box& terminal() const { return terminal_; }

private:
    struct Job {
        DWORD pid = 0;
        std::string id, state, code, command;
    };
    struct Busy {
        DWORD pid = 0;
        double cpu = 0;
        std::string name;
    };

    void read(const DashboardState& s);
    void panel(const Box& b, const std::string& title = "", const std::string& right = "");
    bool button(const Box& b, const std::string& action, bool enabled = true);  // returns: mouse is over it
    void textButton(const Box& b, const std::string& label, const std::string& action, Color color, bool enabled);
    void segments(const Box& b, int count, int lit, Color color);
    void rail(const Box& b, const DashboardState& s);
    void header(const Box& b, const DashboardState& s, double nowMs);
    void side(const Box& b, const DashboardState& s);
    void center(const Box& b, const DashboardState& s, double nowMs);
    void commandCard(const Box& b, const DashboardState& s);
    void threadCard(const Box& b, const DashboardState& s);
    void metrics(const Box& b, const DashboardState& s);
    void timeline(const Box& b, const DashboardState& s);
    void commandLine(const Box& b, const DashboardState& s, double nowMs);
    void dialog(float width, float height, const DashboardState& s);

    Canvas* c_ = nullptr;  // only during draw()
    float mouseX_ = -1, mouseY_ = -1;
    std::vector<Button> buttons_;
    std::vector<Job> jobs_;    // newest first
    std::vector<Busy> busy_;
    Box terminal_;
    Globe globe_;
    std::string tip_;
    float tipX_ = 0, tipY_ = 0;
};
