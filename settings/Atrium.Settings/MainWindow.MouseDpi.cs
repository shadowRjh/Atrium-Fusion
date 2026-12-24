using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Text.Json.Nodes;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private static readonly int[] StockDpi=[400,800,1600,3200];
    private bool _dpiPending;
    private string _dpiStatus="";
    private StackPanel? _dpiBox;
    private int ActualDpi => CanSetDpi(DpiIndex)?Live[DpiIndex].Dpi:0;
    private int[] DpiValues()
    {
        int n=Opt("dpiCount",0);
        if(n is <1 or >6) return CanSetDpi(DpiIndex) && Live[DpiIndex].Stages.Length>0 ? Live[DpiIndex].Stages : StockDpi;
        var values=Enumerable.Range(0,n).Select(i=>Opt("dpi"+i,0)).ToArray();
        return values.Any(v=>v is <100 or >25600 || v%50!=0)||values.Distinct().Count()!=n?StockDpi:values;
    }
    private StackPanel MouseDpiSettings()
    {
        _dpiBox=new StackPanel{Spacing=10};
        ShowDpi();
        return _dpiBox;
    }
    private void ShowDpi()
    {
        if(_dpiBox==null || !CanSetDpi(_chosen))return;
        _dpiBox.Children.Clear();
        int current=ActualDpi;
        string state=current==0?"等待鼠标读数":$"当前 {current} DPI";
        var header=DeviceText("DPI 档位    ·    "+state,15,true);
        var change=DeviceButton("改值",()=>_=EditDpi(false));
        var sync=DeviceButton(_dpiPending?"校验中…":"同步",()=>_=RequestDpi(0));
        change.IsEnabled=current!=0 && !_dpiPending && _client.Connected;
        sync.IsEnabled=!_dpiPending && _client.Connected;
        _dpiBox.Children.Add(DeviceLine(header,DeviceActions(DeviceButton("自定义档位",()=>_=EditDpi(true)),change,sync)));
        _dpiBox.Children.Add(DeviceNote(_dpiStatus.Length>0?_dpiStatus:"点击数值立即切档，当前值以鼠标回读为准。「同步」只读取，快捷档位保存在 Atrium。"));
        int[] values=DpiValues();
        _dpiBox.Children.Add(HubColumns(values.Length,values.Select(v=>{
            var b=DeviceButton(v.ToString(),()=>_=RequestDpi(v));
            if(v==current){
                bool dark=RootGrid.ActualTheme==ElementTheme.Dark;
                var accent=InkRgb((dark?NightDeviceColors:DeviceColors)[Math.Clamp(Opt("theme",0),0,4)]);
                b.Background=accent;
                b.BorderBrush=accent;
                b.Foreground=InkRgb(dark?0x122431u:0xffffffu);
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(b,$"{v} DPI，当前档位");
            }
            b.CornerRadius=new CornerRadius(10);
            b.HorizontalAlignment=HorizontalAlignment.Stretch;
            b.Padding=new Thickness(6,6,6,6);
            b.IsEnabled=current!=0 && !_dpiPending && _client.Connected;
            return b;
        }).ToArray()));
        _dpiBox.Children.Add(FlagRow("主面板显示快捷 DPI","quickDpi","鼠标卡片可见时显示。仅电量模式下隐藏。",true));
    }
    private static bool ParseDpi(string text,bool presets,out int[] values)
    {
        values=[];
        string[] fields=text.Split([' ', ',', '，', '、','\t','\n','\r',';','；'],StringSplitOptions.RemoveEmptyEntries);
        if(fields.Length is <1 or >6 || !presets && fields.Length!=1)return false;
        var result=new List<int>();
        foreach(var part in fields){
            if(!int.TryParse(part,System.Globalization.NumberStyles.None,System.Globalization.CultureInfo.InvariantCulture,out int n) ||
                n is <100 or >25600 || n%50!=0 || result.Contains(n))return false;
            result.Add(n);
        }
        values=result.ToArray();
        return true;
    }
    private async Task EditDpi(bool presets)
    {
        var identity=DeviceId(DpiIndex);
        int initial=ActualDpi;
        var field=new TextBox{Text=presets?string.Join("  ",DpiValues()):initial.ToString(),MaxLength=60,MinWidth=320};
        var hint=DeviceNote(presets?"输入 1–6 个不同数值，按显示顺序用空格或逗号隔开。修改后点窗口右上角「保存」。":"本次直接切换鼠标灵敏度，不会修改快捷档位或写入板载配置。");
        var issue=DeviceNote("使用 100–25600 之间的 50 倍数，切换时会核对鼠标支持的范围。");
        var stack=new StackPanel{Spacing=12,Children={hint,field,issue}};
        if(presets){
            stack.Children.Add(DeviceActions(
                DeviceButton("恢复默认四档",()=>field.Text=string.Join("  ",StockDpi)),
                DeviceButton("使用示例五档",()=>field.Text="800  1200  1600  2400  3200")));
            stack.Children.Add(DeviceNote("只有鼠标实际支持的档位才能生效。"));
        }
        var dialog=new ContentDialog{Title=presets?"自定义 DPI 档位":"设置当前 DPI",Content=stack,
            PrimaryButtonText=presets?"确定":"切换",CloseButtonText="取消",DefaultButton=ContentDialogButton.Primary};
        int[] chosen=[];
        dialog.PrimaryButtonClick+=(_,args)=>{
            if(ParseDpi(field.Text,presets,out chosen))return;
            args.Cancel=true;
            issue.Text=presets?"请输入 1–6 个不重复的 50 倍数，范围 100–25600。":"请输入一个 100–25600 之间的 50 倍数。";
            issue.Foreground=BatteryInk(5);
        };
        if(await AskAsync(dialog)!=ContentDialogResult.Primary || chosen.Length==0 || identity!=DeviceId(DpiIndex) || _updatesClosed)return;
        if(presets){
            var changes=new List<(string,JsonNode?)>{("dpiCount",chosen.Length)};
            for(int i=0;i<6;i++)changes.Add(("dpi"+i,i<chosen.Length?chosen[i]:0));
            _dpiStatus="";
            ChangeDevice(changes.ToArray());
        }else if(initial!=ActualDpi){
            _dpiStatus="鼠标 DPI 已发生变化，请核对当前值后再操作。";
            ShowDpi();
        }else await RequestDpi(chosen[0]);
    }
    private async Task RequestDpi(int target)
    {
        if(_dpiPending || !_client.Connected || _updatesClosed)return;
        var identity=DeviceId(DpiIndex);
        if(!CanSetDpi(DpiIndex))return;
        int expected=ActualDpi;
        if(target>0 && expected==0)return;
        if(target==expected)target=0;
        _dpiPending=true;
        _dpiStatus=target==0?"正在同步当前 DPI…":"正在核对鼠标与支持的档位…";
        ShowDpi();
        try{
            var reply=await _client.MouseDpiAsync(identity,target,expected);
            if(identity!=DeviceId(DpiIndex))return;
            if(_updatesClosed)return;
            int status=reply?["status"]?.GetValue<int>()??1;
            int value=reply?["dpi"]?.GetValue<int>()??0;
            if(value is >=50 and <=25600 && _battery!=null)
                _battery.Devices[DpiIndex]=Live[DpiIndex] with {Dpi=value};
            _dpiStatus=status switch {
                0 when value>0 && target==0=>$"已同步，鼠标当前为 {value} DPI。",
                0 when value>0 && value==target=>$"鼠标已确认 {value} DPI。",
                2=>"当前 DPI 已变化，请核对后再点击。",
                3=>"鼠标不支持这个数值，请选择其他档位。",
                4=>"未确认切换，可能受板载模式或驱动限制。请点「同步」核对。",
                5=>"外设正在读取或处于全屏暂停，请稍后重试。",
                _=>"未能确认鼠标响应，请唤醒鼠标 后重新同步。"
            };
            if(status==0 && Code(0)==0)_=PollPeripherals(true);
            if(_section==0 && _page==PeripheralPage)DrawPeripherals();
        }finally{
            _dpiPending=false;
            if(!_updatesClosed)ShowDpi();
        }
    }
}
