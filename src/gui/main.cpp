// aios-ui.exe: the command centre. It is one more client of the worker, like aios.exe.
#include <windows.h>
#include <windowsx.h>

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "client/session.h"
#include "gui/canvas.h"
#include "gui/gui_view.h"

namespace {

constexpr DWORD kFrameMs = 16;      // while a command travels
constexpr DWORD kQuietFrameMs = 33;  // the globe turns slowly, so half as many are enough

class Window {
public:
    bool create(HINSTANCE instance, int show);
    void run();

private:
    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wide, LPARAM extra);
    LRESULT handle(UINT message, WPARAM wide, LPARAM extra);
    void frame();
    void press(const std::string& action);
    void character(wchar_t ch);
    bool key(WPARAM code);
    void scroll(int lines);
    void paste();
    float scale() const { return static_cast<float>(GetDpiForWindow(window_)) / 96; }

    HWND window_ = nullptr;
    Canvas canvas_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    GuiView view_;
    Session session_;
    ULONGLONG began_ = GetTickCount64();
    float mouseX_ = -1, mouseY_ = -1;
    int wheel_ = 0;
    wchar_t high_ = 0;  // first half of a character that needs two
};

// The icon is drawn here, so the program needs no image file.
HICON makeIcon(int size) {
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(size) * size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float dx = (x + 0.5f) / size - 0.5f, dy = (y + 0.5f) / size - 0.5f;
            float away = std::sqrt(dx * dx + dy * dy), soft = 1.2f / size;
            auto cover = [&](float inside) { return std::clamp(inside / soft + 0.5f, 0.0f, 1.0f); };
            float ring = cover(0.07f - std::abs(away - 0.38f)), dot = cover(0.15f - away);
            if (dx > 0 && dy < 0 && dx < -dy * 1.6f) ring = 0;  // the gap in the ring
            std::uint32_t color = dot > ring ? 0xFFFFFF : 0x34D399;
            float alpha = std::max(ring, dot);
            std::uint32_t result = static_cast<std::uint32_t>(alpha * 255) << 24;
            for (int shift = 0; shift < 24; shift += 8) result |= static_cast<std::uint32_t>((color >> shift & 255) * alpha) << shift;
            pixels[static_cast<std::size_t>(y) * size + x] = result;
        }
    }
    ICONINFO info{TRUE};
    info.hbmColor = CreateBitmap(size, size, 1, 32, pixels.data());
    std::vector<std::uint8_t> mask(static_cast<std::size_t>((size + 15) / 16 * 2) * size);
    info.hbmMask = CreateBitmap(size, size, 1, 1, mask.data());
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    return icon;
}

bool Window::create(HINSTANCE instance, int show) {
    if (!canvas_.create()) return false;
    WNDCLASSEXW type{sizeof type};
    type.lpfnWndProc = procedure;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = makeIcon(64);
    type.hIconSm = makeIcon(32);
    type.lpszClassName = L"AiosCommandCenter";
    if (!RegisterClassExW(&type)) return false;
    window_ = CreateWindowExW(0, type.lpszClassName, L"AIOS Command Center", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, instance, this);
    if (!window_) return false;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    COLORREF caption = RGB(9, 11, 13);
    DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &caption, sizeof caption);  // ignored before Windows 11

    // In the middle of the screen, as large as fits, up to 1560 x 940.
    MONITORINFO monitor{sizeof monitor};
    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& area = monitor.rcWork;
    int width = std::min<int>(area.right - area.left, static_cast<int>(1560 * scale()));
    int height = std::min<int>(area.bottom - area.top, static_cast<int>(940 * scale()));
    SetWindowPos(window_, nullptr, area.left + (area.right - area.left - width) / 2, area.top + (area.bottom - area.top - height) / 2,
                 width, height, SWP_NOZORDER);
    ShowWindow(window_, show);
    session_.open("Welcome. Type a command and follow it around the globe.\nTry: ps, top 5, run notepad, kill 4, lab sched");
    return true;
}

void Window::run() {
    ULONGLONG next = 0;
    for (;;) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (session_.leaving()) {
            if (IsWindow(window_)) DestroyWindow(window_);
            continue;
        }
        ULONGLONG now = GetTickCount64();
        if (now >= next) {
            frame();
            auto held = session_.lock();
            const Pipeline& line = session_.state().pipeline;
            next = now + (line.current() && !line.finished() ? kFrameMs : kQuietFrameMs);
        }
        now = GetTickCount64();
        MsgWaitForMultipleObjects(0, nullptr, FALSE, next > now ? static_cast<DWORD>(next - now) : 0, QS_ALLINPUT);
    }
}

void Window::frame() {
    const double now = static_cast<double>(GetTickCount64() - began_);
    session_.tick(now);
    if (IsIconic(window_)) {  // nothing to see, so do not draw
        Sleep(50);
        return;
    }
    RECT client;
    GetClientRect(window_, &client);
    const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>(client.right), static_cast<UINT32>(client.bottom));
    if (size.width == 0 || size.height == 0) return;
    if (!target_) {
        if (FAILED(canvas_.factory()->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), D2D1::HwndRenderTargetProperties(window_, size),
                                                             target_.GetAddressOf()))) return;
        canvas_.target(target_.Get());
    }
    D2D1_SIZE_U old = target_->GetPixelSize();
    if (old.width != size.width || old.height != size.height) target_->Resize(size);
    const float dpi = 96 * scale();
    target_->SetDpi(dpi, dpi);
    target_->BeginDraw();
    {
        auto held = session_.lock();
        D2D1_SIZE_F area = target_->GetSize();
        view_.draw(canvas_, area.width, area.height, session_.state(), now, mouseX_, mouseY_);
    }
    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {  // the graphics driver restarted
        canvas_.target(nullptr);
        target_.Reset();
    }
}

void Window::press(const std::string& action) {
    if (action == "@speed") {
        auto held = session_.lock();
        session_.state().pipeline.nextSpeed();
    } else if (action == "@clear") {
        auto held = session_.lock();
        session_.state().output.clear();
        session_.state().scroll = 0;
    } else if (action == "@yes" || action == "@no") {
        session_.answer(action == "@yes");
    } else {
        session_.submit(action);
    }
}

void Window::scroll(int lines) {
    auto held = session_.lock();
    DashboardState& s = session_.state();
    s.scroll = std::clamp(s.scroll + lines, 0, static_cast<int>(s.output.size()));
}

void Window::paste() {
    if (!OpenClipboard(window_)) return;
    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(data))) {
            for (; *text && *text != L'\r' && *text != L'\n'; ++text) character(*text);  // one line only
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
}

void Window::character(wchar_t ch) {
    bool question;
    {
        auto held = session_.lock();
        question = !session_.state().question.empty();
    }
    if (question) {  // the dialog is open
        if (ch == L'y' || ch == L'Y') session_.answer(true);
        if (ch == L'n' || ch == L'N') session_.answer(false);
        return;
    }
    if (IS_HIGH_SURROGATE(ch)) {
        high_ = ch;
    } else if (IS_LOW_SURROGATE(ch)) {
        if (high_) session_.type(0x10000 + ((high_ - 0xD800) << 10) + (ch - 0xDC00));
        high_ = 0;
    } else {
        session_.type(ch);
    }
}

bool Window::key(WPARAM code) {
    bool question;
    {
        auto held = session_.lock();
        question = !session_.state().question.empty();
    }
    if (code == VK_ESCAPE) {
        session_.cancel();
        return true;
    }
    if (question) return false;
    switch (code) {
        case VK_RETURN: session_.enter(); return true;
        case VK_BACK: session_.backspace(); return true;
        case VK_UP: session_.history(-1); return true;
        case VK_DOWN: session_.history(1); return true;
        case VK_PRIOR: scroll(5); return true;
        case VK_NEXT: scroll(-5); return true;
        case VK_F2: press("@speed"); return true;
        case 'V':
            if (GetKeyState(VK_CONTROL) >= 0) return false;
            paste();
            return true;
    }
    return false;
}

LRESULT CALLBACK Window::procedure(HWND window, UINT message, WPARAM wide, LPARAM extra) {
    if (message == WM_NCCREATE) {
        Window* self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(extra)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    Window* self = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wide, extra) : DefWindowProcW(window, message, wide, extra);
}

LRESULT Window::handle(UINT message, WPARAM wide, LPARAM extra) {
    switch (message) {
        case WM_GETMINMAXINFO: {
            RECT r{0, 0, static_cast<LONG>(GuiView::kMinWidth * scale()), static_cast<LONG>(GuiView::kMinHeight * scale())};
            AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(window_));
            reinterpret_cast<MINMAXINFO*>(extra)->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
            return 0;
        }
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<const RECT*>(extra);
            SetWindowPos(window_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(window_, nullptr); return 0;  // frame() draws all the time
        // While the user drags the window, Windows runs its own loop, so a timer draws.
        case WM_ENTERSIZEMOVE: SetTimer(window_, 1, kFrameMs, nullptr); return 0;
        case WM_EXITSIZEMOVE: KillTimer(window_, 1); return 0;
        case WM_TIMER: frame(); return 0;
        case WM_MOUSEMOVE: {
            mouseX_ = GET_X_LPARAM(extra) / scale();
            mouseY_ = GET_Y_LPARAM(extra) / scale();
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, window_, 0};
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE: mouseX_ = mouseY_ = -1; return 0;
        case WM_LBUTTONDOWN:
            if (const Button* b = view_.hit(GET_X_LPARAM(extra) / scale(), GET_Y_LPARAM(extra) / scale())) {
                press(std::string(b->action));
            }
            return 0;
        case WM_MOUSEWHEEL: {
            wheel_ += GET_WHEEL_DELTA_WPARAM(wide);  // touchpads send small steps
            int lines = wheel_ / 40;
            wheel_ -= lines * 40;
            if (view_.terminal().contains(mouseX_, mouseY_)) scroll(lines);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(extra) != HTCLIENT) break;
            SetCursor(LoadCursorW(nullptr, view_.hit(mouseX_, mouseY_) ? IDC_HAND : view_.terminal().contains(mouseX_, mouseY_) ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        case WM_KEYDOWN:
            if (key(wide)) return 0;
            break;
        case WM_CHAR: character(static_cast<wchar_t>(wide)); return 0;
        case WM_CLOSE: session_.leave(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window_, message, wide, extra);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Window window;
    if (!window.create(instance, show)) {
        MessageBoxW(nullptr, L"The window could not be created.", L"AIOS", MB_ICONERROR);
        return 1;
    }
    window.run();
    return 0;
}
