using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Text.Json.Nodes;
using Windows.System;
using Windows.UI.Core;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private JsonObject? _deviceAudio;
    private bool _fetchingAudio;
    private TextBlock? _keyReport;
    private readonly string[] _audioActions=["切换扬声器 / 耳机","切换至扬声器","切换至耳机"];
    private JsonObject[] Endpoints(string kind) => (_deviceAudio?[kind] as JsonArray)?.OfType<JsonObject>().ToArray()??[];
    private async Task LoadDeviceAudio()
    {
        if(_fetchingAudio || _section!=5 || _page!=PeripheralPage || _updatesClosed)return;
        _fetchingAudio=true;
        try
        {
            var response=await _client.DeviceCall(new JsonObject{["action"]="list"});
            if(_updatesClosed || _page!=PeripheralPage || _section!=5)return;
            _deviceAudio=response?["ok"]?.GetValue<bool>()==true?response:null;
            if(_deviceAudio==null)DeviceMessage("音频服务未连接，请先启动新版 Atrium，再刷新列表。");
            RenderSection();
        }
        finally{_fetchingAudio=false;}
    }
    private async Task ApplyAudio(JsonObject command)
    {
        var reply=await _client.DeviceCall(command);
        if(_updatesClosed || _page!=PeripheralPage || _section!=5)return;
        bool ok=reply?["ok"]?.GetValue<bool>()==true;
        DeviceMessage(!ok?"操作未完成，请检查设备和应用是否在线。也可打开 Windows 混音器。":
            command["action"]?.ToString()=="route"?"已请求切换应用输出，部分应用需要重新开始播放。":"已应用到 Windows。");
        if(ok && command["action"]?.ToString()=="route")await Task.Delay(450);
        await LoadDeviceAudio();
    }
    private static string Field(JsonObject obj,string key)=>obj[key]?.ToString()??"";
    private ComboBox EndpointList(string type,int binding=-1,JsonObject? session=null)
    {
        var devices=Endpoints(type);
        var names=devices.Select(d=>Field(d,"name")).ToList();
        bool bind=binding>=0;
        var current=Array.FindIndex(devices,d=>d["current"]?.GetValue<bool>()==true);
        if(bind){
            string id=Opt("bind"+binding,"");
            names.Insert(0,binding>=3?"沿用全局":"自动识别");
            current=id.Length==0?0:Array.FindIndex(devices,d=>Field(d,"id")==id)+1;
            if(current==0 && id.Length!=0){current=names.Count;names.Add("已绑定设备暂时离线");}
        }else if(session!=null){
            names.Insert(0,"跟随系统默认");
            current=-1;
        }
        var box=DeviceSelect(names.ToArray(),current,index=>{
            if(bind){
                if(index<=devices.Length)ChangeDevice(("bind"+binding,index==0?"":Field(devices[index-1],"id")));
            }else if(session!=null){
                _=ApplyAudio(new JsonObject{["action"]="route",["key"]=Field(session,"key"),["source"]=Field(session,"source"),["id"]=index==0?"":Field(devices[index-1],"id")});
            }else _=ApplyAudio(new JsonObject{["action"]=type=="inputs"?"mic":"output",["id"]=Field(devices[index],"id")});
        },session!=null?222:310);
        box.PlaceholderText=session!=null?"切换应用输出…":"暂无可用设备";
        box.IsEnabled=devices.Length>0 || bind;
        return box;
    }
    private UIElement AudioSessionRow(JsonObject session)
    {
        int percent=session["volume"]?.GetValue<int>()??0;
        string name=Field(session,"name"),key=Field(session,"key"),source=Field(session,"source");
        bool muted=session["muted"]?.GetValue<bool>()==true;
        var slider=new Slider{Width=145,Maximum=100,StepFrequency=1,Value=percent,VerticalAlignment=VerticalAlignment.Center};
        var level=DeviceText(percent+"%",13,true);
        level.Width=42;
        var apply=DeviceButton("应用",()=>_=ApplyAudio(new JsonObject {["action"]="volume",["key"]=key,["source"]=source,["value"]=(int)slider.Value}));
        apply.IsEnabled=false;
        slider.ValueChanged+=(_,e)=>{level.Text=(int)e.NewValue+"%";apply.IsEnabled=(int)e.NewValue!=percent;};
        var toggle=DeviceButton(muted?"取消静音":"静音",()=>_=ApplyAudio(new JsonObject{["action"]="mute",["key"]=key,["source"]=source,["muted"]=!muted}));
        string endpoint=Endpoints("outputs").FirstOrDefault(d=>Field(d,"id")==source)?["name"]?.ToString()??"";
        var stack=new StackPanel{Spacing=3};
        stack.Children.Add(DeviceSetting(name,DeviceActions(slider,level,apply,toggle),session["active"]?.GetValue<bool>()==true?"正在播放":"空闲"));
        if(key!="#system")stack.Children.Add(DeviceLine(DeviceNote("当前输出 · "+endpoint),EndpointList("outputs",-1,session)));
        return stack;
    }
    private static string KeyName(int code)
    {
        if(code==0)return "未设置";
        int vk=code&255;
        string key=vk is >=48 and <=57 or >=65 and <=90?((char)vk).ToString():((VirtualKey)vk).ToString();
        return ((code&512)!=0?"Ctrl + ":"")+((code&256)!=0?"Alt + ":"")+((code&1024)!=0?"Shift + ":"")+((code&2048)!=0?"Win + ":"")+key;
    }
    private void KeyStatus()
    {
        if(_keyReport==null)return;
        var failed=_audioActions.Where((_,i)=>((_battery?.KeyErrors??0)&(1<<i))!=0).ToArray();
        _keyReport.Text=failed.Length==0?"单击后按组合键，Esc 取消。快捷键需包含 Ctrl、Alt 或 Shift。":"快捷键已被占用，请重新设置 "+string.Join("、",failed);
    }
    private FrameworkElement KeyRecorder(int slot)
    {
        string id="key"+slot;
        var b=new Button{Content=KeyName(Opt(id,0)),MinWidth=156,CornerRadius=new CornerRadius(14)};
        bool recording=false;
        void Cancel(){recording=false;b.Content=KeyName(Opt(id,0));}
        b.Click+=(_,_)=>{recording=true;b.Content="请按组合键…";b.Focus(FocusState.Keyboard);};
        b.LostFocus+=(_,_)=>Cancel();
        b.PreviewKeyDown+=(_,e)=>{
            if(!recording)return;
            int key=(int)e.Key;
            if(e.Key==VirtualKey.Escape){Cancel();e.Handled=true;return;}
            if(e.Key==VirtualKey.Tab)return;
            e.Handled=true;
            if(key is 16 or 17 or 18 or 91 or 92 or >=160 and <=165)return;
            static bool Down(VirtualKey k)=>(InputKeyboardSource.GetKeyStateForCurrentThread(k)&CoreVirtualKeyStates.Down)!=0;
            int mods=(Down(VirtualKey.Menu)?1:0)|(Down(VirtualKey.Control)?2:0)|(Down(VirtualKey.Shift)?4:0)|
                (Down(VirtualKey.LeftWindows)||Down(VirtualKey.RightWindows)?8:0);
            if((mods&7)==0 || key is <1 or >254){b.Content="请加修饰键";return;}
            int code=mods*256+key;
            if(Enumerable.Range(0,3).Any(i=>i!=slot && Opt("key"+i,0)==code)){b.Content="快捷键重复";return;}
            Cancel();
            ChangeDevice((id,code));
        };
        return DeviceActions(b,DeviceButton("清除",()=>ChangeDevice((id,0))));
    }
    private async Task ClearDeviceHistory()
    {
        if(await AskAsync(new ContentDialog{Title="清除外设历史读数？",Content="清除本配置的电量记录，并在趋势图中忽略此前的 MyFinder 样本。保留 MyFinder 原始文件。清除后无法撤销。",
            PrimaryButtonText="清除",CloseButtonText="取消",DefaultButton=ContentDialogButton.Close})!=ContentDialogResult.Primary)return;
        try{
            var dir=System.IO.Path.Combine(CoreClient.DataDirectory,"PeripheralHistory");
            Directory.CreateDirectory(dir);
            File.WriteAllText(System.IO.Path.Combine(dir,"reset.txt"),DateTimeOffset.UtcNow.ToUnixTimeSeconds().ToString(System.Globalization.CultureInfo.InvariantCulture));
            for(int i=0;i<8;i++)File.Delete(System.IO.Path.Combine(dir,$"day-{i}.csv"));
            _archive=new();
            _archiveLoaded=false;
            DeviceMessage("已清除当前配置的历史读数。");
        }catch(Exception e)when(e is IOException or UnauthorizedAccessException){DeviceMessage("部分历史记录无法清除，请稍后重试。");}
    }
    private async Task DeviceLink(string address)
    {
        try{if(await Launcher.LaunchUriAsync(new Uri(address)))return;}catch(Exception){}
        DeviceMessage("未能打开系统页面。");
    }
    private void AudioSection()
    {
        var pane=_devicePane.Children;
        pane.Add(DeviceLine(DeviceText("音源与麦克风",16,true),DeviceActions(DeviceButton("打开混音器",()=>_=DeviceLink("ms-settings:apps-volume")),DeviceButton("刷新列表",()=>_=LoadDeviceAudio()))));
        pane.Add(SettingsGroup(
            DeviceSetting("默认音频输出",EndpointList("outputs"),"切换后立即生效。"),
            DeviceSetting("默认音频输入（麦克风）",EndpointList("inputs"),"同时切换 Windows 默认与通信设备。"),
            FlagRow("主面板常驻应用音量","apps","显示最多两个活跃应用的音量控制。"),
            FlagRow("常驻扬声器 / 耳机切换","switches","耳机休眠或离线时仍保留切换按钮。"),
            FlagRow("主面板仅显示电量","batteryOnly","隐藏面板中的音频模块，保留快捷键。"),
            DeviceSetting("连接耳机自动切换音源",Choices("autoAudio",["关闭","连入切耳机","连入切换 · 断开切回"]),"根据 Alpha Pro 电量读数判断，连续两次未读到视为断开。")));
        bool special=Opt("headsetScope",false);
        int offset=special?3:0;
        pane.Add(DeviceText("设备绑定与全局快捷键",16,true));
        _keyReport=DeviceNote("");
        KeyStatus();
        pane.Add(SettingsGroup(
            DeviceSetting("端点绑定作用域",DeviceSegments(["全局默认","Misiom Alpha Pro"],special?1:0,i=>ChangeDevice(("headsetScope",i==1))),"选择专属配置后，耳机在线时优先使用绑定的端点。"),
            DeviceSetting("扬声器按钮",EndpointList("outputs",offset)),
            DeviceSetting("耳机按钮",EndpointList("outputs",offset+1)),
            DeviceSetting("麦克风按钮",EndpointList("inputs",offset+2)),
            DeviceSetting("当前作用域",DeviceButton("恢复自动识别",()=>ChangeDevice(("bind"+offset,""),("bind"+(offset+1),""),("bind"+(offset+2),"")))),
            DeviceSetting(_audioActions[0],KeyRecorder(0)),DeviceSetting(_audioActions[1],KeyRecorder(1)),DeviceSetting(_audioActions[2],KeyRecorder(2)),_keyReport));
        pane.Add(DeviceLine(DeviceText("应用音量与独立输出路由",16,true),DeviceButton("刷新发声应用",()=>_=LoadDeviceAudio())));
        pane.Add(DeviceNote("拖动滑块后点「应用」。切换设备与静音会直接更改 Windows，撤销仅恢复 Atrium 配置。"));
        var apps=Endpoints("apps").OrderByDescending(a=>a["active"]?.GetValue<bool>()==true).ToArray();
        if(apps.Length==0)pane.Add(HubCard(DeviceNote("没有可用的音频会话。开始播放后刷新发声应用。")));
        else pane.Add(SettingsGroup(apps.Select(AudioSessionRow).ToArray()));
        pane.Add(DeviceText("续航与数据",16,true));
        pane.Add(SettingsGroup(
            DeviceSetting("续航预估方式",DeviceSegments(["按日均习惯","按连续使用"],Opt("continuous",false)?1:0,i=>ChangeDevice(("continuous",i==1))),"按最近 7 天记录的耗电量估算。"),
            FlagRow("跨重启保留读数","retain","关闭后停止写入新记录，已有历史保留。",true),
            DeviceSetting("清除历史读数",DeviceButton("清除",()=>_=ClearDeviceHistory()),"仅影响本配置，操作前会再次确认。"),
            DeviceSetting("Atrium Fusion Plus · 3.1",DeviceActions(DeviceButton("关于",()=>SelectPage(9)),DeviceButton("上游版本",()=>_=DeviceLink("https://github.com/wynter-yaxley/atrium-desktop/releases/latest"))),
                "上游原版不包含本地外设扩展，请保留此版本。")));
    }
}
