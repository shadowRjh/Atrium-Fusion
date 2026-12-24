#include "peripheral.h"
#include "log.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <mutex>
#include <thread>
#include <mmsystem.h>
#include <xinput.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace atrium {
namespace {
DevicePrefs prefs;
std::array<AlertMemory,kMaxDevices> alerts;
std::atomic<int> conflicts{};
// The bar renderer may run concurrently with updates to the settings model.
std::array<std::atomic<int>,kMaxDevices> dockThresholds{};
std::atomic_bool vibrating{};
std::mutex vibrationLock;
std::jthread motor;
bool initialized=false;
std::wstring applied;
int appliedThreshold=-1;
}
const DevicePrefs& Devices(){return prefs;}
int DockDeviceThreshold(unsigned index) {
    return index < dockThresholds.size() ? dockThresholds[index].load(std::memory_order_relaxed) : 10;
}
int DeviceHotkeyErrors(){return conflicts.load();}
std::vector<int> DevicePrefs::Visible() const {
    std::vector<int> list;
    for(int i:order) if(show[i]) list.push_back(i);
    if(urgent){
        int rank[kMaxDevices]{};
        for(int i:list){unsigned v=inventory.rows[i].code;rank[i]=v?int(v&127):200;}
        std::stable_sort(list.begin(),list.end(),[&](int a,int b){return rank[a]<rank[b];});
    }
    return list;
}
DevicePrefs DecodeDevices(const std::wstring& raw,int threshold, Inventory inventory){
    DevicePrefs d;
    d.inventory=inventory;
    d.order.clear();
    for(int i=0;i<inventory.count;++i)d.order.push_back(i);
    d.low=threshold>0;
    d.warn=threshold>0?threshold:20;
    namespace json=winrt::Windows::Data::Json;
    json::JsonObject o{nullptr};
    if(raw.size()>32768 || !json::JsonObject::TryParse(raw,o)) return d;
    auto num=[&](const std::wstring& k,int fallback,int min,int max){
        double v=o.GetNamedNumber(k,fallback);
        return std::isfinite(v)&&v>=min&&v<=max ? int(v) : fallback;
    };
    d.compatibility=o.GetNamedBoolean(L"compatibility",false);
    d.gameMode=num(L"gameMode",1,0,2);
    auto flag=[&](const std::wstring& k,bool fallback=false){return o.GetNamedBoolean(k,fallback);};
    auto str=[&](const std::wstring& k,size_t n){
        std::wstring s(o.GetNamedString(k,L""));
        if(s.size()>n || s.find_first_of(L"\r\n\t")!=s.npos || s.find(L'\0')!=s.npos) return std::wstring{};
        return s;
    };
    const auto order=L","+str(L"orderIds",2048)+L",";
    auto pos=[&](int i){return order.find(L","+DeviceKey(inventory.rows[i].id)+L",");};
    std::stable_sort(d.order.begin(),d.order.end(),[&](int i,int j){return pos(i)<pos(j);});
    for(int i=0;i<4;++i)d.groups[i]=str(L"groupName"+std::to_wstring(i),12);
    for(int i:d.order){
        auto id=DeviceKey(inventory.rows[i].id);
        const auto n=L"_"+id;
        if(str(L"pinId",16)==id)d.pin=i;
        d.names[i]=str(L"name"+n,32);
        d.show[i]=flag(L"visible"+n,true);
        d.thresholds[i]=num(L"threshold"+n,0,0,50);
        d.group[i]=num(L"group"+n,0,0,3);
        double mute=o.GetNamedNumber(L"mute"+n,0);
        if(mute>=-1 && mute<=32503680000.0) d.muted[i]=static_cast<long long>(mute);
    }
    for(int i=0;i<6;++i)d.audio[i]=str(L"bind"+std::to_wstring(i),512);
    for(int i=0;i<3;++i)d.keys[i]=num(L"key"+std::to_wstring(i),0,0,4095);
    d.quickDpi=flag(L"quickDpi",true);
    int mouse=inventory.DpiIndex();
    auto suffix=mouse<0?std::wstring{}:L"_"+DeviceKey(inventory.rows[mouse].id);
    if(mouse>=0 && inventory.rows[mouse].stages[0]){
        d.dpi.clear();
        for(auto v:inventory.rows[mouse].stages)if(v>=50 && v<=25600)d.dpi.push_back(int(v));
    }
    int stages=num(L"dpiCount"+suffix,0,0,6);
    std::vector<int> dpi;
    for(int i=0;i<stages;++i){
        int v=num(L"dpi"+std::to_wstring(i)+suffix,0,100,25600);
        if(v==0 || v%50!=0 || std::find(dpi.begin(),dpi.end(),v)!=dpi.end())break;
        dpi.push_back(v);
    }
    if(stages>0 && int(dpi.size())==stages)d.dpi=std::move(dpi);
    d.theme=num(L"theme",0,0,4); d.mode=num(L"mode",0,0,2); d.layout=num(L"layout",2,0,2);
    d.rule=num(L"rule",1,0,5);d.trayStyle=num(L"trayStyle",0,0,4);
    d.groupCount=num(L"groupCount",1,1,4); d.edge=num(L"edge",0,0,3);
    d.skin=num(L"skin",0,0,13); d.opacity=num(L"opacity",100,60,100);d.custom=str(L"custom",100);
    d.warn=num(L"warn",d.warn,5,50);d.critical=num(L"critical",5,1,15);
    d.pulses=num(L"pulses",2,1,5);d.strength=num(L"strength",60,10,100);d.duration=num(L"duration",250,100,600);
    d.autoAudio=num(L"autoAudio",0,0,2);d.soundAt=num(L"soundAt",0,0,2);
    d.large=flag(L"large");d.reduce=flag(L"reduce");d.tray=flag(L"tray");d.task=flag(L"task");
    d.widget=flag(L"widget");d.stay=flag(L"stay");d.locked=flag(L"locked");d.topmost=flag(L"topmost");
    d.hideFull=flag(L"hideFull",true);d.snap=flag(L"snap",true);d.urgent=flag(L"urgent");
    d.low=flag(L"low",d.low); d.severe=flag(L"severe");d.full=flag(L"full");d.charge=flag(L"charge");
    d.rumble=flag(L"rumble");d.sound=flag(L"sound");d.useFile=flag(L"useFile");d.wave=str(L"wave",1000);
    d.apps=flag(L"apps");d.switches=flag(L"switches");d.batteryOnly=flag(L"batteryOnly");
    d.headsetScope=flag(L"headsetScope");d.retain=flag(L"retain",true);
    return d;
}
void ConfigureDevices(HWND host,const std::wstring& raw,int threshold,bool gaming){
    static bool suspended=false;
    if(initialized && raw==applied && threshold==appliedThreshold && suspended==gaming) return;
    auto d=DecodeDevices(raw,threshold);
    if(!initialized || d.keys!=prefs.keys || suspended!=gaming){
        int mask=0;
        for(int i=0;i<3;++i) UnregisterHotKey(host,kPeripheralHotkey+i);
        for(int i=0;!gaming && i<3;++i) {
            unsigned code=d.keys[i], vk=code&255, mods=code>>8;
            const bool digit=vk>='1' && vk<='9';
            const bool builtIn=(mods==3 && (vk=='S'||vk=='O'||vk=='I'||digit)) || (mods==7 && digit);
            if(code && (builtIn || !(mods&7) || !vk || !RegisterHotKey(host,kPeripheralHotkey+i,mods|MOD_NOREPEAT,vk))) mask|=1<<i;
        }
        conflicts.store(mask);
    }
    for(int i=0;i<kMaxDevices;++i)dockThresholds[i].store(d.Threshold(i),std::memory_order_relaxed);
    for(int i=0;i<kMaxDevices;++i)
        if(d.inventory.rows[i].id!=prefs.inventory.rows[i].id)alerts[i]={};
    prefs=std::move(d); applied=raw; appliedThreshold=threshold; initialized=true;
    fusion_keep_history(prefs.retain?1:0);
    suspended=gaming;
    if(gaming) StopDeviceDisplays(host);
    else RefreshDeviceDisplays(host,(fusion_status()&2)!=0,true);
}
bool SyncInventory(HWND host){
    Inventory now;
    const auto& old=prefs.inventory;
    bool changed=old.count!=now.count;
    for(int i=0;!changed && i<now.count;i++){
        const auto& a=old.rows[i]; const auto& b=now.rows[i];
        changed=a.id!=b.id || a.kind!=b.kind || a.writable!=b.writable ||
            a.dpi!=b.dpi || wcscmp(a.name,b.name)!=0 || !std::equal(std::begin(a.stages),std::end(a.stages),std::begin(b.stages));
    }
    if(changed){
        // Keep global registrations untouched when only the device list changed.
        auto next=DecodeDevices(applied,appliedThreshold,now);
        for(int i=0;i<kMaxDevices;++i){
            if(old.rows[i].id!=now.rows[i].id)alerts[i]={};
            dockThresholds[i].store(next.Threshold(i),std::memory_order_relaxed);
        }
        prefs=std::move(next);
        if(host)RefreshDeviceDisplays(host,(fusion_status()&2)!=0,true);
    } else prefs.inventory=now;
    return changed;
}
bool DeviceSound(const std::wstring& file){
    if(file.empty()) return MessageBeep(MB_ICONEXCLAMATION)!=0;
    if(file.size()<7||file[1]!=L':'||file[2]!=L'\\'||_wcsicmp(file.c_str()+file.size()-4,L".wav")!=0) return false;
    return PlaySoundW(file.c_str(),nullptr,SND_ASYNC|SND_FILENAME|SND_NODEFAULT)!=FALSE;
}
bool DeviceVibration(int pulses,int strength,int duration){
    if(pulses<1 || pulses>5 || strength<10 || strength>100 || duration<100 || duration>600) return false;
    std::lock_guard lock(vibrationLock);
    if(vibrating) return false;
    DWORD slot=XUSER_MAX_COUNT;
    XINPUT_STATE st{};
    for(DWORD i=0;i<XUSER_MAX_COUNT;++i) if(XInputGetState(i,&st)==ERROR_SUCCESS){
        if(slot!=XUSER_MAX_COUNT)return false;
        slot=i;
    }
    if(slot==XUSER_MAX_COUNT)return false;
    vibrating=true;
    motor=std::jthread([=](std::stop_token stop){
        auto speed=WORD(strength*65535/100);
        XINPUT_VIBRATION on{speed,speed}, off{};
        for(int i=0;i<pulses && !stop.stop_requested();++i){
            if(XInputSetState(slot,&on)!=ERROR_SUCCESS)break;
            Sleep(DWORD(duration));
            XInputSetState(slot,&off);
            if(i+1<pulses) Sleep(140);
        }
        XInputSetState(slot,&off);
        vibrating=false;
    });
    return true;
}
// 1 normal, 2 urgent, 4 connected to power, 8 reached full. Missing reads
// preserve hysteresis and never generate a charge transition.
int AlertMemory::Observe(unsigned code,int regular,int urgent){
    if(!code)return 0;
    int p=int(code&127)-1;
    bool power=(code&128)!=0;
    int events=known && power && !charging ? 4:0;
    if(known && p==100 && previous<100 && (charging || power))events|=8;
    if(power||p>=regular+5)low=false;
    if(power||p>=urgent+5)critical=false;
    if(!power && p<=regular && !low){events|=1;low=true;}
    if(!power && p<=urgent && !critical){events|=2;critical=true;}
    previous=p;known=true;charging=power;
    return events;
}
void DeviceTick(HWND host,bool paused,const DeviceNotice& notify,const std::function<void(int)>& audio){
    RefreshDeviceDisplays(host,paused);
    if(paused)return;
    const auto now=std::time(nullptr);
    for(int i:prefs.order){
        unsigned code=fusion_level(i);
        if(!code)continue;
        const int warn=prefs.Threshold(i), critical=std::min(warn-1,prefs.critical);
        const int e=alerts[i].Observe(code,warn,critical);
        if(!e || prefs.muted[i]==-1 || prefs.muted[i]>now)continue;
        auto name=prefs.Name(i);
        if((e&8)&&prefs.full)notify(3*kMaxDevices+i,name+L" 已充满",L"电量 100%，可以断开充电。");
        else if((e&4)&&prefs.charge)notify(2*kMaxDevices+i,name+L" 开始充电",PeripheralLabel(i));
        const bool severe=(e&2) && prefs.severe;
        if(prefs.low && (severe || (e&1)))
            notify((severe?kMaxDevices:0)+i,name+(severe?L" 严重低电量":L" 电量不足"),L"剩余 "+PeripheralLabel(i)+L"，请及时充电。");
        if(prefs.sound && (((e&1)&&prefs.soundAt!=1)||((e&2)&&prefs.soundAt!=2)))
            if(!DeviceSound(prefs.useFile?prefs.wave:L""))DeviceSound(L"");
        if(prefs.inventory.rows[i].kind==3 && (e&1) && prefs.rumble)DeviceVibration(prefs.pulses,prefs.strength,prefs.duration);
    }
    static unsigned long long last=0;
    static int misses=0;
    static bool connected=false, known=false;
    const auto stamp=fusion_completed();
    if(!stamp || last==stamp)return;
    last=stamp;
    bool online=HasHeadset();
    if(online)misses=0;
    else if(connected && ++misses<2)return;
    if(known && online!=connected && prefs.autoAudio && (online || prefs.autoAudio==2))
        audio(online?2:4);
    connected=online; known=true;
}
void DeviceShutdown(HWND host){
    for(int i=0;i<3;++i) UnregisterHotKey(host,kPeripheralHotkey+i);
    StopDeviceDisplays(host);
    std::lock_guard lock(vibrationLock);
    if(motor.joinable()){motor.request_stop();motor.join();}
}
}
