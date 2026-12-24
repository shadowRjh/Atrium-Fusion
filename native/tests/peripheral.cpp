#include "peripheral.h"
#include "settings.h"
#include <cstdio>
#include <winrt/base.h>

using namespace atrium;

#define CHECK(expr) do { if (!(expr)) { std::printf("failed line %d\n", __LINE__); return 1; } } while(false)
int main()
{
    winrt::init_apartment();
    Inventory live;
    live.count=4;
    for(int i=0;i<4;++i) {
        live.rows[i].id=unsigned(i+1);
        live.rows[i].kind=i;
        wcscpy_s(live.rows[i].name,L"Local");
    }
    live.rows[0].dpi=800;
    live.rows[0].writable=1;
    Settings saved, restored;
    saved.peripheralOptions = LR"({"name_0000000000000001":"测试鼠标","visible_0000000000000002":false,"orderIds":"0000000000000003,0000000000000004,0000000000000001,0000000000000002","threshold_0000000000000003":30,"warn":20,"pinId":"0000000000000004","groupCount":4,"mute_0000000000000002":-1,"rule":4,"theme":2,"layout":0,"locked":true,"opacity":75,"stay":true,"soundAt":2,"key1":577,"bind4":"endpoint","retain":false,"duration":400,"pulses":5})";
    CHECK(Settings::FromJson(saved.ToJson(),Settings{},restored));
    auto a=DecodeDevices(restored.peripheralOptions,10,live);
    CHECK(a.Name(0)==L"测试鼠标" && a.Visible()==std::vector<int>({2,3,0}));
    CHECK(a.pin==3 && a.groupCount==4 && a.muted[1]==-1 && a.rule==4);
    CHECK(a.Threshold(0)==20 && a.Threshold(2)==30 && a.low);
    CHECK(a.QuickMouse()==0);
    auto swapped=live;
    std::swap(swapped.rows[0],swapped.rows[1]);
    auto reordered=DecodeDevices(restored.peripheralOptions,10,swapped);
    CHECK(reordered.Name(1)==L"测试鼠标" && reordered.QuickMouse()==1 && reordered.muted[0]==-1);
    auto another=live;
    another.count=1;
    another.rows[0].id=23;
    another.rows[0].writable=0;
    auto other=DecodeDevices(restored.peripheralOptions,10,another);
    CHECK(other.Name(0)==L"Local" && other.QuickMouse()<0 && other.pin==-1 && other.Visible().size()==1);
    auto bh=live;
    wcscpy_s(bh.rows[3].name,L"黑鲨 黑魔导 BH02");
    auto pad=DecodeDevices(L"{}",10,bh);
    CHECK(pad.Name(3)==L"黑鲨 黑魔导 BH02" && pad.CompactName(3)==L"黑鲨黑魔导");
    pad.names[3]=L"客厅手柄";
    CHECK(pad.CompactName(3)==L"客厅手柄");
    Inventory empty;
    empty.count=0;
    CHECK(DecodeDevices(restored.peripheralOptions,10,empty).Visible().empty());
    CHECK(a.theme==2 && a.layout==0 && a.locked && a.opacity==75 && a.stay);
    CHECK(a.soundAt==2 && a.keys[1]==577 && a.audio[4]==L"endpoint" && !a.retain && a.duration==400 && a.pulses==5);
    auto b=DecodeDevices(LR"({"order":"0119","opacity":999,"groupCount":-5,"theme":97,"pin":4,"duration":0,"skin":14,"critical":100,"name2":"x\ny"})",0,live);
    CHECK(!b.low && b.opacity==100 && b.groupCount==1 && b.theme==0 && b.pin==-1 && b.skin==0 && b.names[2].empty());
    CHECK(b.duration==250 && b.critical==5 && b.Visible()==std::vector<int>({0,1,2,3}));
    auto c=DecodeDevices(L"invalid",15);
    CHECK(c.low && c.warn==15 && c.retain && !c.rumble && !c.widget && !c.task && !c.tray);
    CHECK(!c.compatibility && !c.Gaming(false) && c.Gaming(true));
    saved.peripheralOptions = LR"({"compatibility":true,"gameMode":2,"name0":"G502 X"})";
    CHECK(Settings::FromJson(saved.ToJson(),Settings{},restored));
    const auto manual = DecodeDevices(restored.peripheralOptions,20,live);
    CHECK(manual.compatibility && manual.Gaming(false) && manual.Gaming(true) && manual.Name(0)==L"Local");
    const auto off = DecodeDevices(LR"({"gameMode":0})",20);
    CHECK(!off.Gaming(false) && !off.Gaming(true));
    CHECK(DecodeDevices(LR"({"gameMode":3})",20).gameMode==1);
    auto d=DecodeDevices(LR"({"dpiCount_0000000000000001":3,"dpi0_0000000000000001":500,"dpi1_0000000000000001":800,"dpi2_0000000000000001":2400,"quickDpi":false})",10,live);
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
