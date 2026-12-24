// Atrium: the resident process. Owns the glass bar, its popups, the desktop
// widgets, the tray icon and the settings pipe. Explorer's taskbar stays
// unless the user hides it (setting hideTaskbar, shell/system_chrome.h; D37).

#include "app_handlers.h"
#include "bar.h"
#include "fusion.h"
#include "peripheral.h"
#include "ui/control_center.h"
#include "fusion_render.h"
#include <fstream>
#include <filesystem>
#include "app_launch.h"
#include "app_runtime.h"
#include "crash_dump.h"
#include "host_messages.h"
#include "launch_args.h"
#include "localization.h"
#include "log.h"
#include "render/capture.h"
#include "resource.h"
#include "settings.h"
#include "settings_server.h"
#include "shell/app_registration.h"
#include "shell/system_chrome.h"
#include "shell/task_model.h"
#include "shell/tray_model.h"
#include "shell/update_checker.h"

#include <windows.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>

#include <winrt/Windows.Foundation.h>

#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace atrium;

namespace {

LRESULT CALLBACK HostProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == kDeviceTrayMessage && g_app.control && g_app.bar) {
        if (g_app.gaming) return 0;
        if (l==WM_LBUTTONUP) { POINT pt{}; GetCursorPos(&pt); ToggleDevices({pt.x,pt.y,pt.x+1,pt.y+1}); }
        if (l==WM_RBUTTONUP) OpenSettings(L"peripherals");
        return 0;
    }
    if (m == WM_HOTKEY && g_app.control && g_app.bar) {
        if (g_app.gaming) return 0;
        if (w>=kPeripheralHotkey && w<kPeripheralHotkey+3) g_app.control->UseBinding(int(w)-kPeripheralHotkey);
        else if (w == 1100) ActiveBar().RevealOverGame();
        else if (w == 1101) ToggleDevices(ActiveBar().EntryRect(L"#dev0"));
        else if (w >= 1110 && w <= 1129) g_app.control->QuickAudio(w >= 1120, unsigned(w % 10));
        return 0;
    }
    if (g_app.tasks && g_app.tasks->HandleMessage(m, w, l))
        return 0;
    if (m == g_app.taskbarCreated && m != 0) {
        DeviceExplorerRestart();
        HandleTaskbarCreated();
        return 0;
    }
    LRESULT result = 0;
    if (HandleUiAndStatusMessage(h, m, w, l, result))
        return result;
    if (HandleSystemAndLifecycleMessage(h, m, w, l, result))
        return result;
    return DefWindowProcW(h, m, w, l);
}

void CreateHostWindow(HINSTANCE instance)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.lpfnWndProc = HostProc;
    wc.lpszClassName = kHostClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_ATRIUM));
    RegisterClassExW(&wc);
    g_app.host = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"Atrium", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    g_app.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_app.host, g_app.taskbarCreated, MSGFLT_ALLOW, nullptr);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    // Handle the isolated reader before shell, COM, logging and configuration startup.
    if (PWSTR profile = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile))) {
        SetCurrentDirectoryW(profile);
        CoTaskMemFree(profile);
    }
    int argumentCount = 0;
    auto* startupArguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    std::vector<std::wstring> args(startupArguments, startupArguments + (startupArguments ? argumentCount : 0));
    LocalFree(static_cast<HLOCAL>(startupArguments));
    if(args.size()==2 && args[1]==L"--fusion-inventory")return fusion_inventory();
    if (args.size() == 3 && args[1] == L"--fusion-probe" && args[2].size() == 1 && args[2][0] >= L'0' && args[2][0] <= L'3')
        return fusion_child(unsigned(args[2][0] - L'0'));
    if (args.size()==5 && args[1]==L"--fusion-dpi-worker"){
        for(int i=2;i<=3;i++)
            if(args[i].empty() || args[i].size()>5 || args[i].find_first_not_of(L"0123456789")!=std::wstring::npos)return 2;
        return fusion_dpi_child(unsigned(wcstoul(args[2].c_str(),nullptr,10)),unsigned(wcstoul(args[3].c_str(),nullptr,10)),wcstoull(args[4].c_str(),nullptr,10));
    }
    if (args.size() == 2 && args[1] == L"--fusion-check") {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        const auto outputs = ListAudioOutputs(), inputs = ListAudioOutputs(true);
        bool muted = false;
        const int mic = MicLevel(muted);
        fusion_refresh();
        for(int n=0;n<250 && !fusion_completed();++n)Sleep(100);
        std::ofstream report(std::filesystem::path(ExeDir()) / L"fusion-check.txt");
        report << "Portable profile " << (std::filesystem::path(DataDirectory()) == std::filesystem::path(ExeDir()) / L"TestProfile") << "\n";
        report << "Playback " << outputs.size() << "\nRecording " << inputs.size() << "\nMicrophone readable " << (mic >= 0) << "\n";
        Inventory live;
        report << "Reader error " << ((fusion_status()&8)!=0) << "\n";
        for (int i = 0; i < live.count; ++i) {
            const auto code = fusion_level(i);
            report << "Device " << i << " " << (code ? int(code & 127) - 1 : -1) << "\n";
        }
        report << "Mouse DPI " << fusion_dpi() << "\n";
        return outputs.empty() || inputs.empty() || mic < 0 || !fusion_completed() || !report ? 2 : 0;
    }
    const bool render = args.size() == 2 && args[1] == L"--fusion-render";
    if (render || (args.size() == 2 && args[1] == L"--fusion-panel")) {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        SetLanguage(L"zh-Hans");
        fusion_refresh();
        ControlCenter panel(instance);
        if (render) panel.RenderOnly();
        panel.onChanged = [&panel] { panel.SetStatus(QuerySystemStatus()); };
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const RECT anchor{work.right-120, work.bottom-48, work.right-72, work.bottom};
        const RECT bar{work.left+8, work.bottom-60, work.right-8, work.bottom};
        panel.Open(anchor, bar, true);
        const UINT_PTR tick = SetTimer(nullptr, 0, 150, nullptr);
        MSG msg{};
        const auto started = GetTickCount64();
        while (panel.Visible() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if(SyncInventory(nullptr))panel.RefreshInventory();
            if (render && ((fusion_completed() && GetTickCount64() - started > 8500) || GetTickCount64() - started > 27000)) {
                bool saved[2]{};
                for (unsigned i = 0; i < 2; ++i)
                    panel.TestPage(i, [&](IDXGISwapChain1* swap) { saved[i] = SaveFusionFrame(swap, i); });
                panel.Close();
                KillTimer(nullptr, tick);
                return saved[0] && saved[1] ? 0 : 3;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        KillTimer(nullptr, tick);
        return 0;
    }
    if (args.size() > 1 && args[1].starts_with(L"--fusion-")) return 255;
    SetLanguage(L"auto");
    const atrium::CoreLaunchOptions launch = atrium::ParseCoreLaunchOptions(args);
    g_app.readyEvent = launch.readyEvent;
    if (const std::optional<int> code = HandleLaunchCommand(launch, instance))
        return *code;
    int instanceExit = 0;
    HANDLE mutex = AcquireInstanceMutex(instanceExit, launch.replace);
    if (!mutex)
        return instanceExit;

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    SetCurrentProcessExplicitAppUserModelID(kAppId);
    g_app.instance = instance;
    Log(L"core: starting");
    if (LowIntegrity())
        Log(L"core: running at low integrity (Atrium.exe has a Low label?): settings cannot be saved, the Windows key is left alone");
    RegisterApplication(ExeDir());
    InstallCrashHandlers(&SystemChrome::EmergencyRestore);
    g_app.chrome = std::make_unique<SystemChrome>();

    CreateHostWindow(instance);

    Settings settings = LoadSettings();
    // A desktop card can be shown for one session independently of its login preference.
    namespace json = winrt::Windows::Data::Json;
    json::JsonObject devices{nullptr};
    if (json::JsonObject::TryParse(settings.peripheralOptions, devices)) {
        const bool stay = devices.GetNamedBoolean(L"stay", false);
        if (devices.GetNamedBoolean(L"widget", false) != stay) {
            devices.SetNamedValue(L"widget", json::JsonValue::CreateBooleanValue(stay));
            settings.peripheralOptions = devices.Stringify();
        }
        // Older Lite packages use a launcher flag. Explicit settings win.
        wchar_t value[4]{};
        if (!devices.HasKey(L"compatibility") && GetEnvironmentVariableW(L"ATRIUM_POPUP_WARP", value, 4) == 1 && value[0] == L'1') {
            devices.SetNamedValue(L"compatibility", json::JsonValue::CreateBooleanValue(true));
            settings.peripheralOptions = devices.Stringify();
        }
    }
    SetLanguage(settings.language);
    std::thread startupThread = StartLogonUpdate(settings);
    if (!settings.pins) {
        settings.pins = TaskModel::ImportWindowsPins();
        Log(L"core: imported %zu Windows taskbar pins", settings.pins->size());
    }
    g_app.capturable = launch.debugCapturable;
    SetRemoteVisible(settings.remoteVisible);
    if (settings.remoteVisible)
        Log(L"core: remote-control mode on: Atrium shows in every capture, the glass shows the wallpaper");

    const auto dataDir = DataDirectory();
    fusion_history(dataDir.c_str(), dataDir.size());
    fusion_interval(unsigned(settings.peripheralInterval));
    InitializeSubsystems(instance, settings);
    if (!g_app.gaming)
        fusion_refresh();
    AddTrayIcon();
    UpdateStatus();
    g_app.brightnessNotify = RegisterPowerSettingNotification(g_app.host, &kBrightnessSetting, DEVICE_NOTIFY_WINDOW_HANDLE);
    DEV_BROADCAST_DEVICEINTERFACE_W volumeInterface{sizeof(DEV_BROADCAST_DEVICEINTERFACE_W)};
    volumeInterface.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    volumeInterface.dbcc_classguid = kVolumeInterface;
    g_app.usbNotify = RegisterDeviceNotificationW(g_app.host, &volumeInterface, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!g_app.usbNotify)
        Log(L"usb: could not register for volume notifications (%lu)", GetLastError());
    SetTimer(g_app.host, kStatusTimer, kStatusMs, nullptr);
    g_app.tray->Refresh();
    if (!g_app.readyEvent.empty()) {
        SetTimer(g_app.host, kReadyTimer, 50, nullptr);
        PostMessageW(g_app.host, WM_ATRIUM_SERVER_READY, 0, 0);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (int i = 1100; i <= 1129; ++i) UnregisterHotKey(g_app.host, i);
    DeviceShutdown(g_app.host);
    ShutdownApp(mutex, startupThread);
    return 0;
}
