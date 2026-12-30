// Draws the window into memory. With a folder as argument it also saves the pictures.
#include "gui/gui_view.h"

#include <wincodec.h>

#include <string>

#include "check.h"

using Microsoft::WRL::ComPtr;

namespace {

DashboardState sample() {
    DashboardState s(1000);
    std::string body = "S pid 25824\nS uptime 754\nS clients 2\nS requests 41\nS cpu CPU use: 37.5%\n"
                       "S mem Physical memory: 9.8 GB of 15.7 GB (62%)\n"
                       "T 1201 main 1500 waits for the stop event\nT 1202 listener 900 waits for a client\n"
                       "T 1203 logger 300 waits for log lines\nT 1204 sampler 5100 sleeps until the next sample\n"
                       "T 1205 handler 80 feeds a dashboard\n"
                       "P 1444 12.4 508.5 581.8 138018587 firefox.exe\nP 1668 3.1 35.9 726.5 162328 Code.exe\nP 132 processes could not be opened. They belong to Windows.\n"
                       "J 1 1500 exited 0 cmd.exe /c exit\nJ 2 1604 suspended - notepad\nJ 3 1608 running - charmap\n";
    for (int i = 1; i <= 300; ++i) {
        body += "A " + std::to_string(i * 4 + 400) + " " + std::to_string(i % 3 ? (i / 9) * 4 + 404 : 0) + " 5 program" + std::to_string(i) + ".exe\n";
    }
    for (int i = 0; i < 130; ++i) applyUpdate(s, "S cpu CPU use: " + std::to_string(20 + i % 45) + ".0%\nS uptime 1\n");
    applyUpdate(s, body);
    s.online = true;
    unsigned long long seq = 0;
    auto event = [&](Step step, DWORD thread, unsigned long long us, const char* detail) {
        applyUpdate(s, "E " + trace::toLine({++seq, 7, step, thread, us, detail}) + "\n");
    };
    event(Step::Accept, 1202, 1000, "1000");
    event(Step::Thread, 1300, 1080, "");
    event(Step::Read, 1300, 1130, "31");
    event(Step::Decode, 1300, 1150, "kill");
    event(Step::Dispatch, 1300, 1160, "");
    event(Step::Call, 1300, 1400, "OpenProcess");
    event(Step::Reply, 1300, 1900, "ERR PROTECTED");
    event(Step::Log, 1300, 1950, "1");
    event(Step::Written, 1203, 2300, "");
    event(Step::Close, 1300, 2400, "");
    addOutput(s, "\xE2\x9D\xAF kill 4", theme::kCyan);
    addOutput(s, "PROTECTED: PID 4 is a critical Windows process", theme::kRed);
    return s;
}

struct Picture {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;

    bool create(Canvas& canvas, int width, int height) {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf())))) return false;
        if (FAILED(factory->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()))) return false;
        if (FAILED(canvas.factory()->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), target.GetAddressOf()))) return false;
        canvas.target(target.Get());
        return true;
    }
    void save(const std::wstring& path) {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        factory->CreateStream(stream.GetAddressOf());
        if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return;
        factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf());
        encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        encoder->CreateNewFrame(frame.GetAddressOf(), nullptr);
        frame->Initialize(nullptr);
        frame->WriteSource(bitmap.Get(), nullptr);
        frame->Commit();
        encoder->Commit();
    }
};

bool overlap(const Box& a, const Box& b) { return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom(); }

bool has(const GuiView& view, const std::string& action) {
    for (const Button& b : view.buttons()) {
        if (b.action == action) return true;
    }
    return false;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring folder = argc > 1 ? argv[1] : L"";
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    {
        Canvas canvas;
        CHECK(canvas.create());
        const int sizes[][2] = {{static_cast<int>(GuiView::kMinWidth), static_cast<int>(GuiView::kMinHeight)}, {1560, 900}, {2560, 1400}};
        for (const auto& size : sizes) {
            const float width = static_cast<float>(size[0]), height = static_cast<float>(size[1]);
            Picture picture;
            CHECK(picture.create(canvas, size[0], size[1]));
            GuiView view;
            DashboardState s = sample();
            auto draw = [&](double now) {
                picture.target->BeginDraw();
                view.draw(canvas, width, height, s, now, -1, -1);
                CHECK(SUCCEEDED(picture.target->EndDraw()));
            };
            double now = 0;
            for (; now < 5600; now += 100) s.pipeline.update(now);
            draw(now + 180);
            if (!folder.empty()) picture.save(folder + L"\\gui-" + std::to_wstring(size[0]) + L".png");

            // Every button lies inside the window and none covers another one.
            const std::vector<Button>& all = view.buttons();
            CHECK(all.size() >= 12);
            for (std::size_t i = 0; i < all.size(); ++i) {
                CHECK(all[i].box.x >= 0 && all[i].box.y >= 0 && all[i].box.right() <= width && all[i].box.bottom() <= height);
                for (std::size_t k = i + 1; k < all.size(); ++k) CHECK(!overlap(all[i].box, all[k].box));
            }
            // The buttons fit the state of each job; an ended job has none.
            CHECK(has(view, "resume 1604") && has(view, "suspend 1608") && has(view, "kill 1608"));
            CHECK(!has(view, "suspend 1604") && !has(view, "kill 1500"));
            const Box yes = all[0].box;
            CHECK(view.hit(yes.midX(), yes.midY()) && view.hit(yes.midX(), yes.midY())->action == "stop");
            CHECK(!view.hit(-5, -5));

            // While a question is open, only its answers can be pressed.
            s.question = "End charmap (PID 1608)? Unsaved work is lost. [y/N]";
            draw(now + 200);
            CHECK(view.buttons().size() == 2 && has(view, "@yes") && has(view, "@no"));
            if (!folder.empty() && size[0] == 1560) picture.save(folder + L"\\gui-dialog.png");
            s.question.clear();

            // A command runs: no second one can be started.
            s.busy = true;
            draw(now + 220);
            CHECK(!has(view, "ps") && !has(view, "kill 1608") && has(view, "@speed"));

            DashboardState empty(1000);  // before the worker answered
            picture.target->BeginDraw();
            view.draw(canvas, width, height, empty, now, -1, -1);
            CHECK(SUCCEEDED(picture.target->EndDraw()));
            CHECK(has(view, "start") && !has(view, "ps"));
            if (!folder.empty() && size[0] == 1560) picture.save(folder + L"\\gui-offline.png");
            canvas.target(nullptr);
        }
    }
    CoUninitialize();
    return finish();
}
