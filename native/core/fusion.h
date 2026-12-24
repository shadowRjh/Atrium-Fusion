#pragma once
#include <string>
#include <array>
#include <cwchar>
struct FusionDevice {
    unsigned long long id{};
    unsigned kind{}, code{}, dpi{}, writable{}, stages[8]{};
    wchar_t name[32]{}, transport[32]{}, provider[32]{};
};
static_assert(sizeof(FusionDevice)==248);
inline constexpr int kMaxDevices=16;
struct DawnBar { float left, top, right, bottom, fill; };
struct DawnMeter { DawnBar bars[24]; };
static_assert(sizeof(DawnMeter) == 24 * 5 * sizeof(float));
extern "C" {
DawnMeter fusion_meter(float left, float right, float middle, float height, int percent);
int fusion_meter_value(float left, float right, float x);
void fusion_refresh();
void fusion_keep_history(int keep);
void fusion_history(const wchar_t* path, size_t len);
void fusion_interval(unsigned seconds);
unsigned long long fusion_completed();
unsigned fusion_status();
unsigned fusion_dpi();
int fusion_inventory();
void fusion_changed();
unsigned fusion_snapshot(FusionDevice*,unsigned);
int fusion_dpi_child(unsigned target,unsigned expected,unsigned long long id);
unsigned fusion_control_dpi(unsigned long long id,unsigned target,unsigned expected);
void fusion_pause(int paused);
int fusion_child(unsigned index);
unsigned fusion_level(unsigned index);
int fusion_choose(unsigned count, int current, unsigned requested);
int fusion_switch(void* context, int (*callback)(void*, unsigned, unsigned));
}
namespace atrium {
inline std::wstring DeviceKey(unsigned long long id) {
    wchar_t text[17]{};
    swprintf_s(text,L"%016llx",id);
    return text;
}
struct Inventory {
    std::array<FusionDevice,kMaxDevices> rows{};
    int count = int(fusion_snapshot(rows.data(),kMaxDevices));
    int DpiIndex() const {
        for(int i=0;i<count;++i)if(rows[i].writable && rows[i].dpi)return i;
        return -1;
    }
    int First(unsigned kind) const {
        for(int i=0;i<count;++i)if(rows[i].kind==kind)return i;
        return -1;
    }
    const wchar_t* Icon(int i) const {
        constexpr const wchar_t* icons[]={L"\uE962",L"\uE765",L"\uE7F6",L"\uE7FC",L"\uE772"};
        return icons[i>=0 && i<count && rows[i].kind<4?rows[i].kind:4];
    }
};
inline bool HasHeadset() {return Inventory{}.First(2)>=0;}
inline std::wstring LevelText(unsigned code)
{
    if (!code)
        return L"未提供电量";
    return std::to_wstring((code & 127) - 1) + ((code & 128) ? L"%  充电中" : L"%");
}
inline std::wstring PeripheralLabel(unsigned i){return LevelText(fusion_level(i));}
inline std::wstring PeripheralTip()
{
    std::wstring result = L"音频与外设";
    Inventory devices;
    for (int i = 0; i < devices.count; ++i)
        result += std::wstring(L"\n") + devices.rows[i].name + L"   " + LevelText(devices.rows[i].code);
    return result;
}
}
