#include "client/dashboard.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "client/session.h"

namespace {

// Puts the console in drawing mode and restores it afterwards.
class ConsoleMode {
public:
    ConsoleMode() : in_(GetStdHandle(STD_INPUT_HANDLE)), out_(GetStdHandle(STD_OUTPUT_HANDLE)) {
        ok_ = GetConsoleMode(in_, &inMode_) && GetConsoleMode(out_, &outMode_);
        if (!ok_) return;
        // No ENABLE_PROCESSED_INPUT: Ctrl+C arrives as a key, so the screen can be restored.
        ok_ = SetConsoleMode(out_, outMode_ | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                                       DISABLE_NEWLINE_AUTO_RETURN) &&
              SetConsoleMode(in_, ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
        if (ok_) write("\x1b[?1049h\x1b[?25l\x1b[2J");  // second screen, no cursor
        else restore();
    }
    ~ConsoleMode() {
        if (!ok_) return;
        write("\x1b[0m\x1b[?25h\x1b[?1049l");
        restore();
    }
    ConsoleMode(const ConsoleMode&) = delete;
    ConsoleMode& operator=(const ConsoleMode&) = delete;

    bool ok() const { return ok_; }
    HANDLE input() const { return in_; }
    void size(int& width, int& height) const {
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(out_, &info)) return;
        width = info.srWindow.Right - info.srWindow.Left + 1;
        height = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
    void write(const std::string& text) const {
        DWORD done = 0;
        for (std::size_t at = 0; at < text.size(); at += done) {
            if (!WriteFile(out_, text.data() + at, static_cast<DWORD>(text.size() - at), &done, nullptr) || done == 0) return;
        }
    }

private:
    void restore() {
        SetConsoleMode(in_, inMode_);
        SetConsoleMode(out_, outMode_);
    }
    HANDLE in_, out_;
    DWORD inMode_ = 0, outMode_ = 0;
    bool ok_ = false;
};

void readKeys(HANDLE input, Session& session) {
    INPUT_RECORD records[64];
    DWORD count = 0;
    if (!ReadConsoleInputW(input, records, 64, &count)) {
        session.leave();
        return;
    }
    for (DWORD i = 0; i < count; ++i) {
        if (records[i].EventType != KEY_EVENT || !records[i].Event.KeyEvent.bKeyDown) continue;
        const KEY_EVENT_RECORD& k = records[i].Event.KeyEvent;
        wchar_t ch = k.uChar.UnicodeChar;
        // Windows may join equal key presses into one event with a count.
        for (WORD n = 0; n < k.wRepeatCount; ++n) {
            auto scroll = [&](int lines) {
                auto held = session.lock();
                DashboardState& s = session.state();
                s.scroll = std::clamp(s.scroll + lines, 0, static_cast<int>(s.output.size()));
            };
            if (k.wVirtualKeyCode == VK_F2) {
                auto held = session.lock();
                session.state().pipeline.nextSpeed();
            } else if (k.wVirtualKeyCode == VK_PRIOR) {
                scroll(5);
            } else if (k.wVirtualKeyCode == VK_NEXT) {
                scroll(-5);
            } else if (k.wVirtualKeyCode == VK_UP) {
                session.history(-1);
            } else if (k.wVirtualKeyCode == VK_DOWN) {
                session.history(1);
            } else if (k.wVirtualKeyCode == VK_BACK) {
                session.backspace();
            } else if (ch == 27) {
                session.cancel();
            } else if (ch == 3) {  // Ctrl+C with nothing to cancel leaves
                bool nothing = !session.running();
                {
                    auto held = session.lock();
                    nothing = nothing && session.state().question.empty() && session.state().input.empty();
                }
                if (nothing) session.leave();
                else session.cancel();
            } else if (ch == L'\r') {
                session.enter();
            } else {
                session.type(ch);
            }
        }
    }
}

}  // namespace

int runDashboard() {
    ConsoleMode console;
    if (!console.ok()) {
        std::fputs("The dashboard needs a console window\n", stderr);
        return 1;
    }
    Session session;
    session.open("Welcome. Type a command and watch it travel above.\n"
                 "Try: ps, top 5, run notepad, kill 4, lab sched");
    const ULONGLONG began = GetTickCount64();
    Screen screen;
    while (!session.leaving()) {
        int width = screen.width(), height = screen.height();
        console.size(width, height);
        if (width != screen.width() || height != screen.height()) {
            screen.resize(width, height);
            console.write("\x1b[0m\x1b[2J");
        }
        double now = static_cast<double>(GetTickCount64() - began);
        session.tick(now);
        {
            auto held = session.lock();
            drawDashboard(screen, session.state(), now);
        }
        console.write(screen.render());
        if (WaitForSingleObject(console.input(), 33) == WAIT_OBJECT_0) readKeys(console.input(), session);
    }
    return 0;
}
