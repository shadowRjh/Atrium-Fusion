#pragma once
#include <string>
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
int fusion_dpi_child(unsigned target,unsigned expected);
unsigned fusion_control_dpi(unsigned target,unsigned expected);
void fusion_pause(int paused);
int fusion_child(unsigned index);
unsigned fusion_level(unsigned index);
int fusion_choose(unsigned count, int current, unsigned requested);
int fusion_switch(void* context, int (*callback)(void*, unsigned, unsigned));
}
namespace atrium {
inline constexpr const wchar_t* kPeripheralNames[] = {L"G502 X", L"NUT75", L"Alpha Pro", L"BIGBIG WON"};
inline constexpr const wchar_t* kPeripheralIcons[] = {L"\uE962", L"\uE765", L"\uE7F6", L"\uE7FC"};
inline std::wstring PeripheralLabel(unsigned i)
{
    unsigned code = fusion_level(i);
    if (!code)
        return L"未连接或无读数";
    return std::to_wstring((code & 127) - 1) + ((code & 128) ? L"%  充电中" : L"%");
}
inline std::wstring PeripheralTip()
{
    std::wstring result = L"音频与外设";
    for (unsigned i = 0; i < 4; ++i)
        result += std::wstring(L"\n") + kPeripheralNames[i] + L"   " + PeripheralLabel(i);
    return result;
}
}
