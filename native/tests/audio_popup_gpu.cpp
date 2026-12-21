// Real Surface, ControlCenter and GlassRenderer, without registering the
// shell, grabbing a screen, changing endpoints or showing a window.
#include "ui/control_center.h"
#include "bar.h"
#include "render/capture.h"
#include "shell/games.h"
#include "fusion_render.h"
#include "fusion.h"
#include "render/glass_renderer.h"
#include "render/popup_gpu.h"
#include "localization.h"
#include "log.h"
#include "settings.h"

#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace atrium {
std::wstring ExeDir() { return DataDirectory(); }
}

namespace {
using namespace atrium;

void Require(bool ok, const char* what)
{
    if (!ok)
        throw std::runtime_error(what);
}

void Pump(DWORD ms)
{
    const auto end = GetTickCount64() + ms;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(3);
    } while (GetTickCount64() < end);
}

void Sample(const char* stage)
{
    for (int i = 0; i != 5; ++i) {
        Pump(65);
        PROCESS_MEMORY_COUNTERS_EX2 info{};
        info.cb = sizeof(info);
        Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info), info.cb)
                && info.PrivateWorkingSetSize > 0, "private working set unavailable");
        std::printf("%s,%d,%zu,%zu\n", stage, i, info.PrivateWorkingSetSize, info.PrivateUsage);
    }
}

struct RenderLoop {
    std::atomic<bool> hold{false}, held{false}, failed{false};
    std::atomic<int> frames{0};
    std::jthread worker;

    explicit RenderLoop(HMONITOR monitor) : worker([this, monitor](std::stop_token stop) {
        try {
            winrt::init_apartment();
            auto gpu = Gpu::ForMonitor(monitor);
            HWND target = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"Glass test", WS_POPUP, 0, 0, 1200, 80,
                                          nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            Require(target != nullptr, "hidden window");
            {
                GlassRenderer renderer(gpu, target, 1200, 80);
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = 1400;
                desc.Height = 240;
                desc.ArraySize = desc.SampleDesc.Count = desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET;
                winrt::com_ptr<ID3D11Texture2D> bg;
                winrt::check_hresult(gpu.device->CreateTexture2D(&desc, nullptr, bg.put()));
                winrt::com_ptr<ID3D11RenderTargetView> view;
                winrt::check_hresult(gpu.device->CreateRenderTargetView(bg.get(), nullptr, view.put()));
                const float rgba[] = {0.1f, 0.3f, 0.6f, 1.f};
                gpu.context->ClearRenderTargetView(view.get(), rgba);
                renderer.UpdateBackdrop(bg.get(), 64, 64);
                GlassParams params{};
                params.radius = 20;
                params.edge = 16;
                params.inset = 8;
                params.blurLod = 2;
                params.lightX = 1;
                PopupGpuSession session(monitor, gpu.device);
                Require(PopupGpu::Find(monitor) != nullptr, "no protected Dock device");
                while (!stop.stop_requested()) {
                    Pump(12);
                    auto lock = session.BeginFrame();
                    if (hold) {
                        held = true;
                        while (hold && !stop.stop_requested())
                            Sleep(4);
                        held = false;
                    }
                    if (!renderer.Ready())
                        continue;
                    Require(renderer.Present(params, [](ID2D1DeviceContext2* dc) {
                        winrt::com_ptr<ID2D1SolidColorBrush> brush;
                        winrt::check_hresult(dc->CreateSolidColorBrush(D2D1::ColorF(0x417BE3), brush.put()));
                        for (int i=0; i<20; ++i)
                            dc->FillRectangle(D2D1::RectF(40.f+i*55, 16, 84.f+i*55, 60), brush.get());
                    }), "GlassRenderer Present");
                    ++frames;
                }
                Require(SUCCEEDED(gpu.device->GetDeviceRemovedReason()), "device removed");
            }
            DestroyWindow(target);
        } catch (...) {
            failed = true;
        }
    }) {
        for (int i=0; i<400 && frames < 2 && !failed; ++i)
            Pump(10);
        Require(!failed && frames >= 2, "hidden renderer never started");
    }
    void Stop()
    {
        worker.request_stop();
        worker.join();
        Require(!failed, "render session failed");
    }
};

void CheckWidget(Surface& widget, HMONITOR monitor, bool shared)
{
    bool seen = false;
    widget.onRendered = [&](IDXGISwapChain1* swap) {
        winrt::com_ptr<ID3D11Device> device;
        winrt::check_hresult(swap->GetDevice(IID_PPV_ARGS(device.put())));
        const auto host = PopupGpu::Find(monitor);
        if (shared)
            Require(host && device.get() == host->device.get(), "widget not using Dock");
        else {
            winrt::com_ptr<IDXGIAdapter> adapter;
            winrt::check_hresult(device.as<IDXGIDevice>()->GetAdapter(adapter.put()));
            DXGI_ADAPTER_DESC desc{};
            winrt::check_hresult(adapter->GetDesc(&desc));
            Require(desc.VendorId == 0x1414, "widget not using WARP");
        }
        seen = true;
    };
    for (int i = 0; !seen && i < 50; ++i) {
        widget.Invalidate();
        Pump(10);
    }
    widget.onRendered = {};
    Require(seen, "widget failed to repaint");
}

void CheckPage(ControlCenter& panel, unsigned index, HMONITOR monitor, bool shared, bool save = false)
{
    bool seen = false;
    for (unsigned i = 0; i < 80 && !seen; ++i) {
        Pump(12);
        panel.TestPage(index, [&](IDXGISwapChain1* swap) {
            winrt::com_ptr<ID3D11Device> actual;
            winrt::check_hresult(swap->GetDevice(IID_PPV_ARGS(actual.put())));
            const auto host = PopupGpu::Find(monitor);
            Require(bool(host && host->device.get() == actual.get()) == shared, "unexpected D3D11 device");
            auto dxgi = actual.as<IDXGIDevice>();
            winrt::com_ptr<IDXGIAdapter> adapter;
            winrt::check_hresult(dxgi->GetAdapter(adapter.put()));
            DXGI_ADAPTER_DESC desc{};
            winrt::check_hresult(adapter->GetDesc(&desc));
            Require(shared || desc.VendorId == 0x1414, "expected software adapter");
            if (save)
                Require(SaveFusionFrame(swap, index), "save panel");
            seen = true;
        });
    }
    Require(seen, "no panel frame");
}

// Real Dock with a hidden window, no desktop duplication or taskbar changes.
void TestGamePause()
{
    const RECT screen{0, 0, 1920, 1080}, window{0, 0, 1000, 720};
    Require(IsFullscreenGameBounds(screen, screen, WS_POPUP, false), "borderless game");
    Require(!IsFullscreenGameBounds(window, screen, WS_POPUP, false), "windowed game");
    Require(!IsFullscreenGameBounds(screen, screen, WS_CAPTION, true), "maximized app");
    SetLanguage(L"zh-Hans");
    SetRemoteVisible(true);
    Settings options;
    options.widgetBackdrop = L"wallpaper";
    options.barReserve = false;
    const auto path = std::filesystem::path(DataDirectory()) / L"logs" / L"core.log";
    auto count = [&](const char* marker) {
        FlushLog(1000);
        std::ifstream input(path);
        int found = 0;
        for (std::string line; std::getline(input, line);)
            if (line.find(marker) != std::string::npos)
                ++found;
        return found;
    };
    auto wait = [&](const char* marker, int expected) {
        for (int i = 0; i < 120; ++i) {
            Pump(35);
            if (count(marker) == expected)
                return;
        }
        throw std::runtime_error(marker);
    };
    Bar bar(GetModuleHandleW(nullptr), false);
    bar.SetGamePaused(true);
    bar.SetVisible(false);
    bar.Apply(options);
    const char* started = "render: started on";
    const char* parked = "render: suspended for gaming";
    int starts = count(started), stops = count(parked);
    Pump(200);
    Require(count(started) == starts, "render started while paused");
    for (int i = 0; i < 3; ++i) {
        bar.SetGamePaused(false);
        wait(started, ++starts);
        Pump(350);
        Sample("running");
        bar.SetGamePaused(true);
        wait(parked, ++stops);
        bar.Apply(options);
        bar.SetGamePaused(true);
        Pump(300);
        Sample("paused");
        Require(count(started) == starts && !bar.ShownOnScreen(), "restarted during pause");
    }
    Require(bar.StopRendering(3000), "failed to quit from paused state");
    std::puts("PASS: game pause, resume, settings while paused, exit");
}

void Run(std::wstring mode)
{
    if (mode == L"--pause")
        return TestGamePause();
    const bool swap = mode == L"--swap";
    const bool hardware = mode == L"--devices";
    const bool check = mode == L"--check" || hardware;
    const bool soak = mode == L"--soak";
    const bool shared = mode != L"--warp";
    Require(check || !shared || soak || swap || mode == L"--shared", "unknown test mode");
    SetLanguage(L"zh-Hans");
    RECT work{};
    Require(SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) != 0, "work area");
    RECT anchor{work.right-120, work.bottom-48, work.right-72, work.bottom};
    RECT bar{work.left+8, work.bottom-60, work.right-8, work.bottom};
    const auto monitor = MonitorFromRect(&bar, MONITOR_DEFAULTTOPRIMARY);
    RenderLoop render(monitor);
    ControlCenter panel(GetModuleHandleW(nullptr));
    panel.SetCompatibility(!shared);
    panel.RenderOnly();
    if (swap) {
        Pump(300);
        panel.Open(anchor, bar, true);
        for (int i = 0; i < 25; ++i) {
            const bool software = (i & 1) != 0;
            panel.SetCompatibility(software);
            CheckPage(panel, 0, monitor, !software);
            if (software)
                Require(PopupGpu::Find(monitor).use_count() == 2, "session retained");
            Sample(software ? "compat" : "lite");
        }
        panel.Close();
        Pump(350);
        Sample("closed");
        render.Stop();
        return;
    }
    if (hardware) {
        fusion_refresh();
        for (int i=0; i<100 && !fusion_completed(); ++i)
            Pump(100);
        Require(fusion_completed() != 0, "device query timeout");
        panel.onChanged = [&panel] { panel.SetStatus(QuerySystemStatus()); };
    }
    Pump(200);
    if (!check)
        Sample("dock");
    const int before = render.frames.load();
    for (int i = 0; i < (soak ? 48 : 6); ++i) {
        panel.Open(anchor, bar, true);
        Pump(i == 0 ? 550 : 100);
        CheckPage(panel, 0, monitor, shared, check && !i);
        if (!i) {
            if (!check)
                Sample("panel");
            CheckPage(panel, 1, monitor, shared, check);
            if (check) {
                CheckPage(panel, 2, monitor, true);
                Pump(280);
            }
        }
        panel.Close();
        Pump(220);
        Require(!panel.Visible(), "failed to hide");
        auto published = PopupGpu::Find(monitor);
        Require(published && published.use_count() == 2, "hidden surface retained session");
        if (soak && (i+1) % 8 == 0) {
            Sample(std::to_string(i+1).c_str());
            std::fflush(stdout);
        }
    }
    if (!check) {
        Sample("cycles");
        Pump(2700);
        Sample("idle");
    }
    Require(render.frames > before + 10, "Dock stalled while panel open");
    if (check) {
        panel.SetCompatibility(true);
        panel.Open(anchor, bar, true);
        CheckPage(panel, 0, monitor, false);
        panel.SetCompatibility(false);
        CheckPage(panel, 0, monitor, true);
        panel.SetCompatibility(true);
        CheckPage(panel, 0, monitor, false);
        Require(PopupGpu::Find(monitor).use_count() == 2, "compatibility retained Dock session");
        panel.SetCompatibility(false);
        CheckPage(panel, 0, monitor, true);
        render.hold = true;
        for (int i=0; i<100 && !render.held; ++i)
            Pump(5);
        Require(render.held, "renderer failed to acquire frame lock for contention test");
        // Hold the renderer beyond the UI retry budget. The UI must continue
        // processing messages and redraw using WARP while it is still busy.
        CheckPage(panel, 0, monitor, false);
        render.hold = false;
        panel.Close();
        Pump(240);
        panel.Open(anchor, bar, true);
        CheckPage(panel, 0, monitor, true);
        Surface clock(GetModuleHandleW(nullptr), L"clock", false, 14, true);
        Surface calendar(GetModuleHandleW(nullptr), L"calendar", false, 14, true);
        for (auto* widget : {&clock, &calendar}) {
            widget->renderOnly = true;
            widget->preferDockGpu = true;
            widget->Show(anchor, false, {anchor.left, anchor.top}, false);
            CheckWidget(*widget, monitor, true);
        }
        clock.SetCompatibility(true);
        CheckWidget(clock, monitor, false);
        CheckWidget(calendar, monitor, true);
        CheckPage(panel, 0, monitor, true);
        clock.SetCompatibility(false);
        CheckWidget(clock, monitor, true);
        render.held = false;
        render.hold = true;
        for (int i = 0; i < 100 && !render.held; ++i)
            Pump(5);
        Require(render.held, "renderer failed to hold widget test frame");
        Surface late(GetModuleHandleW(nullptr), L"new widget", false, 14, true);
        late.renderOnly = late.preferDockGpu = true;
        const auto beforeSetup = PopupGpu::Find(monitor).use_count();
        late.Show(anchor, false, {anchor.left, anchor.top}, true);
        Require(PopupGpu::Find(monitor).use_count() == beforeSetup + 1, "widget discarded a busy session");
        bool repainted = false;
        clock.onRendered = [&](IDXGISwapChain1*) { repainted = true; };
        clock.Invalidate();
        Pump(24);
        Require(!repainted, "widget painted over a locked Dock frame");
        render.hold = false;
        Pump(130);
        clock.onRendered = {};
        Require(repainted, "widget lost pending frame");
        CheckWidget(clock, monitor, true);
        CheckWidget(late, monitor, true);
        late.Hide(false);
        std::weak_ptr<PopupGpu> retired = PopupGpu::Find(monitor);
        render.Stop();
        Require(!PopupGpu::Find(monitor), "retired session still published");
        Pump(120);
        Require(retired.expired(), "widget or panel still holds retired GPU");
        CheckWidget(clock, monitor, false);
        CheckWidget(calendar, monitor, false);
        CheckPage(panel, 0, monitor, false);
        panel.Close();
        Pump(220);
        RenderLoop restarted(monitor);
        clock.TryDockGpu();
        calendar.TryDockGpu();
        CheckWidget(clock, monitor, true);
        CheckWidget(calendar, monitor, true);
        panel.Open(anchor, bar, true);
        CheckPage(panel, 0, monitor, true);
        panel.Close();
        Pump(220);
        panel.SetCompatibility(true);
        panel.Open(anchor, bar, true);
        CheckPage(panel, 0, monitor, false);
        restarted.Stop();
        Pump(200);
        CheckPage(panel, 0, monitor, false);
        panel.Close();
        Pump(220);
        std::puts("PASS: playback, recording, mixer, close/reopen, busy fallback, retirement and recovery");
    } else {
        render.Stop();
    }
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring(argv[1]) == L"--fusion-probe" && wcslen(argv[2]) == 1 && *argv[2] >= L'0' && *argv[2] <= L'3')
        return fusion_child(unsigned(*argv[2] - L'0'));
    if (argc != 5 || std::wstring(argv[2]) != L"--development" || std::wstring(argv[3]) != L"--data-dir")
        return 2;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int result = 0;
    try {
        Run(argv[1]);
    } catch (const std::exception& err) {
        std::fprintf(stderr, "%s\n", err.what());
        result = 1;
    } catch (...) {
        std::fprintf(stderr, "HRESULT %08x\n", static_cast<unsigned>(winrt::to_hresult()));
        result = 1;
    }
    atrium::FramePump::Get().Shutdown();
    atrium::ShutdownLog();
    return result;
}
