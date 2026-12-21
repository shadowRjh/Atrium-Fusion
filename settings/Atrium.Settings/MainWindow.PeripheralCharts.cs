using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private static SolidColorBrush BatteryInk(int percent) => new(percent switch
    {
        < 0 => Color.FromArgb(255,138,144,154),
        <= 10 => Color.FromArgb(255,233,72,62),
        <= 20 => Color.FromArgb(255,223,136,20),
        _ => Color.FromArgb(255,22,165,104),
    });

    private SolidColorBrush GaugeInk(int index, int percent)
    {
        if (percent < 0) return BatteryInk(-1);
        bool dark = RootGrid.ActualTheme == ElementTheme.Dark;
        if (percent <= Limit(index)) return InkRgb(dark ? 0xff996bu : 0xc74b21u);
        return InkRgb((dark ? NightDeviceColors : DeviceColors)[Math.Clamp(Opt("theme",0),0,4)]);
    }

    private static Grid BatteryRing(int code, double size, SolidColorBrush? accent = null, bool number = true)
    {
        var ring = new Grid { Width = size, Height = size, HorizontalAlignment = HorizontalAlignment.Center };
        int p = PeripheralSample.Percent(code);
        var ink = accent ?? BatteryInk(p);
        double stroke = size * .066, center = size / 2, radius = center - stroke/2;
        // Each layer is a single dashed arc. Avoid a control per tick and keep the
        // numeric reading exact when the final segment is only partially filled.
        void DrawArc(double percent, Brush brush, double opacity)
        {
            const double start = Math.PI / 30;
            var end = start + Math.Tau * Math.Min(percent,99.999) / 100;
            Point At(double a) => new(center + radius * Math.Sin(a), center - radius * Math.Cos(a));
            var path = new PathFigure { StartPoint=At(start), IsClosed=false, IsFilled=false };
            path.Segments.Add(new ArcSegment
            {
                Point=At(end), Size=new Size(radius,radius),
                IsLargeArc=percent>50, SweepDirection=SweepDirection.Clockwise
            });
            double pitch = Math.Tau * radius / (12 * stroke);
            ring.Children.Add(new Microsoft.UI.Xaml.Shapes.Path
            {
                Width=size, Height=size, Data=new PathGeometry { Figures={path} },
                Stroke=brush, StrokeThickness=stroke, Opacity=opacity,
                StrokeDashArray=new DoubleCollection { .60*pitch, .40*pitch },
                StrokeDashCap=PenLineCap.Round, StrokeStartLineCap=PenLineCap.Round,
                StrokeEndLineCap=PenLineCap.Round
            });
        }
        DrawArc(100, ink, .15);
        if(p>0)DrawArc(p, ink, 1);
        if(!number)return ring;
        var value = DeviceText(p < 0 ? "—" : $"{p}%", size * (p == 100 ? 0.218 : 0.25), true);
        value.HorizontalAlignment = HorizontalAlignment.Center;
        value.Foreground = ink;
        ring.Children.Add(value);
        return ring;
    }

    private FrameworkElement BatteryPlot(int index, bool mini)
    {
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        long span = _week ? 7 * 86400 : 86400;
        var data = _archive.Lines[index].Where(p => p.Time >= now-span && p.Time <= now).ToArray();
        if (data.Length == 0)
        {
            var label = DeviceText(mini ? "暂无趋势" : "此时段暂无电量记录",12,false,true);
            label.Height = mini ? 34 : 124;
            label.TextAlignment = TextAlignment.Center;
            label.VerticalAlignment = VerticalAlignment.Center;
            return label;
        }
        var canvas = new Canvas { Height = mini ? 34 : 124 };
        canvas.SizeChanged += (_,e) =>
        {
            double w = e.NewSize.Width - 6, h = e.NewSize.Height - 12;
            canvas.Children.Clear();
            if (w <= 5) return;
            int low = mini ? Math.Max(0,data.Min(p=>p.Percent)-6) : 0;
            int high = mini ? Math.Min(100,data.Max(p=>p.Percent)+6) : 100;
            if (!mini)
            {
                foreach (double y in new[] {6d,6+h/2,6+h})
                    canvas.Children.Add(new Line { X1=3, X2=w+3, Y1=y, Y2=y, Stroke=Tokens.Brush("SeparatorBrush"), StrokeThickness=1 });
            }
            if(!mini){
                int mark=Limit(index);
                double thresholdY=6+h*(100-mark)/100;
                canvas.Children.Add(new Line { X1=3,X2=w+3,Y1=thresholdY,Y2=thresholdY,Stroke=BatteryInk(5),StrokeDashArray=new DoubleCollection { 3,3 },Opacity=.72,StrokeThickness=1 });
                var caption=DeviceText(mark+"%",11);
                caption.Foreground=BatteryInk(5);
                Canvas.SetLeft(caption,w-25);Canvas.SetTop(caption,thresholdY-17);
                canvas.Children.Add(caption);
            }
            var ink = GaugeInk(index,data[^1].Percent);
            var line = new PointCollection();
            void Finish()
            {
                if (line.Count < 1) return;
                if (line.Count == 1)
                {
                    var dot = new Ellipse { Width = 4, Height = 4, Fill = ink };
                    Canvas.SetLeft(dot,line[0].X-2);
                    Canvas.SetTop(dot,line[0].Y-2);
                    canvas.Children.Add(dot);
                    return;
                }
                var fill=new PointCollection { new Point(line[0].X,h+6) };
                foreach(var point in line)fill.Add(point);
                fill.Add(new Point(line[line.Count-1].X,h+6));
                canvas.Children.Add(new Polygon { Points=fill,Fill=ink,Opacity=.09 });
                canvas.Children.Add(new Polyline { Points = line, Stroke = ink, StrokeThickness = mini ? 1.6 : 2.2, StrokeLineJoin = PenLineJoin.Round });
            }
            long last = 0;
            Point at = default;
            int previousPercent = -1;
            foreach (var p in data)
            {
                if (p.Break || p.Time - last > 3600)
                {
                    Finish();
                    line = new PointCollection();
                    previousPercent = -1;
                }
                at = new Point(3 + w*(p.Time-now+span)/span, 6+h*(high-p.Percent)/(high-low));
                if (line.Count >= 2 && previousPercent == p.Percent && Math.Abs(line[line.Count-2].Y - at.Y) < 0.001)
                    line[line.Count-1] = at;
                else line.Add(at);
                previousPercent = p.Percent;
                last = p.Time;
            }
            Finish();
            var head = new Ellipse { Width = 6, Height = 6, Fill = ink };
            Canvas.SetLeft(head,at.X-3); Canvas.SetTop(head,at.Y-3);
            canvas.Children.Add(head);
        };
        AutomationProperties.SetName(canvas, $"最低 {data.Min(p=>p.Percent)}%，最高 {data.Max(p=>p.Percent)}%，末次记录 {data[^1].Percent}%");
        return canvas;
    }

    private StackPanel DeviceName(int index)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 7, HorizontalAlignment = HorizontalAlignment.Center };
        row.Children.Add(new FontIcon { Glyph = PeripheralArchive.Glyphs[index], FontSize = 15,
            Foreground = GaugeInk(index,PeripheralSample.Percent(Code(index))) });
        row.Children.Add(DeviceText(Alias(index),14,true));
        return row;
    }

    private string DeviceConnection(int i) => Code(i) == 0 ? "未连接或暂时无读数" :
        (Code(i) & 128) != 0 ? "USB / 2.4G  ·  充电中" : "USB / 2.4G  ·  已连接";

    private string BatteryHint(int i)
    {
        var samples = _archive.Lines[i];
        if (Code(i) == 0 && samples.Count > 0)
            return $"上次 {DateTimeOffset.FromUnixTimeSeconds(samples[^1].Time).LocalDateTime:MM/dd HH:mm}   ·   {samples[^1].Percent}%";
        string dpi = i == 0 && _battery is { MouseDpi: > 0 } ? $"   ·   {_battery.MouseDpi} DPI" : "";
        return _archive.Estimate(i, Code(i), Opt("continuous", false)) + dpi;
    }

    private Button DeviceCard(int i, bool row)
    {
        var panel = new StackPanel { Spacing = 6, HorizontalAlignment = HorizontalAlignment.Stretch };
        if (row)
        {
            var label = DeviceText(Alias(i),13,true);
            var type = DeviceText(PeripheralArchive.Kinds[i],12,false,true);
            var level = DeviceText(Code(i) > 0 ? $"{PeripheralSample.Percent(Code(i))}%" : "—",15,true);
            level.Foreground = GaugeInk(i,PeripheralSample.Percent(Code(i)));
            panel.Children.Add(DeviceLine(label, level));
            panel.Children.Add(type);
        }
        else
        {
            panel.Children.Add(BatteryRing(Code(i),82,GaugeInk(i,PeripheralSample.Percent(Code(i)))));
            var title = new Viewbox { Stretch = Stretch.Uniform, StretchDirection = StretchDirection.DownOnly, Height = 24, Child = DeviceName(i) };
            panel.Children.Add(title);
            var connected = DeviceText(DeviceConnection(i),13,false,true);
            connected.TextAlignment = TextAlignment.Center;
            var estimate = DeviceText(BatteryHint(i),12,false,true);
            estimate.TextAlignment = TextAlignment.Center;
            panel.Children.Add(connected);
            panel.Children.Add(estimate);
            panel.Children.Add(BatteryPlot(i,true));
        }
        var button = new Button
        {
            Content = panel, Padding = new Thickness(row ? 12 : 15, row ? 10 : 16, row ? 12 : 15, row ? 10 : 12),
            HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
            Background = Tokens.Brush("CardBrush"), CornerRadius = new CornerRadius(18),
            BorderThickness = new Thickness(i == _chosen ? 1.6 : 1), BorderBrush = Tokens.Brush(i == _chosen ? "AccentBrush" : "CardStrokeBrush"),
        };
        AutomationProperties.SetName(button, $"{Alias(i)}，{DeviceConnection(i)}" +
            (Code(i)>0 ? $"，电量 {PeripheralSample.Percent(Code(i))}%" : ""));
        button.ContextFlyout=DeviceMenu(i);
        button.Click += (_,_) => { if (_chosen != i) { _chosen = i; DrawPeripherals(); } };
        return button;
    }

    private Border DeviceDetails(int i)
    {
        var details = new StackPanel { Spacing = 12 };
        var name = new StackPanel { Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
        name.Children.Add(DeviceText(Alias(i),18,true));
        name.Children.Add(DeviceText($"{PeripheralArchive.Kinds[i]}   ·   {DeviceConnection(i)}",13,false,true));
        name.Children.Add(DeviceText(BatteryHint(i),13,false,true));
        var header = new Grid { ColumnSpacing=16 };
        header.ColumnDefinitions.Add(new ColumnDefinition { Width=GridLength.Auto });
        header.ColumnDefinitions.Add(new ColumnDefinition());
        Grid.SetColumn(name,1);
        header.Children.Add(BatteryRing(Code(i),68,GaugeInk(i,PeripheralSample.Percent(Code(i)))));
        header.Children.Add(name);
        var actions=DeviceActions();
        if(i==0)actions.Children.Add(DeviceButton("DPI 档位",()=>_dpiBox?.StartBringIntoView(
            new BringIntoViewOptions {VerticalAlignmentRatio=0.1,AnimationDesired=!Opt("reduce",false)})));
        var more=DeviceButton("···",()=>{});
        more.Flyout=DeviceMenu(i);
        AutomationProperties.SetName(more,"设备操作");
        actions.Children.Add(more);
        details.Children.Add(DeviceLine(header,actions));
        var periods = DeviceChoice("peripheralRange", "24 小时", "7 天", _week, value => { _week = value; DeviceViewChanged(); });
        details.Children.Add(DeviceLine(DeviceText("电量趋势",15,true), periods));
        var chart = new Grid { ColumnSpacing = 8 };
        chart.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        chart.ColumnDefinitions.Add(new ColumnDefinition());
        var y = new Grid { Width = 36, Height = 124 };
        foreach (var (label,align) in new[] { ("100%",VerticalAlignment.Top),("50%",VerticalAlignment.Center),("0%",VerticalAlignment.Bottom) })
        {
            var tick = DeviceText(label,11,false,true);
            tick.VerticalAlignment = align;
            tick.HorizontalAlignment = HorizontalAlignment.Right;
            y.Children.Add(tick);
        }
        chart.Children.Add(y);
        var graph = BatteryPlot(i,false);
        Grid.SetColumn(graph,1);
        chart.Children.Add(graph);
        details.Children.Add(chart);
        var now = DateTime.Now;
        var ticks = new Grid { Margin = new Thickness(44,-7,0,0) };
        for (int n=0; n<8; n++) ticks.ColumnDefinitions.Add(new ColumnDefinition());
        for (int n=0; n<=4; n++)
        {
            var at = now.AddHours(-(_week ? 168 : 24) * (4-n)/4d);
            var tick = DeviceText(n == 4 ? "现在" : at.ToString(_week ? "MM/dd" : "HH:mm"),11,false,true);
            tick.HorizontalAlignment = n == 0 ? HorizontalAlignment.Left : n == 4 ? HorizontalAlignment.Right : HorizontalAlignment.Center;
            Grid.SetColumn(tick,Math.Clamp(2*n-1,0,7));
            if (n is > 0 and < 4) Grid.SetColumnSpan(tick,2);
            ticks.Children.Add(tick);
        }
        details.Children.Add(ticks);
        details.Children.Add(DeviceNote(_archive.Statistics(i)));
        return new Border { Background = Tokens.Brush("CardBrush"), CornerRadius = new CornerRadius(20), Padding = new Thickness(18),
            BorderBrush = Tokens.Brush("CardStrokeBrush"), BorderThickness = new Thickness(1), Child = details };
    }

    private void DrawPeripherals()
    {
        if (_deviceBody == null || _page != PeripheralPage || _section != 0) return;
        _deviceBody.Children.Clear();
        string[] topics=["设备","外观 主题 颜色 配色 字体 布局 环形 网格 动画 深色 浅色",
            "显示位置 系统托盘 图标 规则 分组 任务栏 浮条","桌面插件 小组件 皮肤 透明度 常驻 穿透 锁定 置顶 贴边",
            "提醒 告警 电量 阈值 声音 WAV 振动 震动 充电 充满 手柄","音频与数据 音量 混音器 扬声器 麦克风 耳机 快捷键 绑定 续航 保留 历史 路由 更新",
            "运行模式 轻量 兼容 电竞 游戏 永劫无间 自动 全屏 内存"];
        if(_deviceFilter.Length!=0){
            foreach(int tab in Enumerable.Range(1,topics.Length-1).Where(k=>topics[k].Contains(_deviceFilter,StringComparison.OrdinalIgnoreCase))){
                _deviceBody.Children.Add(DeviceButton("前往   "+topics[tab].Split(' ')[0]+"   ›",()=>{
                    if(_deviceSearch!=null)_deviceSearch.Text="";
                    GoDeviceTab(tab);
                }));
            }
        }
        int[] filtered = _order.Where(i => (i==0 && "DPI 鼠标灵敏度 自定义档位".Contains(_deviceFilter,StringComparison.OrdinalIgnoreCase)) || Alias(i).Contains(_deviceFilter,StringComparison.OrdinalIgnoreCase) || PeripheralArchive.Names[i].Contains(_deviceFilter,StringComparison.OrdinalIgnoreCase)
            || PeripheralArchive.Kinds[i].Contains(_deviceFilter,StringComparison.OrdinalIgnoreCase)).ToArray();
        var items = (_urgent ? filtered.OrderBy(i => Code(i) == 0 ? 200 : PeripheralSample.Percent(Code(i))) : filtered.AsEnumerable()).ToArray();
        if (!items.Contains(_chosen) && items.Length > 0) _chosen = items[0];
        DeviceEditor(items.Length==0?-1:_chosen);
        int index = Array.IndexOf(_order, _chosen);
        _moveUp.IsEnabled = !_urgent && items.Length > 0 && index > 0;
        _moveDown.IsEnabled = !_urgent && items.Length > 0 && index < _order.Length - 1;
        if (items.Length == 0)
        {
            if(_deviceBody.Children.Count==0)_deviceBody.Children.Add(DeviceText("没有匹配的设备或设置。",14,false,true));
            return;
        }
        if (_listView)
        {
            var split = new Grid { ColumnSpacing = 12 };
            split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(218) });
            split.ColumnDefinitions.Add(new ColumnDefinition());
            var list = new StackPanel { Spacing = 8 };
            foreach (int i in items.Where(i=>Code(i)!=0)) list.Children.Add(DeviceCard(i,true));
            int[] missing=items.Where(i=>Code(i)==0).ToArray();
            if(missing.Length>0){
                var restList=new StackPanel { Spacing=6 };
                foreach(int i in missing) restList.Children.Add(DeviceCard(i,true));
                list.Children.Add(new Expander { Header=$"暂无读数 ({missing.Length})",Content=restList,IsExpanded=missing.Contains(_chosen),HorizontalAlignment=HorizontalAlignment.Stretch,HorizontalContentAlignment=HorizontalAlignment.Stretch });
            }
            list.Children.Add(DeviceNote("右键设备可静音、固定托盘或复制摘要。"));
            split.Children.Add(list);
            var details = DeviceDetails(_chosen);
            Grid.SetColumn(details,1);
            split.Children.Add(details);
            _deviceBody.Children.Add(split);
            return;
        }
        long yesterday = DateTimeOffset.UtcNow.AddDays(-1).ToUnixTimeSeconds();
        int[] visible = items.Where(i => Code(i) != 0 || _archive.Lines[i].LastOrDefault().Time >= yesterday).ToArray();
        if (visible.Length == 0) visible = items;
        var cards = new Grid { ColumnSpacing = 12 };
        for (int k=0; k<visible.Length; ++k)
        {
            cards.ColumnDefinitions.Add(new ColumnDefinition());
            var card = DeviceCard(visible[k],false);
            Grid.SetColumn(card,k);
            cards.Children.Add(card);
        }
        _deviceBody.Children.Add(cards);
        int[] inactive = items.Except(visible).ToArray();
        if (inactive.Length > 0)
        {
            var rest = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
            rest.Children.Add(DeviceText("暂无读数",12,false,true));
            foreach (int k in inactive) rest.Children.Add(DeviceButton(PeripheralArchive.Names[k],() => { _chosen = k; DrawPeripherals(); }));
            _deviceBody.Children.Add(rest);
        }
        _deviceBody.Children.Add(DeviceDetails(_chosen));
    }
}
