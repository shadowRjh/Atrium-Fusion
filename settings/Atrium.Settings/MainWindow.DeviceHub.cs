using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using System.Text.Json.Nodes;
using Windows.ApplicationModel.DataTransfer;
using Windows.System;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private readonly StackPanel _devicePane = new() { Spacing = 14 };
    private readonly StackPanel _deviceAdjust = new() { Spacing = 12 };
    private SegmentTrack _deviceTabs = null!;
    private TextBlock _deviceNotice = null!;
    private int _section, _editingDevice = -1;
    private string? _rawOptions;
    private JsonObject _options = new();
    private bool _refreshPending;
    private JsonObject DeviceOptions
    {
        get
        {
            if (_rawOptions == CurrentSettings.PeripheralOptions) return _options;
            _rawOptions = CurrentSettings.PeripheralOptions;
            try { _options = JsonNode.Parse(_rawOptions) as JsonObject ?? new(); }
            catch (System.Text.Json.JsonException) { _options = new(); }
            return _options;
        }
    }
    private string ScopedOption(string key)
    {
        foreach(var field in new[]{"name","visible","threshold","mute","group"})
            if(key.StartsWith(field,StringComparison.Ordinal) && int.TryParse(key.AsSpan(field.Length),out int index))
                return field+"_"+DeviceId(index);
        if(key=="dpiCount" || key.StartsWith("dpi",StringComparison.Ordinal) && int.TryParse(key.AsSpan(3),out _))
            return key+"_"+DeviceId(DpiIndex);
        return key;
    }
    private T Opt<T>(string key, T fallback) =>
        DeviceOptions[ScopedOption(key)] is JsonValue v && v.TryGetValue<T>(out var value) ? value : fallback;
    private string Alias(int i) => Opt("name"+i, "").Trim() is {Length: >0} alias ? alias : Live[i].Name;
    private int LowLimit => Opt("warn", CurrentSettings.PeripheralThreshold > 0 ? (int)CurrentSettings.PeripheralThreshold : 20);
    private int Limit(int i) => Opt("threshold"+i,0) is >0 and <=50 ? Opt("threshold"+i,0) : LowLimit;
    private bool EnabledLow => Opt("low", CurrentSettings.PeripheralThreshold > 0);

    private void ChangeDevice(params (string Key, JsonNode? Value)[] changes)
    {
        if (_loading || _updatesClosed) return;
        var options = DeviceOptions;
        foreach (var (key, node) in changes) options[ScopedOption(key)] = node;
        if (Opt("critical",5) >= LowLimit) options["critical"] = LowLimit > 10 ? 10 : 5;
        var updated = options.ToJsonString();
        if (updated == CurrentSettings.PeripheralOptions) return;
        bool low = EnabledLow;
        int limit = LowLimit;
        Set(s => {
            s.PeripheralOptions = updated;
            s.PeripheralThreshold = low ? limit : 0;
        });
        if (_refreshPending) return;
        _refreshPending = true;
        DispatcherQueue.TryEnqueue(() => {
            _refreshPending = false;
            if (_page != PeripheralPage) return;
            _editingDevice = -1;
            if (_section==0) DrawPeripherals();
            else RenderSection();
        });
    }

    private static StackPanel DeviceActions(params UIElement[] controls)
    {
        var row = new StackPanel { Orientation=Orientation.Horizontal, Spacing=7, VerticalAlignment=VerticalAlignment.Center };
        foreach(var item in controls) row.Children.Add(item);
        return row;
    }
    private static TextBlock DeviceNote(string text)
    {
        var note = DeviceText(text,12,false,true);
        note.TextWrapping = TextWrapping.Wrap;
        return note;
    }
    private static Border HubCard(UIElement child, double padding=16) => new()
    {
        Child=child, Padding=new Thickness(padding), Background=Tokens.Brush("CardBrush"),
        CornerRadius=new CornerRadius(18), BorderBrush=Tokens.Brush("CardStrokeBrush"), BorderThickness=new Thickness(1)
    };
    private static Grid DeviceSetting(string title, FrameworkElement input, string help="")
    {
        var caption = new StackPanel { Spacing=3, VerticalAlignment=VerticalAlignment.Center };
        var text=DeviceText(title,14,true);
        text.TextWrapping=TextWrapping.Wrap;
        caption.Children.Add(text);
        if(help.Length>0) caption.Children.Add(DeviceNote(help));
        var line = DeviceLine(caption,input);
        line.MinHeight=41;
        return line;
    }
    private static Border SettingsGroup(params UIElement[] elements)
    {
        var list=new StackPanel { Spacing=10 };
        foreach(var item in elements)
        {
            if (list.Children.Count>0) list.Children.Add(new Border { Height=1,Background=Tokens.Brush("SeparatorBrush") });
            list.Children.Add(item);
        }
        return HubCard(list);
    }
    private void DeviceMessage(string message)
    {
        if(message.Length>0 && CenterScroll.VerticalOffset>120 && _page==PeripheralPage)
        {
            ShowMessage(InfoBarSeverity.Informational,"外设",message);
            return;
        }
        _deviceNotice.Text=message;
        _deviceNotice.Visibility=message.Length>0 ? Visibility.Visible : Visibility.Collapsed;
    }
    private static SegmentTrack DeviceSegments(string[] labels,int selected,Action<int> change)
    {
        var track=new SegmentTrack { VerticalAlignment=VerticalAlignment.Center, HorizontalAlignment=HorizontalAlignment.Left };
        var group=Guid.NewGuid().ToString("N");
        for(int i=0;i<labels.Length;i++)
        {
            int index=i;
            var b=new RadioButton { GroupName=group, IsChecked=i==selected, Content=labels[i],
                Style=(Style)Application.Current.Resources["SegmentStyle"] };
            b.Checked+=(_,_)=>change(index);
            track.Children.Add(b);
        }
        return track;
    }
    private SegmentTrack Choices(string key,string[] labels,int fallback=0) =>
        DeviceSegments(labels,Opt(key,fallback),i=>ChangeDevice((key,i)));
    private SegmentTrack Amounts(string key,int[] values,int fallback,string unit="%") =>
        DeviceSegments(values.Select(v=>v+unit).ToArray(),Array.IndexOf(values,Opt(key,fallback)),i=>ChangeDevice((key,values[i])));
    private static ToggleSwitch DeviceToggle(bool value,Action<bool> change)
    {
        var sw=new ToggleSwitch { IsOn=value,OnContent="",OffContent="",MinWidth=44, Width=48, VerticalAlignment=VerticalAlignment.Center };
        sw.Toggled+=(_,_)=>change(sw.IsOn);
        return sw;
    }
    private Grid FlagRow(string label,string key,string help="",bool fallback=false) =>
        DeviceSetting(label,DeviceToggle(Opt(key,fallback),v=>ChangeDevice((key,v))),help);
    private static TextBox DeviceField(string value,string hint,int length,Action<string> save)
    {
        var box=new TextBox{ Text=value,PlaceholderText=hint,MaxLength=length,Width=226,CornerRadius=new CornerRadius(9),
            VerticalAlignment=VerticalAlignment.Center };
        void Commit()
        {
            string edit=box.Text.Trim();
            if (edit==value) return;
            value=edit;
            save(edit);
        }
        box.LostFocus+=(_,_)=>Commit();
        box.KeyDown+=(_,e)=> { if(e.Key==VirtualKey.Enter){Commit();e.Handled=true;} };
        return box;
    }
    private static ComboBox DeviceSelect(string[] names,int selected,Action<int> change,double width=256)
    {
        var box=new ComboBox { Width=width,VerticalAlignment=VerticalAlignment.Center,CornerRadius=new CornerRadius(9) };
        foreach(var name in names) box.Items.Add(name);
        if (selected>=0 && selected<names.Length) box.SelectedIndex=selected;
        box.SelectionChanged+=(_,_)=>{if(box.SelectedIndex>=0) change(box.SelectedIndex);};
        return box;
    }
    private StackPanel DeviceHub()
    {
        var root=new StackPanel { Visibility=Visibility.Collapsed, Spacing=14 };
        _deviceTabs=DeviceSegments(["设备","外观","显示位置","桌面插件","提醒","音频与数据","运行模式"],0,SwitchSection);
        root.Children.Add(_deviceTabs);
        _deviceNotice=DeviceNote("");
        _deviceNotice.Visibility=Visibility.Collapsed;
        root.Children.Add(_deviceNotice);
        root.Children.Add(_devicePage);
        root.Children.Add(_devicePane);
        var search=new KeyboardAccelerator { Key=VirtualKey.K,Modifiers=VirtualKeyModifiers.Control };
        search.Invoked+=(_,e)=>{
            if(_page!=PeripheralPage)return;
            GoDeviceTab(0);
            CenterScroll.ChangeView(null,0,null,true);
            _deviceSearch?.Focus(FocusState.Keyboard);
            _deviceSearch?.SelectAll();
            e.Handled=true;
        };
        root.KeyboardAccelerators.Add(search);
        CenterStack.Children.Insert(CenterStack.Children.IndexOf(MainIme)+1,root);
        return root;
    }
    private void GoDeviceTab(int index) => ((RadioButton)_deviceTabs.Children[index+1]).IsChecked=true;
    private void SwitchSection(int index)
    {
        _section=index;
        _sides[PeripheralPage]=index==0?_peripheralSide:null;
        _peripheralSide.Visibility=index==0 ? Visibility.Visible : Visibility.Collapsed;
        _devicePage.Visibility=_peripheralSide.Visibility;
        _devicePane.Visibility=index==0?Visibility.Collapsed:Visibility.Visible;
        ArrangeInspector();
        CenterScroll.ChangeView(null,0,null,true);
        DeviceMessage("");
        _editingDevice=-1;
        RenderSection();
        if(index==5) _=LoadDeviceAudio();
        else _deviceAudio=null;
    }
    private void RenderSection()
    {
        _visualStage=null;
        _keyReport=null;
        _devicePane.Children.Clear();
        if (_section != 0 && _deviceBody != null)
        {
            _deviceBody.Children.Clear();
            _deviceAdjust.Children.Clear();
            _dpiBox=null;
            _editingDevice=-1;
        }
        switch(_section)
        {
            case 0: DrawPeripherals();break;
            case 1: AppearanceSection();break;
            case 2: DisplaySection();break;
            case 3: WidgetSection();break;
            case 4: AlertsSection();break;
            case 5: AudioSection();break;
            case 6: RuntimeSection();break;
        }
    }
    private void RuntimeSection()
    {
        bool compatible = Opt("compatibility",false);
        int game = Opt("gameMode",1);
        if (game is < 0 or > 2) game = 1;
        var desktop = DeviceSegments(["轻量","兼容"], compatible ? 1 : 0,
            i => ChangeDevice(("compatibility", i == 1)));
        var gaming = DeviceSegments(["关闭","自动","一直开启"], game,
            i => ChangeDevice(("gameMode", i)));
        var reset = DeviceButton("恢复推荐", () => ChangeDevice(("compatibility",false),("gameMode",1)));
        reset.IsEnabled = compatible || game != 1;
        string mode = compatible ? "兼容" : "轻量";
        string summary = game switch {
            2 => "电竞模式常开",
            1 => $"{mode}模式 · 自动识别游戏",
            _ => $"{mode}模式 · 电竞模式关闭"
        };
        _devicePane.Children.Add(DeviceLine(DeviceText(summary,19,true),reset));
        _devicePane.Children.Add(SettingsGroup(
            DeviceSetting("日常模式",desktop,compatible
                ? "音频与外设面板、桌面小组件使用软件渲染。遇到闪烁或显示异常时可选此项。"
                : "音频与外设面板、桌面小组件优先复用同屏 Dock 的显卡资源，遇到冲突时自动切回软件渲染。"),
            DeviceSetting("电竞模式",gaming,game switch {
                2 => "立即暂停 Dock。选择「自动」或「关闭」即可恢复桌面。",
                1 => $"前台游戏全屏或无边框铺满屏幕时启用。切回桌面后恢复{mode}模式，检测间隔约 3 秒。",
                _ => "游戏中保留日常模式，仍沿用原有的全屏电量暂停规则。"
            })));
        var info = new StackPanel { Spacing=8 };
        info.Children.Add(DeviceText("游戏期间",14,true));
        info.Children.Add(DeviceNote("暂停 Dock 玻璃渲染与桌面采集、桌面小组件、外设读取和 Atrium 音频快捷键。Windows 任务栏恢复显示，鼠标 DPI 和默认音频设备保持不变。"));
        info.Children.Add(DeviceNote("自动识别支持《永劫无间》。窗口化游戏可选「一直开启」。双击启动入口可重新打开设置。"));
        _devicePane.Children.Add(HubCard(info));
        _devicePane.Children.Add(DeviceNote("切换后可即时预览，点击「保存」记住选择。日常模式与电竞模式共用同一个 Atrium 主程序。"));
    }
    private void LoadDeviceOrder()
    {
        var order=Opt("orderIds","").Split(',');
        _order=Enumerable.Range(0,Live.Length).OrderBy(i=>{
            int rank=Array.IndexOf(order,DeviceId(i));
            return rank<0?int.MaxValue:rank;
        }).ToArray();
        _urgent=Opt("urgent",_savedDeviceUrgent);
        if(_sortTrack!=null) ((RadioButton)_sortTrack.Children[_urgent?2:1]).IsChecked=true;
    }
    private bool _savedDeviceUrgent;
    private SegmentTrack? _sortTrack;
    private void Reorder() => ChangeDevice(("orderIds",string.Join(",",_order.Select(DeviceId).Concat(Opt("orderIds","").Split(',').Where(s=>s.Length==16)).Distinct().Take(100))),("urgent",_urgent));
    private void PinDevice(int i,bool enable)
    {
        if(enable)ChangeDevice(("pinId",DeviceId(i)),("tray",true),("group"+i,0));
        else ChangeDevice(("pinId",""));
    }
    private void MuteDevice(int i,long duration) =>
        ChangeDevice(("mute"+i,duration>0?DateTimeOffset.UtcNow.ToUnixTimeSeconds()+duration:duration));
    private void CopyDevice(int i,bool feedback)
    {
        try
        {
            string label=Code(i)==0 ? "暂无读数" : PeripheralSample.Percent(Code(i))+"%";
            string summary=$"{Live[i].Name} · {PeripheralArchive.Kinds[Live[i].Kind]} · {DeviceConnection(i)} · {label}";
            if(feedback) summary+=$"\nAtrium Fusion Plus 3.1 · 近 7 天样本 {_archive.Lines[i].Count}\n实测电量和充电状态（请补充）\n复现步骤（请补充）";
            var data=new DataPackage();
            data.SetText(summary);
            Clipboard.SetContent(data);
            Clipboard.Flush();
            DeviceMessage(feedback?"已复制脱敏反馈模板，补充实测结果后可自行发送。":"已复制设备摘要。");
        }
        catch(Exception){DeviceMessage("剪贴板暂时不可用，请稍后重试。");}
    }
    private MenuFlyout DeviceMenu(int i)
    {
        var menu=new MenuFlyout();
        void Add(string name, Action action)
        {
            var item=new MenuFlyoutItem { Text=name };
            item.Click+=(_,_)=>action();
            menu.Items.Add(item);
        }
        Add("静音 1 小时",()=>MuteDevice(i,3600));
        Add("永久静音",()=>MuteDevice(i,-1));
        Add("恢复提醒",()=>MuteDevice(i,0));
        bool pinned=PinIndex==i;
        Add(pinned?"取消固定":"固定到主托盘",()=>PinDevice(i,!pinned));
        Add("复制摘要",()=>CopyDevice(i,false));
        return menu;
    }
    private void DeviceEditor(int i)
    {
        if(_editingDevice==i)return;
        _editingDevice=i;
        _deviceAdjust.Children.Clear();
        if(i<0)return;
        string name=Live[i].Name;
        var aliasKey=ScopedOption("name"+i);
        var alias=DeviceField(Opt(aliasKey,""),name,32,v=>ChangeDevice((aliasKey,v)));
        var top=DeviceButton("置顶",()=>{
            _order=[i,.._order.Where(k=>k!=i)];
            Reorder();
        });
        int rank=Array.IndexOf(_order,i);
        var up=DeviceButton("上移",()=>MovePeripheral(-1));
        var down=DeviceButton("下移",()=>MovePeripheral(1));
        top.IsEnabled=up.IsEnabled=!_urgent && rank>0;
        down.IsEnabled=!_urgent && rank<_order.Length-1;
        long mute=Opt("mute"+i,0L);
        bool muted=mute<0 || mute>DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        var silence=DeviceActions(DeviceButton("静音 1 小时",()=>MuteDevice(i,3600)),DeviceButton("永久静音",()=>MuteDevice(i,-1)));
        if(muted)silence.Children.Add(DeviceButton("恢复提醒",()=>MuteDevice(i,0)));
        var levels=new[]{0,10,15,20,30,40};
        var threshold=DeviceSegments(["跟随全局","10%","15%","20%","30%","40%"],Array.IndexOf(levels,Opt("threshold"+i,0)),k=>ChangeDevice(("threshold"+i,levels[k])));
        _dpiBox=null;
        if(CanSetDpi(i))_deviceAdjust.Children.Add(HubCard(MouseDpiSettings()));
        _deviceAdjust.Children.Add(SettingsGroup(
            DeviceSetting("显示名称",alias,"留空恢复为 "+name+"，回车或移开焦点确认。"),
            FlagRow("在主面板显示","visible"+i,"隐藏后仍会读取电量并保留提醒。",true),
            DeviceSetting("主面板排序",DeviceActions(top,up,down),_urgent?"切回手动顺序后可调整位置。":$"第 {rank+1} / {_order.Length} 位"),
            DeviceSetting("固定为主托盘图标",DeviceToggle(PinIndex==i,v=>PinDevice(i,v)),"固定时同时启用托盘。"),
            DeviceSetting("低电量提醒阈值",threshold,EnabledLow?$"全局 {LowLimit}%":"全局通知已关闭"),
            DeviceSetting("单设备静音",silence,!muted?"接收已启用的提醒":mute<0?"已永久静音":$"静音至 {DateTimeOffset.FromUnixTimeSeconds(mute).LocalDateTime:MM/dd HH:mm}"),
            DeviceSetting("适配验证",DeviceActions(DeviceButton("复制摘要",()=>CopyDevice(i,false)),DeviceButton("生成反馈",()=>CopyDevice(i,true))),
                Live[i].Provider+" · "+(Code(i)>0 ? "已取得读数，准确度待实机核对。":"设备已枚举，暂无可靠电量。"))));
    }
}
