#include "peripheral.h"
#include "settings.h"
#include <cstdio>
#include <winrt/base.h>

using namespace atrium;

#define CHECK(expr) do { if (!(expr)) { std::printf("failed line %d\n", __LINE__); return 1; } } while(false)
int main()
{
    winrt::init_apartment();
    Settings saved, restored;
    saved.peripheralOptions = LR"({"name0":"测试鼠标","visible1":false,"order":"2301","threshold2":30,"warn":20,"pin":3,"groupCount":4,"mute1":-1,"rule":4,"theme":2,"layout":0,"locked":true,"opacity":75,"stay":true,"soundAt":2,"key1":577,"bind4":"endpoint","retain":false,"duration":400,"pulses":5})";
    CHECK(Settings::FromJson(saved.ToJson(),Settings{},restored));
    auto a=DecodeDevices(restored.peripheralOptions,10);
    CHECK(a.Name(0)==L"测试鼠标" && a.Visible()==std::vector<int>({2,3,0}));
    CHECK(a.pin==3 && a.groupCount==4 && a.muted[1]==-1 && a.rule==4);
    CHECK(a.Threshold(0)==20 && a.Threshold(2)==30 && a.low);
    CHECK(a.theme==2 && a.layout==0 && a.locked && a.opacity==75 && a.stay);
    CHECK(a.soundAt==2 && a.keys[1]==577 && a.audio[4]==L"endpoint" && !a.retain && a.duration==400 && a.pulses==5);
    auto b=DecodeDevices(LR"({"order":"0119","opacity":999,"groupCount":-5,"theme":97,"pin":4,"duration":0,"skin":14,"critical":100,"name2":"x\ny"})",0);
    CHECK(!b.low && b.opacity==100 && b.groupCount==1 && b.theme==0 && b.pin==-1 && b.skin==0 && b.names[2].empty());
    CHECK(b.duration==250 && b.critical==5 && b.Visible()==std::vector<int>({0,1,2,3}));
    auto c=DecodeDevices(L"invalid",15);
    CHECK(c.low && c.warn==15 && c.retain && !c.rumble && !c.widget && !c.task && !c.tray);
    CHECK(!c.compatibility && !c.Gaming(false) && c.Gaming(true));
    saved.peripheralOptions = LR"({"compatibility":true,"gameMode":2,"name0":"G502 X"})";
    CHECK(Settings::FromJson(saved.ToJson(),Settings{},restored));
    const auto manual = DecodeDevices(restored.peripheralOptions,20);
    CHECK(manual.compatibility && manual.Gaming(false) && manual.Gaming(true) && manual.Name(0)==L"G502 X");
    const auto off = DecodeDevices(LR"({"gameMode":0})",20);
    CHECK(!off.Gaming(false) && !off.Gaming(true));
    CHECK(DecodeDevices(LR"({"gameMode":3})",20).gameMode==1);
    auto d=DecodeDevices(LR"({"dpiCount":3,"dpi0":500,"dpi1":800,"dpi2":2400,"quickDpi":false})",10);
    CHECK(!d.quickDpi && d.dpi==std::vector<int>({500,800,2400}));
    CHECK(DecodeDevices(LR"({"dpiCount":2,"dpi0":800,"dpi1":800})",10).dpi.size()==4);
    AlertMemory state;
    auto sample=[&](int value,bool charging=false){ return state.Observe(unsigned(value+1)|(charging?128U:0U),20,10); };
    CHECK(sample(30)==0 && sample(20)==1 && sample(19)==0);
    CHECK(state.Observe(0,20,10)==0 && sample(10)==2 && sample(0)==0);
    CHECK(sample(24)==0 && sample(20)==0 && sample(25)==0 && sample(20)==1);
    CHECK(sample(9,true)==4 && sample(10,true)==0 && sample(99,true)==0);
    CHECK(sample(100)==8 && sample(100)==0 && sample(0)==3);
    std::puts("Peripheral options, missing readings, thresholds, hysteresis and charge transitions OK");
    return 0;
}
