#include <string>

#include "check.h"
#include "client/dashboard_view.h"

static std::string row(const Screen& screen, int y) {
    std::string text;
    for (int x = 0; x < screen.width(); ++x) appendUtf8(text, screen.at(x, y).ch);
    return text;
}

static bool shows(const Screen& screen, const std::string& text) {
    for (int y = 0; y < screen.height(); ++y) {
        if (row(screen, y).find(text) != std::string::npos) return true;
    }
    return false;
}

static void testScreen() {
    Screen s;
    s.resize(10, 2);
    CHECK(!s.render().empty());
    CHECK(s.render().empty());  // nothing changed: nothing to send
    s.text(0, 0, "abcdefghijklmno", theme::kText, 5);
    CHECK(row(s, 0) == "abcd\xE2\x80\xA6     ");
    CHECK(s.render().find("abcd") != std::string::npos);
    s.text(-3, 1, "abcdef", theme::kText);  // outside the grid: cut off, no crash
    s.text(8, 1, "xyz", theme::kText);
    s.text(0, 5, "below", theme::kText);
    CHECK(row(s, 1) == "def     xy");
    CHECK(decodeUtf8("\xE2\x97\x8F") == U"\u25CF");
    CHECK(decodeUtf8("\xE4\xB8\xAD\xFF\x1b") == U"???");  // wide, invalid and control characters
}

static const char* const kKill =
    "E 1 5 accept 100 1000 777\nE 2 5 thread 200 1100 \nE 3 5 read 200 1200 30\nE 4 5 decode 200 1210 kill\n"
    "E 5 5 dispatch 200 1220 \nE 6 5 call 200 1230 CreateToolhelp32Snapshot\nE 7 5 reply 200 1400 ERR PROTECTED\n"
    "E 8 5 log 200 1410 1\nE 9 5 written 300 1900 \nE 10 5 close 200 2000 \n";

static void testReplay() {
    Pipeline p(777);
    DashboardState state(777);
    applyUpdate(state, "E 1 4 accept 100 900 888\nE 2 4 decode 200 950 watch\nE 3 4 close 200 960 \n");
    state.pipeline.update(0);
    CHECK(state.pipeline.current() == nullptr);  // a dashboard's own data stream is not shown

    applyUpdate(state, kKill);
    state.pipeline.update(0);
    const Play* play = state.pipeline.current();
    CHECK(play && play->command == "kill" && play->complete);
    if (!play) return;
    CHECK(play->scenes.size() == 13);  // 4 for the client and listener, then one per event
    double now = 0;
    bool sawRefusal = false;
    Screen screen;
    screen.resize(120, 30);
    while (!state.pipeline.finished() && now < 60000) {
        now += 50;
        state.pipeline.update(now);
        drawDashboard(screen, state, now);
        sawRefusal = sawRefusal || shows(screen, "Reply sent: ERR PROTECTED");
    }
    CHECK(state.pipeline.finished());
    CHECK(sawRefusal);
    CHECK(shows(screen, "answered in 400"));  // the real time, not the time of the replay
}

static void testUnfinishedAndMany() {
    DashboardState state(777);
    applyUpdate(state, "E 1 1 accept 1 0 777\nE 2 1 decode 2 5 monitor\n");
    for (double now = 0; now < 20000; now += 50) state.pipeline.update(now);
    CHECK(state.pipeline.current() && !state.pipeline.finished());  // waits for the worker
    state.pipeline.workerGone();
    for (double now = 20000; now < 25000; now += 50) state.pipeline.update(now);
    CHECK(state.pipeline.finished());

    std::string many;
    for (int i = 10; i < 60; ++i) {
        std::string id = " " + std::to_string(i) + " ";
        many += "E 1" + id + "accept 1 0 9\nE 2" + id + "decode 2 5 ps\nE 3" + id + "close 2 9 \n";
    }
    applyUpdate(state, many);
    CHECK(state.pipeline.skipped() > 0);  // a flood of requests cannot fill the memory
}

static void testView() {
    DashboardState state(777);
    applyUpdate(state,
                "S pid 4242\nS uptime 3725\nS clients 2\nS requests 9\nS cpu CPU: 25.0%\n"
                "S mem Physical memory: 8.0 of 16.0 GB used (50%)\nT 11 listener 1500 waits for a client\n"
                "P        99     4.2          3.7          0.6         1004  my program.exe\n"
                "J   1     99  suspended      -  C:\\x\\job.exe spin\n");
    state.online = true;
    addOutput(state, std::string(300, 'z') + "END\nline two", theme::kText);  // the long line wraps
    Screen screen;
    for (int width : {110, 120, 200}) {
        for (int height : {28, 30, 60}) {
            screen.resize(width, height);
            drawDashboard(screen, state, 100);
            for (const char* text : {"PID 4242", "up 01:02:05", "listener", "waits for a client", "25.0%", "8.0 of 16.0 GB",
                                     "my program.exe", "suspended", "job.exe", "zEND", "line two", "LOGGER"}) {
                CHECK(shows(screen, text));
                if (!shows(screen, text)) std::printf("  missing at %dx%d: %s\n", width, height, text);
            }
        }
    }
    state.question = "Kill " + std::string(200, 'q') + "?";
    addOutput(state, std::string(50, 'a') + " " + std::string(20, 'b'), theme::kText);
    screen.resize(110, 30);
    drawDashboard(screen, state, 100);
    CHECK(shows(screen, "[y/N]"));                // never cut off, even after a long question
    CHECK(shows(screen, std::string(20, 'b')));  // rows break between words
    state.question.clear();
    for (int width : {0, 1, 40, 109}) {
        for (int height : {0, 1, 5, 27}) {
            screen.resize(width, height);
            drawDashboard(screen, state, 100);  // too small: a message, no crash
        }
    }
    screen.resize(80, 25);
    drawDashboard(screen, state, 0);
    CHECK(shows(screen, "make this window larger"));
}

int main() {
    testScreen();
    testReplay();
    testUnfinishedAndMany();
    testView();
    return finish();
}
