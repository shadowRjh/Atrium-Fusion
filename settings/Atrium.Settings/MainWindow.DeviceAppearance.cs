using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.UI;
using Windows.Storage;
using Windows.System;
using IOPath=System.IO.Path;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private static readonly uint[] DeviceColors=[0x087c61,0x215ed8,0x006abc,0xa84c19,0x107374];
    private static readonly uint[] NightDeviceColors=[0x5be3b4,0x93bcff,0x65c5ff,0xffb17b,0x66dad9];
    private static readonly string[] DeviceThemes=["石墨","海蓝","原生","琥珀","青雾"];
    private static SolidColorBrush InkRgb(uint rgb) => new(Color.FromArgb(255,(byte)(rgb>>16),(byte)(rgb>>8),(byte)rgb));
    private Border? _visualStage;
    private int _visualBackdrop=1;
    private static Grid HubColumns(int columns,params FrameworkElement[] children)
    {
        var grid=new Grid { RowSpacing=10, ColumnSpacing=10 };
        for(int c=0;c<columns;c++) grid.ColumnDefinitions.Add(new ColumnDefinition());
        for(int i=0;i<children.Length;i++)
        {
            if(i%columns==0) grid.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
            Grid.SetRow(children[i],i/columns);
            Grid.SetColumn(children[i],i%columns);
            grid.Children.Add(children[i]);
        }
        return grid;
    }
    private static Button VisualButton(UIElement content,bool selected,Action click)
    {
        var b=DeviceButton("",click);
        b.Content=content;
        b.HorizontalAlignment=HorizontalAlignment.Stretch;
        b.HorizontalContentAlignment=HorizontalAlignment.Stretch;
        b.Padding=new Thickness(12);
        b.Background=Tokens.Brush("CardBrush");
        b.BorderBrush=Tokens.Brush(selected?"AccentBrush":"CardStrokeBrush");
        b.BorderThickness=new Thickness(selected?2:1);
        return b;
    }
    private void AppearanceSection()
    {
        var pane=_devicePane.Children;
        pane.Add(DeviceText("主面板配色",16,true));
        pane.Add(HubColumns(5,DeviceThemes.Select((label,i)=>{
            var chip=new StackPanel {Spacing=8};
            uint[] backgrounds=[0xedeeee,0xeaf1fc,0xededed,0xf7eee1,0xe5f3f4];
            chip.Children.Add(new Border{Height=32,CornerRadius=new CornerRadius(9),Background=InkRgb(backgrounds[i]),
                Child=new Border{Width=48,CornerRadius=new CornerRadius(0,9,9,0),HorizontalAlignment=HorizontalAlignment.Right,Background=InkRgb(DeviceColors[i])}});
            chip.Children.Add(DeviceText(label,14,true));
            return VisualButton(chip,Opt("theme",0)==i,()=>ChangeDevice(("theme",i)));
        }).ToArray()));
        _visualStage=HubCard(new Grid());
        var preferences=SettingsGroup(
            DeviceSetting("明暗模式",Choices("mode",["跟随系统","浅色","深色"])),
            DeviceSetting("主面板布局",Choices("layout",["环形","电量条","网格"],2)),
            DeviceSetting("字体大小",DeviceSegments(["标准","偏大"],Opt("large",false)?1:0,i=>ChangeDevice(("large",i==1)))),
            FlagRow("减弱动画效果","reduce","减少音频与外设面板的过渡动画。"));
        pane.Add(DeviceLine(DeviceText("音频与外设",16,true),DeviceNote("实时预览   ·   Ctrl + Alt + S 打开主面板")));
        var container=new Grid {ColumnSpacing=14,RowSpacing=14};
        container.ColumnDefinitions.Add(new ColumnDefinition());
        container.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
        container.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
        container.RowDefinitions.Add(new RowDefinition{Height=GridLength.Auto});
        preferences.VerticalAlignment=VerticalAlignment.Top;
        container.Children.Add(preferences);
        container.Children.Add(_visualStage);
        container.SizeChanged+=(_,e)=>{
            bool narrow=e.NewSize.Width<760;
            Grid.SetColumn(_visualStage,narrow?0:1);
            Grid.SetRow(_visualStage,narrow?1:0);
        };
        pane.Add(container);
        UpdateVisualPreview();
    }
    private IEnumerable<int> PanelDevices()
    {
        var shown=_order.Where(i=>Opt("visible"+i,true));
        return _urgent ? shown.OrderBy(i=>Code(i)==0?200:PeripheralSample.Percent(Code(i))) : shown;
    }
    private void UpdateVisualPreview()
    {
        if(_visualStage==null)return;
        var ink=InkRgb(DeviceColors[Math.Clamp(Opt("theme",0),0,4)]);
        if(_section==2){PositionPreview(ink);return;}
        if(_section!=1)return;
        bool dark=Opt("mode",0) switch {1=>false,2=>true,_=>RootGrid.ActualTheme==ElementTheme.Dark};
        if(dark)ink=InkRgb(NightDeviceColors[Math.Clamp(Opt("theme",0),0,4)]);
        _visualStage.RequestedTheme=dark?ElementTheme.Dark:ElementTheme.Light;
        _visualStage.Background=InkRgb(dark?0x191d23u:0xf2f5f7u);
        _visualStage.Width=334;
        _visualStage.VerticalAlignment=VerticalAlignment.Top;
        _visualStage.HorizontalAlignment=HorizontalAlignment.Center;
        int layout=Opt("layout",2);
        var stack=new StackPanel{Spacing=10};
        var title=DeviceText("音频与外设",16,true);
        title.Foreground=InkRgb(dark?0xf9fafcu:0x1b1e25u);
        stack.Children.Add(title);
        var cards=PanelDevices().Select(i=>{
            var level=PeripheralSample.Percent(Code(i));
            var swatch=level<0?BatteryInk(-1):level<=Limit(i)?InkRgb(dark?0xff996bu:0xc74b21u):ink;
            var icon=new FontIcon {Glyph=PeripheralArchive.Glyphs[i],FontSize=layout==1?15:13,Foreground=swatch};
            var mark=new Grid{Width=32,Height=32,VerticalAlignment=VerticalAlignment.Center};
            if(layout!=1)mark.Children.Add(BatteryRing(Code(i),32,swatch,false));
            mark.Children.Add(icon);
            string[] shortNames=["G502 X","NUT75","Alpha Pro","BIGBIG WON"];
            var label=DeviceText(Opt("name"+i,"").Trim() is {Length:>0} alias?alias:shortNames[i],Opt("large",false)?14:12,true);
            label.Foreground=title.Foreground;
            var text=DeviceText(level<0?"暂无读数":level+"%"+((Code(i)&128)!=0?" 充电中":""),12,true);
            text.Foreground=swatch;
            var content=new StackPanel{Spacing=2,VerticalAlignment=VerticalAlignment.Center};
            if(layout==2){content.Children.Add(label);content.Children.Add(text);}
            else content.Children.Add(DeviceLine(label,text));
            if(i==0 && layout!=2 && !Opt("quickDpi",true) && _battery is {MouseDpi:>0}){var dpi=DeviceText(_battery.MouseDpi+" DPI",11);dpi.Foreground=swatch;content.Children.Add(dpi);}
            if(layout==1 && level>=0) {
                var track=new Grid {Height=4};
                var rail=new Line {Y1=2,Y2=2,Stroke=swatch,StrokeThickness=3,Opacity=.14};
                var charge=new Line {Y1=2,Y2=2,Stroke=swatch,StrokeThickness=3};
                track.Children.Add(rail);
                track.Children.Add(charge);
                track.SizeChanged+=(_,e)=>{
                    double step=e.NewSize.Width/24;
                    if(step<=3){rail.X2=charge.X2=0;return;}
                    rail.X2=step*24;
                    charge.X2=step*Math.Ceiling(level*.24);
                    rail.StrokeDashArray=new DoubleCollection{step/3-1,1};
                    charge.StrokeDashArray=new DoubleCollection{step/3-1,1};
                };
                content.Children.Add(track);
            }
            var line=new Grid {ColumnSpacing=6};
            line.ColumnDefinitions.Add(new ColumnDefinition {Width=GridLength.Auto});
            line.ColumnDefinitions.Add(new ColumnDefinition());
            Grid.SetColumn(content,1);
            line.Children.Add(mark);
            line.Children.Add(content);
            return new Border{Padding=new Thickness(6),CornerRadius=new CornerRadius(12),Background=InkRgb(dark?0x33353bu:0xffffffu),Child=line};
        }).ToArray();
        if(cards.Length!=0) stack.Children.Add(HubColumns(layout==2?2:1,cards));
        else stack.Children.Add(DeviceNote("所有设备已隐藏"));
        if(!Opt("batteryOnly",false)){
            if(Opt("quickDpi",true) && Opt("visible0",true)){
                var stages=DpiValues();
                stack.Children.Add(HubColumns(stages.Length,stages.Select(v=>{
                    var t=DeviceText(v.ToString(),12,true);
                    t.HorizontalAlignment=HorizontalAlignment.Center;
                    t.Foreground=ActualDpi==v?InkRgb(dark?0x122431u:0xffffffu):title.Foreground;
                    return new Border{Child=t,CornerRadius=new CornerRadius(8),Padding=new Thickness(0,5,0,5),Background=v==ActualDpi?ink:null};
                }).ToArray()));
            }
            var audio=DeviceText("播放设备       麦克风       混音器",13,true);
            audio.Foreground=ink;
            audio.HorizontalAlignment=HorizontalAlignment.Center;
            stack.Children.Add(audio);
        }
        _visualStage.Child=stack;
    }
    private void PositionPreview(SolidColorBrush ink)
    {
        if(_visualStage==null)return;
        var stage=new Grid {Height=114};
        var backdrop=new uint[]{0x252931,0xe7eff9,0x2f527e,0x736699}[_visualBackdrop];
        _visualStage.Background=InkRgb(backdrop);
        var bar=new Grid {Height=32,VerticalAlignment=VerticalAlignment.Bottom,Background=InkRgb(_visualBackdrop==1?0xffffffu:0x1c2028u),CornerRadius=new CornerRadius(10),Padding=new Thickness(10,0,10,0)};
        if(_visualBackdrop==3){
            stage.Children.Add(HubColumns(8,Enumerable.Range(0,8).Select(i=>new Border { Background=InkRgb(i%2==0?0x758acau:0xbb869au),CornerRadius=new CornerRadius(9)}).ToArray()));
            bar.Opacity=.8;
        }
        var area=DeviceActions();
        area.HorizontalAlignment=HorizontalAlignment.Right;
        var candidates=_order.Where(i=>Opt("group"+i,0)==0 && Code(i)>0).OrderBy(i=>PeripheralSample.Percent(Code(i))).ToArray();
        int pin=Opt("pin",-1);
        int first=Opt("rule",1) switch{3=>0,4=>2,5=>1,_=>-1};
        int i=pin>=0 && pin<4?pin:candidates.Contains(first)?first:candidates.FirstOrDefault();
        if(Opt("tray",false)){
            int style=Opt("trayStyle",0);
            string value=Code(i)>0?PeripheralSample.Percent(Code(i)).ToString():"—";
            var n=DeviceText(value,12,true);
            n.Foreground=style<2?InkRgb(0xffffff):ink;
            n.HorizontalAlignment=HorizontalAlignment.Center;
            var badge=DeviceActions();
            if(style>=3) badge.Children.Add(new FontIcon{Glyph=PeripheralArchive.Glyphs[i],FontSize=15,Foreground=ink});
            if(style<4) badge.Children.Add(n);
            badge.HorizontalAlignment=HorizontalAlignment.Center;
            area.Children.Add(new Border {Child=badge,Height=24,MinWidth=24,Background=style<2?ink:null,CornerRadius=new CornerRadius(style==0?12:6)});
        }
        var time=DeviceText(DateTime.Now.ToString("HH:mm"),13,true);
        time.Foreground=InkRgb(_visualBackdrop==1?0x263040u:0xffffffu);
        area.Children.Add(time);
        bar.Children.Add(area);
        stage.Children.Add(bar);
        if(!Opt("widget",false) && !Opt("task",false) && !Opt("tray",false)){
            var hint=DeviceText("开启上方任一显示位置即可预览",13);
            hint.Foreground=InkRgb(_visualBackdrop==1?0x42566eu:0xffffffu);
            hint.HorizontalAlignment=HorizontalAlignment.Center;
            hint.Margin=new Thickness(0,0,0,32);
            stage.Children.Add(hint);
        }
        if(Opt("widget",false))stage.Children.Add(new Border{Background=InkRgb(0x212b3e),HorizontalAlignment=HorizontalAlignment.Left,VerticalAlignment=VerticalAlignment.Top,CornerRadius=new CornerRadius(12),Padding=new Thickness(12),Child=SkinMark(Opt("skin",0))});
        if(Opt("task",false)){
            int edge=Opt("edge",0);
            var level=DeviceText(string.Join("    ",PanelDevices().Select(k=>PeripheralArchive.Kinds[k]+(Code(k)>0?PeripheralSample.Percent(Code(k))+"%":" —"))),12,true);
            level.Foreground=InkRgb(0xffffff);
            stage.Children.Add(new Border{Child=level,HorizontalAlignment=edge==2?HorizontalAlignment.Left:edge==3?HorizontalAlignment.Right:HorizontalAlignment.Center,
                VerticalAlignment=edge==0?VerticalAlignment.Bottom:edge==1?VerticalAlignment.Top:VerticalAlignment.Center,Background=InkRgb(0x223047),CornerRadius=new CornerRadius(10),Padding=new Thickness(12,6,12,6)});
        }
        _visualStage.Child=stage;
    }
    private void DisplaySection()
    {
        var pane=_devicePane.Children;
        pane.Add(HubColumns(3,HubCard(FlagRow("托盘图标","tray","通知区电量"),12),HubCard(FlagRow("桌面小组件","widget","可拖动卡片"),12),HubCard(FlagRow("任务栏电量","task","屏幕边缘浮条"),12)));
        _visualStage=HubCard(new Grid());
        pane.Add(_visualStage);
        pane.Add(DeviceSetting("预览背景",DeviceSegments(["深色","浅色","彩色主题栏","透明花纹"],_visualBackdrop,i=>{_visualBackdrop=i;UpdateVisualPreview();})));
        UpdateVisualPreview();
        int pin=Opt("pin",-1);
        pane.Add(SettingsGroup(
            DeviceSetting("任务栏电量位置",Choices("edge",["底部","顶部","左侧","右侧"]),"显示在主屏幕工作区边缘。"),
            DeviceSetting("托盘图标样式",Choices("trayStyle",["圆形数字","圆角白字","纯数字","设备+数字","设备图标"])),
            DeviceSetting("主托盘显示规则",DeviceSegments(["当前使用","最低电量","自动","鼠标优先","耳机优先","键盘优先"],pin>=0?-1:Opt("rule",1),i=>ChangeDevice(("pin",-1),("rule",i))),
                pin is >=0 and <4?"已固定 "+Alias(pin)+"，选择规则可解除。":"自动模式优先显示低电量设备。"),
            DeviceSetting("常驻桌面卡片",DeviceButton("选择皮肤",()=>GoDeviceTab(3)))));
        int count=Math.Clamp(Opt("groupCount",1),1,4);
        var add=DeviceButton("添加托盘图标",()=>ChangeDevice(("groupCount",count+1),("tray",true)));
        add.IsEnabled=count<4;
        pane.Add(DeviceLine(DeviceText($"托盘分组   {count} / 4",16,true),add));
        string[] names=Enumerable.Range(0,count).Select(i=>Opt("groupName"+i,"") is { Length:>0 } label ? label : "托盘图标 "+(i+1)).ToArray();
        var items=new List<UIElement>();
        for(int n=0;n<count;n++){
            int index=n;
            var field=DeviceField(Opt("groupName"+index,""),"托盘图标 "+(index+1),12,v=>ChangeDevice(("groupName"+index,v)));
            var buttons=DeviceActions(field);
            if(index>0)buttons.Children.Add(DeviceButton("删除",()=>RemoveDeviceGroup(index,count)));
            items.Add(DeviceSetting(index==0?"主托盘":"附加托盘 "+index,buttons,index==0?"包含未分组的设备，空组不显示图标。":""));
        }
        foreach(int i in _order){
            var box=DeviceSelect(names,Math.Clamp(Opt("group"+i,0),0,count-1),n=>ChangeDevice(("group"+i,n)));
            box.IsEnabled=i!=pin;
            items.Add(DeviceSetting(Alias(i),box,i==pin?"已固定到主托盘":""));
        }
        pane.Add(SettingsGroup(items.ToArray()));
    }
    private void RemoveDeviceGroup(int index,int count)
    {
        var changes=new List<(string, System.Text.Json.Nodes.JsonNode?)>{("groupCount",count-1)};
        for(int i=index;i<count;i++)changes.Add(("groupName"+i,i+1<count?Opt("groupName"+(i+1),""):""));
        for(int i=0;i<4;i++){
            int group=Opt("group"+i,0);
            if(group>=index)changes.Add(("group"+i,group==index?0:group-1));
        }
        ChangeDevice(changes.ToArray());
    }
    private static readonly string[] SkinNames=["液态玻璃便当盒","晨雾浅色玻璃卡","点阵工业仪表卡","博朗 / TE 机架仪","战术遥测 HUD","杂志排版海报","全能遥测坞","TWS 声学舱","极简全透明浮标","霓虹玻璃圆环 HUD","竖向透明电量条","双列透明药丸网格","曜石极窄条"];
    private static readonly string[] SkinNotes=["双列卡片 · 环形仪表","浅色列表 · 线性电量","点阵分段 · 黑白","暖灰仪表 · 指针读数","青色分段 · 瞄准标记","透明底板 · 大字号","横向电量条 · 鼠标 DPI","耳机与外设 · 环形读数","透明底板 · 设备与数字","发光环形仪表","竖向排列 · 线性电量","独立圆角卡片","横向窄条 · 鼠标 DPI"];
    private static Border SkinMark(int skin)
    {
        int k=Math.Clamp(skin,0,12);
        uint[] bg=[0x1c2639,0xeff6ff,0x0d0f12,0xeeeae1,0x071928,0x736b77,0x1a2537,0x101527,0x33405a,0x101425,0x122139,0x292e39,0x161722];
        uint[] colors=[0x43dca6,0x176cde,0xe7f5ff,0xe87524,0x00d9ff,0xffd5a0,0x6cb8ff,0xb191ff,0x64ecba,0x24c5ff,0x55dba7,0x7ed5ff,0xaca9ff];
        var accent=InkRgb(colors[k]);
        var canvas=new Canvas {Width=94,Height=48};
        void Place(FrameworkElement e,double x,double y){Canvas.SetLeft(e,x);Canvas.SetTop(e,y);canvas.Children.Add(e);}
        for(int i=0;i<3;i++){
            int p=new[]{78,55,92}[i];
            if(k is 1 or 2 or 4 or 6){
                int n=k==2?12:k==4?10:1;
                for(int j=0;j<n;j++)Place(new Border{Width=n==1?p*.86:84d/n-2,Height=4,CornerRadius=new CornerRadius(2),Background=accent,Opacity=j*100/n<p?1:.22},4+j*86d/n,i*15+8);
            }else if(k==10) Place(new Border {Width=10,Height=p*.42,Background=accent,CornerRadius=new CornerRadius(5)},i*30+12,46-p*.42);
            else if(k is 5 or 8 or 12){
                var number=DeviceText(p+"%",k==5?13:10,true);
                number.Foreground=InkRgb(0xffffff);
                Place(number,i*31+2,13);
                if(k!=8)Place(new Border{Width=p*.3,Height=2,Background=accent},i*31+2,33);
            }else if(k is 0 or 11){
                Place(new Border{Width=42,Height=19,Background=InkRgb(0x404d66),CornerRadius=new CornerRadius(k==11?10:4)},i%2*47,2+i/2*24);
                Place(new Border{Width=p*.37,Height=3,Background=accent},i%2*47+4,10+i/2*24);
            }else {
                var ring=BatteryRing(p+1,k==7?30:25,accent,false);
                Place(ring,3+i*31,10);
                if(k==3) Place(new Line{X1=0,Y1=0,X2=6,Y2=-6,Stroke=InkRgb(0x323235),StrokeThickness=2},15+i*31,22);
            }
        }
        return new Border{Background=InkRgb(bg[k]),CornerRadius=new CornerRadius(10),Padding=new Thickness(7),Child=canvas};
    }
    private string SkinDirectory => IOPath.Combine(CoreClient.DataDirectory,"PeripheralSkins");
    private async Task OpenSkinFolder()
    {
        try{
            Directory.CreateDirectory(SkinDirectory);
            if(!await Launcher.LaunchFolderAsync(await StorageFolder.GetFolderFromPathAsync(SkinDirectory)))DeviceMessage("无法打开皮肤目录。");
        }catch(Exception){DeviceMessage("无法打开皮肤目录。");}
    }
    private void WidgetSection()
    {
        var pane=_devicePane.Children;
        pane.Add(SettingsGroup(FlagRow("显示桌面小组件","widget","开启后显示选中的皮肤，可直接拖动。"),
            DeviceSetting("随 Atrium 启动",DeviceToggle(Opt("stay",false),v=>ChangeDevice(("stay",v),("widget",v||Opt("widget",false)))),"关闭后本次仍可临时显示。")));
        int selected=Opt("skin",0);
        Button Skin(int i)
        {
            var title=DeviceText(SkinNames[i],14,true);
            if(selected==i) title.Foreground=Tokens.Brush("AccentBrush");
            var info=new StackPanel{Spacing=4,VerticalAlignment=VerticalAlignment.Center};
            info.Children.Add(title);
            info.Children.Add(DeviceNote(SkinNotes[i]));
            var box=new Grid{ColumnSpacing=12};
            box.ColumnDefinitions.Add(new ColumnDefinition{Width=GridLength.Auto});
            box.ColumnDefinitions.Add(new ColumnDefinition());
            box.Children.Add(SkinMark(i));
            Grid.SetColumn(info,1);
            box.Children.Add(info);
            return VisualButton(box,selected==i,()=>ChangeDevice(("skin",i)));
        }
        pane.Add(DeviceText("常驻桌面卡片    8 套",16,true));
        pane.Add(HubColumns(2,Enumerable.Range(0,8).Select(Skin).ToArray()));
        pane.Add(DeviceText("经典紧凑皮肤    5 套",16,true));
        pane.Add(HubColumns(2,Enumerable.Range(8,5).Select(Skin).ToArray()));
        pane.Add(SettingsGroup(
            FlagRow("锁定位置","locked","鼠标点击穿透。按住 Ctrl + 左 Alt 可临时拖动。"),
            FlagRow("总在最前","topmost"),FlagRow("贴边吸附","snap","靠近屏幕边缘时自动吸附。",true),
            FlagRow("全屏时隐藏","hideFull","同时隐藏任务栏电量浮条。",true),
            DeviceSetting("整体不透明度",Amounts("opacity",[60,75,90,100],100))));
        string[] files=[];
        try{
            if(Directory.Exists(SkinDirectory))files=Directory.EnumerateFiles(SkinDirectory,"*.json").Select(f=>IOPath.GetFileName(f)).Where(f=>f.Length<=100 && f.EndsWith(".json",StringComparison.Ordinal)).Take(100).ToArray();
        }catch(Exception ex)when(ex is IOException or UnauthorizedAccessException){DeviceMessage("无法读取自定义皮肤目录。");}
        var folder=DeviceSetting("自定义皮肤目录",DeviceActions(DeviceButton("打开目录",()=>_=OpenSkinFolder()),DeviceButton("刷新",RenderSection)),
            "选择 Atrium JSON 配色文件后，修改会自动生效。无效文件回退到默认皮肤。");
        if(files.Length==0)pane.Add(SettingsGroup(folder));
        else pane.Add(SettingsGroup(folder,DeviceSetting("自定义皮肤",DeviceSelect(files,selected==13?Array.IndexOf(files,Opt("custom","")):-1,i=>ChangeDevice(("skin",13),("custom",files[i]))))));
    }
}
