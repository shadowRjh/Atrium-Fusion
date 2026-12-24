using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using FilePath = System.IO.Path;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private const int PeripheralPage = 18;
    private StackPanel _peripheralSide = null!, _devicePage = null!, _deviceBody = null!;
    private ToggleTile _pcTile = null!, _binTile = null!, _summonTile = null!;
    private SegmentTrack _dockDevices = null!, _sampleModel = null!;
    private TextBlock _sampleText = null!, _archiveText = null!;
    private Button _refreshDevices = null!, _moveUp = null!, _moveDown = null!;
    private DispatcherTimer? _peripheralTimer;
    private PeripheralSample? _battery;
    private PeripheralArchive _archive = new();
    private bool _deviceBusy, _archiveLoaded, _listView, _urgent, _week;
    private int _chosen;
    private int[] _order = [];
    private string _deviceFilter = "";
    private TextBox? _deviceSearch;
    private long _refreshDeadline;

    private static TextBlock DeviceText(string text, double size = 14, bool emph = false, bool secondary = false)
    {
        var t = new TextBlock
        {
            Text = text, FontSize = size, VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        if (emph) t.FontWeight = Microsoft.UI.Text.FontWeights.SemiBold;
        if (secondary) t.Opacity = 0.64;
        return t;
    }

    private static Button DeviceButton(string label, Action action)
    {
        var b = new Button { Content = label, CornerRadius = new CornerRadius(15), Padding = new Thickness(13, 5, 13, 6) };
        b.Click += (_, _) => action();
        return b;
    }

    private static Grid DeviceLine(FrameworkElement left, FrameworkElement right)
    {
        var grid = new Grid { ColumnSpacing = 10 };
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumn(right, 1);
        grid.Children.Add(left);
        grid.Children.Add(right);
        return grid;
    }

    private static SegmentTrack DeviceChoice(string key, string first, string second, bool selected, Action<bool> change)
    {
        var track = new SegmentTrack { VerticalAlignment = VerticalAlignment.Center };
        for (int i=0; i<2; i++)
        {
            bool value = i == 1;
            var b = new RadioButton
            {
                GroupName = key, IsChecked = value == selected, Content = value ? second : first,
                Style = (Style)Application.Current.Resources["SegmentStyle"],
            };
            b.Checked += (_,_) => change(value);
            track.Children.Add(b);
        }
        return track;
    }

    private StackPanel BuildPeripheralPage()
    {
        _pcTile = Toggle("此电脑", "在任务栏显示此电脑", "", (s,v) => s.ShowThisPc = v);
        _binTile = Toggle("回收站", "在任务栏显示回收站", "", (s,v) => s.ShowRecycleBin = v);
        _summonTile = Toggle("仅用 Alt + D 唤出", "仅用快捷键唤出任务栏", "热键被占用时仍可从屏幕边缘唤出。", (s,v) => s.SummonHotkeyOnly = v);
        DockContent.Children.Add(_pcTile);
        DockContent.Children.Add(_binTile);
        DockContent.Children.Add(_summonTile);

        _devicePage = new StackPanel { Spacing = 14, Visibility = Visibility.Collapsed };

        _dockDevices = Segments("peripheralDisplay", [("分开", "split"), ("合并", "one"), ("隐藏", "off")], mode =>
        {
            CurrentSettings.ShowPeripherals = mode != "off";
            CurrentSettings.CompactPeripherals = mode == "one";
        });

        _sampleModel = Segments("peripheralInterval", [("30 秒","30"),("1 分钟","60"),("5 分钟","300")],
            tag => CurrentSettings.PeripheralInterval = int.Parse(tag, System.Globalization.CultureInfo.InvariantCulture));
        _archiveText = DeviceText("", 12, false, true);
        _archiveText.TextWrapping = TextWrapping.Wrap;
        _archiveText.Margin = new Thickness(4, 8, 4, 8);
        _moveUp = DeviceButton("上移", () => MovePeripheral(-1));
        _moveDown = DeviceButton("下移", () => MovePeripheral(1));
        var positions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { _moveUp, _moveDown } };
        var note = DeviceText("日常模式下按 Ctrl + Alt + S 打开音频与外设。", 12, false, true);
        note.TextWrapping = TextWrapping.Wrap;
        note.Margin = new Thickness(4,8,4,8);
        _peripheralSide = Side("外设设置", Row("运行模式", DeviceButton("日常与电竞",()=>GoDeviceTab(6))),
            Row("Dock 图标", _dockDevices), Row("低电量提醒", DeviceButton("管理提醒",()=>GoDeviceTab(4))),
            Row("自动刷新", _sampleModel), Row("调整所选设备的顺序", positions), note, _archiveText);
        InspectorStack.Children.Add(_peripheralSide);
        return DeviceHub();
    }

    private void LoadPeripheralControls(bool redraw = true)
    {
        bool previous = _loading;
        _loading = true;
        var s = CurrentSettings;
        _pcTile.IsOn = s.ShowThisPc;
        _binTile.IsOn = s.ShowRecycleBin;
        _summonTile.IsOn = s.SummonHotkeyOnly;
        Check(_dockDevices, !s.ShowPeripherals ? "off" : s.CompactPeripherals ? "one" : "split");
        if (_deviceBody!=null) {
            LoadDeviceOrder();
            _editingDevice=-1;
            if(redraw && _page==PeripheralPage) RenderSection();
        }
        Check(_sampleModel, s.PeripheralInterval.ToString(System.Globalization.CultureInfo.InvariantCulture));
        _loading = previous;
    }

    private void SelectPeripheral(int slot)
    {
        if (slot is < 0 or >= 16) return;
        if (_section!=0) {
            if(_page!=PeripheralPage) SelectPage(PeripheralPage);
            GoDeviceTab(0);
        }
        if(_page==PeripheralPage) CenterScroll.ChangeView(null,0,null,true);
        _chosen = slot;
        _deviceFilter = "";
        if (_deviceSearch != null) _deviceSearch.Text = "";
        if (_page == PeripheralPage && _deviceBody != null) DrawPeripherals();
    }

    private void EnterPeripherals()
    {
        if (_peripheralTimer == null)
        {
            DeviceViewOptions(false);
            _savedDeviceUrgent = _urgent;
            LoadDeviceOrder();
            _sampleText = DeviceText("正在读取设备…", 14, false, true);
            _refreshDevices = DeviceButton("刷新电量", () => _ = PollPeripherals(true));
            _refreshDevices.Style = (Style)Application.Current.Resources["PrimaryButtonStyle"];
            _devicePage.Children.Add(DeviceLine(_sampleText, _refreshDevices));
            var controls = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
            controls.Children.Add(DeviceChoice("deviceView", "总览卡片", "分栏详情", _listView, v => { _listView = v; DeviceViewChanged(); }));
            _sortTrack=DeviceChoice("deviceSort", "手动顺序", "低电量优先", _urgent, v => { if(!_loading){_urgent = v; Reorder(); DrawPeripherals();} });
            controls.Children.Add(_sortTrack);
            var filter = new TextBox { PlaceholderText = "设备或设置  Ctrl+K", MinWidth = 112, MaxWidth = 185,
                CornerRadius = new CornerRadius(16), VerticalAlignment = VerticalAlignment.Center };
            AutomationProperties.SetName(filter, "搜索设备型号或设置");
            _deviceSearch = filter;
            filter.TextChanged += (_,_) => { _deviceFilter = filter.Text.Trim(); DrawPeripherals(); };
            _devicePage.Children.Add(DeviceLine(controls, filter));
            _deviceBody = new StackPanel { Spacing = 14 };
            _devicePage.Children.Add(_deviceBody);
            _devicePage.Children.Add(_deviceAdjust);
            RootGrid.ActualThemeChanged += (_,_) => {
                if (_page != PeripheralPage || _updatesClosed) return;
                if (_section == 0) DrawPeripherals();
                else if (_section is 1 or 2) UpdateVisualPreview();
            };
            _peripheralTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
            _peripheralTimer.Tick += (_,_) => { if (AppWindow.IsVisible) _ = PollPeripherals(false); };
        }
        LoadPeripheralControls(redraw: false);
        SwitchSection(_section);
        _peripheralTimer.Start();
        _ = PollPeripherals(false);
    }

    // Display preferences stay in this profile and do not mark the Dock settings as edited.
    private void DeviceViewOptions(bool save)
    {
        try
        {
            string file = FilePath.Combine(CoreClient.DataDirectory, "peripheral-view.txt");
            if (save)
            {
                File.WriteAllText(file, "view" + (_listView ? "1" : "0") + (_savedDeviceUrgent ? "1" : "0") + (_week ? "1" : "0"));
            }
            else if (File.Exists(file) && new FileInfo(file).Length <= 16)
            {
                string s = File.ReadAllText(file);
                if (s.Length != 7) return;
                _listView = s[4] == '1';
                _urgent = s[5] == '1';
                _week = s[6] == '1';
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { _archiveText.Text = "无法保存本页显示偏好。"; }
    }

    private void DeviceViewChanged()
    {
        DeviceViewOptions(true);
        DrawPeripherals();
    }

    private PeripheralInfo[] Live => _battery?.Devices ?? [];
    private int Code(int i) => _battery!=null && i>=0 && i<_battery.Levels.Length ? _battery.Levels[i] : 0;
    private int QuickMouse => Array.FindIndex(Live,d=>d.Writable);
    private int DpiIndex => _section==0 && _chosen>=0 && _chosen<Live.Length ? _chosen : QuickMouse;
    private bool CanSetDpi(int i) => i>=0 && i<Live.Length && Live[i].Writable;
    private string DeviceId(int i) => i>=0 && i<Live.Length ? Live[i].Id : "";
    private int PinIndex => Array.FindIndex(Live,d=>d.Id==Opt("pinId",""));
    private void MovePeripheral(int direction)
    {
        int a = Array.IndexOf(_order, _chosen), b = a + direction;
        if (_urgent || a < 0 || b < 0 || b >= _order.Length) return;
        (_order[a], _order[b]) = (_order[b], _order[a]);
        Reorder();
        DrawPeripherals();
    }

    private async Task PollPeripherals(bool refresh)
    {
        if (_deviceBusy || _updatesClosed || _page != PeripheralPage) return;
        _deviceBusy = true;
        try
        {
            if (refresh)
            {
                _refreshDeadline = Environment.TickCount64 + 26000;
                _refreshDevices.IsEnabled = false;
            }
            var sample = _client.Connected ? await _client.ReadPeripheralsAsync(refresh) : null;
            if (_updatesClosed || _page != PeripheralPage) return;
            var old = _battery;
            if (sample == null || sample.Paused || sample.Stamp != old?.Stamp) _refreshDeadline = 0;
            bool timedOut = _refreshDeadline != 0 && Environment.TickCount64 >= _refreshDeadline;
            bool waiting = sample != null && !sample.Paused && (sample.Reading || Environment.TickCount64 < _refreshDeadline);
            _refreshDevices.IsEnabled = sample != null && !sample.Paused && !waiting;
            _refreshDevices.Content = waiting ? "读取中…" : "刷新电量";
            string time = sample is { Stamp: > 0 } ? DateTimeOffset.FromUnixTimeMilliseconds(sample.Stamp).LocalDateTime.ToString("HH:mm:ss") : "";
            _sampleText.Text = sample == null ? "未连接融合版 Dock" :
                sample.Paused && Opt("gameMode",1)==2 ? "电竞模式 · 在「运行模式」恢复读取" :
                sample.Paused ? "全屏暂停中 · 退出全屏后恢复读取" :
                timedOut ? "刷新超时 · 请检查设备后重试" :
                waiting || sample.Stamp == 0 ? "正在读取外设电量…" :
                $"识别 {sample.Devices.Length} 台 · {sample.Levels.Count(v => v != 0)} 台有读数   ·   {time} 更新" +
                ((sample.Flags & 8)!=0 ? "   ·   扩展读取器不可用，请检查 Readers 目录或重试" : "");
            var incoming=sample?.Devices ?? [];
            bool identityChanged=!Live.Select(d=>(d.Id,d.Name,d.Writable)).SequenceEqual(incoming.Select(d=>(d.Id,d.Name,d.Writable)));
            bool dpiChanged=identityChanged || !Live.Select(d=>d.Dpi).SequenceEqual(incoming.Select(d=>d.Dpi));
            if(dpiChanged && !_dpiPending)_dpiStatus="";
            bool changed = dpiChanged || !_archiveLoaded || old?.Stamp != sample?.Stamp || (sample != null && old != null && !sample.Levels.SequenceEqual(old.Levels));
            if (!changed) {
                _battery=sample;
                if(old?.KeyErrors!=sample?.KeyErrors && _section==5)KeyStatus();
                return;
            }
            string profile=CoreClient.DataDirectory;
            var archive=await Task.Run(()=>PeripheralArchive.Load(profile,incoming,DateTimeOffset.UtcNow.ToUnixTimeSeconds()));
            if(_updatesClosed || _page!=PeripheralPage)return;
            var selected=DeviceId(_chosen);
            _battery=sample;
            if(identityChanged){
                if(selected.Length!=0)_chosen=Math.Max(0,Array.FindIndex(incoming,d=>d.Id==selected));
                _editingDevice=-1;
                _dpiBox=null;
                LoadDeviceOrder();
            }
            else if(dpiChanged)ShowDpi();
            _archive = archive;
            _archiveLoaded = true;
            _archiveText.Text = !Opt("retain",true) ? "已暂停写入新记录。现有历史仍可查看。" : sample?.HistoryFailed == true ? "无法写入电量记录，请检查配置目录。" :
                archive.Incomplete ? "部分历史记录无法读取，已跳过。" :
                "电量记录保存在本机，保留最近 7 天。续航按有效放电时段估算。";
            if(identityChanged && _section is 1 or 2 or 5)RenderSection();
            else if(_section==0) DrawPeripherals();
            else if(_section is 1 or 2) UpdateVisualPreview();
        }
        finally { _deviceBusy = false; }
    }
}
