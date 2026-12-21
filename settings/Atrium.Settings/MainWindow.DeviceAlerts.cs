using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Runtime.InteropServices;
using System.Text.Json.Nodes;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    [DllImport("winmm.dll",EntryPoint="PlaySoundW",CharSet=CharSet.Unicode,ExactSpelling=true)]
    private static extern bool PlayDeviceFile(string file,nint module,uint flags);
    [DllImport("user32.dll",EntryPoint="MessageBeep")]
    private static extern bool PlayDeviceBeep(uint kind);
    private void ChooseDeviceWave()
    {
        var paths=NativeFileDialog.PickFiles(WinRT.Interop.WindowNative.GetWindowHandle(this),"WAV 音频",App.LogCrash);
        if(paths.Length==0)return;
        string path=paths[0];
        if(!path.EndsWith(".wav",StringComparison.OrdinalIgnoreCase) || path.Length>1000 || path.Length<7 || path[1]!=':' || !File.Exists(path)){
            DeviceMessage("请选择本机磁盘上的 .wav 文件。");
            return;
        }
        ChangeDevice(("wave",path),("useFile",true));
    }
    private void TestDeviceSound()
    {
        string file=Opt("wave","");
        bool ok=Opt("useFile",false)
            ? file.Length>=7 && file[1]==':' && file.EndsWith(".wav",StringComparison.OrdinalIgnoreCase) && File.Exists(file) && PlayDeviceFile(file,0,0x20003)
            : PlayDeviceBeep(0x30);
        DeviceMessage(ok?"正在试听提示音。":"无法播放，请检查 WAV 文件和输出设备。");
    }
    private async Task TestDevicePulse()
    {
        var reply=await _client.DeviceCall(new JsonObject{["action"]="vibrate",["pulses"]=Opt("pulses",2),["strength"]=Opt("strength",60),["duration"]=Opt("duration",250)});
        if(!_updatesClosed && _section==4) DeviceMessage(reply?["ok"]?.GetValue<bool>()==true ?
            "已发出振动测试指令。":"测试未执行。请启动新版 Dock，只连接一台 XInput 手柄，等待上次测试结束。");
    }
    private void AlertsSection()
    {
        var pane=_devicePane.Children;
        pane.Add(DeviceText("电量与充电通知",16,true));
        int[] levels=LowLimit==5?[5,10,15,20,30,40]:[10,15,20,30,40];
        var low=DeviceSegments(levels.Select(v=>v+"%").ToArray(),Array.IndexOf(levels,LowLimit),i=>ChangeDevice(("warn",levels[i])));
        int[] serious=new[]{5,10,15}.Where(n=>n<LowLimit).ToArray();
        var critical=Amounts("critical",serious.Length==0?[5]:serious,5);
        foreach(var b in low.Children.OfType<RadioButton>())b.IsEnabled=EnabledLow;
        foreach(var b in critical.Children.OfType<RadioButton>())b.IsEnabled=EnabledLow && Opt("severe",false) && serious.Length>0;
        var severe=FlagRow("严重低电量告警","severe","阈值须低于常规提醒。单设备阈值较低时自动下调。");
        ((ToggleSwitch)severe.Children[1]).IsEnabled=EnabledLow && serious.Length>0;
        pane.Add(SettingsGroup(
            DeviceSetting("低电量提醒",DeviceToggle(EnabledLow,v=>ChangeDevice(("low",v),("warn",LowLimit))),"低于阈值时通知一次，电量回升 5% 后恢复检测。"),
            DeviceSetting("低电量阈值",low,"可在设备详情单独设置。"),severe,DeviceSetting("严重低电量阈值",critical),
            FlagRow("充满电提醒","full","检测到充电达到 100% 时通知。NUT75 和 Alpha Pro 目前只提供电量。"),FlagRow("开始充电提醒","charge")));
        pane.Add(DeviceText("低电量提示音",16,true));
        var path=Opt("wave","");
        pane.Add(SettingsGroup(
            FlagRow("播放提示音","sound","声音独立于通知开关，充电和设备静音期间不触发。"),
            DeviceSetting("提示音来源",DeviceSegments(["系统默认音","自选 .wav"],Opt("useFile",false)?1:0,i=>{
                if(i==1 && path.Length==0){ChooseDeviceWave();RenderSection();}
                else ChangeDevice(("useFile",i==1));
            })),
            DeviceSetting("音频文件与试听",DeviceActions(DeviceButton("选择 .wav",ChooseDeviceWave),DeviceButton("试听",TestDeviceSound)),path.Length>0?path:"尚未选择音频文件"),
            DeviceSetting("触发级别",Choices("soundAt",["常规与严重","仅严重","仅常规"]))));
        pane.Add(DeviceText("手柄振动",16,true));
        pane.Add(SettingsGroup(
            FlagRow("手柄低电量振动提醒","rumble","仅在手柄未充电且只有一台 XInput 手柄连接时触发。"),
            DeviceSetting("振动次数",Amounts("pulses",[1,2,3,4,5],2," 次")),
            DeviceSetting("振动强度",Amounts("strength",[30,60,85,100],60)),
            DeviceSetting("单次脉冲时长",Amounts("duration",[150,250,400,600],250," ms")),
            DeviceSetting("实机测试",DeviceButton("测试振动",()=>_=TestDevicePulse()),"立即按当前设置振动，不需要开启提醒。")));
    }
}
