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
    Inventory inventory;
    std::array<std::wstring,kMaxDevices> names{};
    std::array<std::wstring,4> groups{};
    std::array<int,kMaxDevices> thresholds{}, group{};
    std::array<long long,kMaxDevices> muted{};
    std::array<bool,kMaxDevices> show{};
    std::vector<int> order;
    DevicePrefs(){
        show.fill(true);
        for(int i=0;i<inventory.count;++i)order.push_back(i);
    }
    int QuickMouse() const {
        const int i=inventory.DpiIndex();
        return quickDpi && i>=0 && show[i] ? i : -1;
    }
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
    std::wstring Name(int i) const {return names[i].empty()?inventory.rows[i].name:names[i];}
    std::wstring CompactName(int i) const {
        auto name=Name(i);
        if(names[i].empty()){
            if(name==L"黑鲨 黑魔导 BH02")return L"黑鲨黑魔导";
            for(auto prefix:{L"WEIKAV ",L"Misiom ",L"Logitech "})if(name.starts_with(prefix))name.erase(0,wcslen(prefix));
            if(name.ends_with(L" LIGHTSPEED"))name.resize(name.size()-11);
        }
        return name;
    }
    int Threshold(int i) const {return thresholds[i]?thresholds[i]:warn;}
    std::vector<int> Visible() const;
    std::vector<int> dpi{400,800,1600,3200};
    bool quickDpi=true;
};
inline constexpr UINT kDeviceTrayMessage=WM_APP+0x375;
inline constexpr int kPeripheralHotkey=1241;
const DevicePrefs& Devices();
int DockDeviceThreshold(unsigned index);
DevicePrefs DecodeDevices(const std::wstring& raw, int threshold, Inventory inventory = {});
bool SyncInventory(HWND host);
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
