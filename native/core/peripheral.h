#pragma once
#include "fusion.h"
#include <windows.h>
#include <array>
#include <functional>
#include <vector>

namespace atrium {
struct DevicePrefs {
    bool compatibility = false;
    int gameMode = 1; // 0 off, 1 foreground game, 2 always
    bool Gaming(bool foregroundGame) const {
        return gameMode == 2 || (gameMode == 1 && foregroundGame);
    }
    std::array<std::wstring,4> names{}, groups{};
    std::array<int,4> thresholds{}, group{}, order{0,1,2,3};
    std::array<long long,4> muted{};
    std::array<bool,4> show{true,true,true,true};
    std::array<std::wstring,6> audio{};
    std::array<int,3> keys{};
    int theme=0, mode=0, layout=2, groupCount=1, trayStyle=0, rule=1, pin=-1;
    int skin=0, opacity=100, edge=0, warn=10, critical=5, soundAt=0;
    int pulses=2, strength=60, duration=250, autoAudio=0;
    bool large=false, reduce=false, tray=false, widget=false, task=false, stay=false, locked=false;
    bool topmost=false, hideFull=true, snap=true, low=true, severe=false, full=false, charge=false;
    bool rumble=false, sound=false, useFile=false, retain=true, urgent=false;
    bool apps=false, switches=false, batteryOnly=false, headsetScope=false;
    std::wstring wave, custom;
    std::wstring Name(int i) const {return names[i].empty()?kPeripheralNames[i]:names[i];}
    int Threshold(int i) const {return thresholds[i]?thresholds[i]:warn;}
    std::vector<int> Visible() const;
    std::vector<int> dpi{400,800,1600,3200};
    bool quickDpi=true;
};
inline constexpr UINT kDeviceTrayMessage=WM_APP+0x375;
inline constexpr int kPeripheralHotkey=1241;
const DevicePrefs& Devices();
int DockDeviceThreshold(unsigned index);
DevicePrefs DecodeDevices(const std::wstring& raw, int threshold);
void ConfigureDevices(HWND host,const std::wstring& raw,int threshold,bool gaming=false);
using DeviceNotice = std::function<void(int,const std::wstring&,const std::wstring&)>;
void DeviceTick(HWND host,bool paused,const DeviceNotice& notify,const std::function<void(int)>& audio);
void DeviceShutdown(HWND host);
void RefreshDeviceDisplays(HWND host,bool paused,bool reset=false);
void StopDeviceDisplays(HWND host);
void DeviceExplorerRestart();
int DeviceHotkeyErrors();
bool DeviceVibration(int pulses,int strength,int duration);
bool DeviceSound(const std::wstring& file);
bool BoundAudio(int action,const DevicePrefs& prefs);
std::wstring AudioReply(const std::wstring& request);
struct AlertMemory {
    bool known=false, charging=false, low=false, critical=false;
    int previous=0;
    int Observe(unsigned code,int regular,int urgent);
};
}
