#include "peripheral.h"
#include "settings.h"
#include <objidl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
namespace atrium {
namespace {
using namespace Gdiplus;
ULONG_PTR token{};
HWND mainWindow{}, widget{}, strip{};
bool icons[4]{}, forceUpdate=true;
int active=0;
POINT previousPointer{};
std::wstring lastSignature;
constexpr unsigned palette[]={0x219968,0x166EE6,0x0078D4,0xc16624,0x218080};
struct Look {int layout;unsigned bg,ink,accent;};
constexpr Look styles[]={
    {0,0xe51c2639,0xffffff,0x43dca6},{1,0xf0eff6ff,0x193053,0x176cde},
    {2,0xf40d0f12,0xffffff,0xe7f5ff},{3,0xf5eeeae1,0x292b2c,0xe87524},
    {4,0xeb071928,0x8ff7ff,0x00d9ff},{5,0x00000000,0xffffff,0xffd5a0},
    {6,0xe11a2537,0xf3f9ff,0x6cb8ff},{7,0xf3101527,0xf1efff,0xb191ff},
    {8,0x00000000,0xffffff,0x64ecba},{9,0xef101425,0xe5ecff,0x24c5ff},
    {10,0xc6122139,0xedf7ff,0x55dba7},{11,0x00000000,0xf5fdff,0x7ed5ff},
    {12,0xe6161722,0xf9fbff,0xaca9ff}};
Look Skin(const DevicePrefs& d){
    if(d.skin!=13)return styles[d.skin];
    Look r=styles[0];
    if(d.custom.find_first_of(L"\\/:")!=std::wstring::npos||!d.custom.ends_with(L".json"))return r;
    auto file=DataDirectory()+L"\\PeripheralSkins\\"+d.custom;
    std::error_code ec;
    if(std::filesystem::file_size(file,ec)>16384 || ec)return r;
    using namespace winrt::Windows::Data::Json;
    JsonObject o{nullptr};
    if(!JsonObject::TryParse(ReadTextFile(file),o))return r;
    auto colour=[&](const wchar_t* k,unsigned def){
        std::wstring hex(o.GetNamedString(k,L""));
        return hex.size()==7 && hex[0]==L'#' && hex.find_first_not_of(L"0123456789abcdefABCDEF",1)==hex.npos?
            unsigned(wcstoul(hex.c_str()+1,nullptr,16)):def;
    };
    r.layout=int(std::clamp(o.GetNamedNumber(L"layout",0),0.0,12.0));
    r.bg=0xea000000|colour(L"background",r.bg&0xffffff);
    r.ink=colour(L"text",r.ink);r.accent=colour(L"accent",r.accent);
    return r;
}
void Box(Graphics& g,float x,float y,float w,float h,float r,unsigned col){
    if(w<=0||h<=0)return;
    SolidBrush b{Color(col)};
    float sz=std::min({r*2,w,h});
    if(sz<1){g.FillRectangle(&b,x,y,w,h);return;}
    GraphicsPath p;
    p.AddArc(x,y,sz,sz,180.f,90.f);p.AddArc(x+w-sz,y,sz,sz,270.f,90.f);
    p.AddArc(x+w-sz,y+h-sz,sz,sz,0.f,90.f);p.AddArc(x,y+h-sz,sz,sz,90.f,90.f);
    p.CloseFigure();g.FillPath(&b,&p);
}
void Label(Graphics& g,const std::wstring& text,float x,float y,float w,float h,float sz,unsigned col,bool glyph=false){
    Font font(glyph?L"Segoe Fluent Icons":L"Microsoft YaHei UI",sz,glyph?FontStyleRegular:FontStyleBold,UnitPixel);
    StringFormat fmt;
    fmt.SetAlignment(StringAlignmentCenter);fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush b(Color(0xff000000|col));
    g.DrawString(text.c_str(),-1,&font,RectF(x,y,w,h),&fmt,&b);
}
unsigned Tone(int i,unsigned base){
    auto c=fusion_level(i);
    return c==0?0x858c9b:(c&128)?0x43ca91:int(c&127)-1<=Devices().Threshold(i)?0xff7047:base;
}
std::wstring Percent(int i,bool suffix=true){
    unsigned code=fusion_level(i);
    return code?std::to_wstring((code&127)-1)+(suffix?L"%":L""):L"—";
}
void DrawPanel(Graphics& g,int width,int height,Look look,bool task){
    const auto& d=Devices();
    const auto devices=d.Visible();
    int n=int(devices.size());
    const float w=float(width),h=float(height);
    if(!n)return;
    const int k=look.layout;
    Box(g,0,0,w,h,task?12.f:18.f,look.bg);
    for(int pos=0;pos<n;pos++){
        int i=devices[pos];
        auto c=fusion_level(i);
        const float p=c?float((c&127)-1)/100:0;
        auto rgb=Tone(i,look.accent);
        const float size=d.large?15.f:13.f;
        auto name=d.Name(i);
        auto value=Percent(i);
        auto ico=d.inventory.Icon(i);
        if(task || k==8 || k==12){
            bool vertical=task && d.edge>=2;
            float tw=vertical?w:w/n,th=vertical?h/n:h;
            float x=vertical?0:pos*tw, y=vertical?pos*th:0;
            if(!task && d.inventory.rows[i].dpi)value+=L" · "+std::to_wstring(d.inventory.rows[i].dpi);
            Label(g,ico,x,y,24,th,16,rgb,true);
            Label(g,value,x+19,y,tw-20,th,size,task?look.ink:rgb);
            if(k==12)Box(g,x+8,y+th-5,(tw-16)*p,2,1,0xff000000|rgb);
        }else if(k==1 || k==2 || k==4 || k==6){
            float y=8+pos*49.f;
            Label(g,ico,8,y,30,29,16,rgb,true);Label(g,name,36,y,w-112,29,size,look.ink);
            Label(g,value,w-75,y,72,29,size+1,rgb);
            if(k==6 && d.inventory.rows[i].dpi)Label(g,std::to_wstring(d.inventory.rows[i].dpi)+L" DPI",w-104,y+27,94,18,11,look.ink);
            float length=w-(k==6 && d.inventory.rows[i].dpi?120.f:36.f);
            int count=k==2?12:k==4?10:1;
            for(int j=0;j<count;j++){
                float segment=length/count;
                Box(g,18+j*segment,y+32,segment-3,6,3,0x488c96a0);
                Box(g,18+j*segment,y+32,(segment-3)*std::clamp(p*count-j,0.f,1.f),6,3,0xff000000|rgb);
            }
            if(k==4){Label(g,L"+",0,y+23,16,16,12,look.ink);Label(g,L"+",w-16,y+23,16,16,12,look.ink);}
        }else if(k==3||k==5||k==10){
            float v=w/n,x=v*pos;
            Label(g,name,x+2,h-32,v-4,26,12,look.ink);
            if(k==3){
                Pen pen(Color(0xff000000|rgb),3.f);
                g.DrawArc(&pen,x+v/2-30,17.f,60.f,60.f,160.f,220.f);
                float a=(160.f+220*p)*0.017453293f;
                if(c)g.DrawLine(&pen,x+v/2,47.f,x+v/2+25*std::cos(a),47+25*std::sin(a));
            }
            if(k==10){
                Box(g,x+v/2-10,10,20,68,10,0x448a9aaa);
                Box(g,x+v/2-10,78-p*68,20,p*68,10,0xff000000|rgb);
            }
            if(k==5)Box(g,x+8,73,(v-16)*p,2,1,0xff000000|rgb);
            Label(g,value,x,k==5?10.f:h-64,v,k==5?58.f:32.f,k==5?27.f:17.f,look.ink);
        }else{
            float x=(pos%2)*w/2+6,y=(pos/2)*74.f+6,v=w/2-12;
            Box(g,x,y,v,68,k==11?28.f:14.f,k==11?0xcf202b42:0x1affffff);
            if(k==11)Box(g,x+27,y+50,(v-48)*p,3,2,0xff000000|rgb);
            float diam=k==7?44.f:38.f;
            Pen track(Color(0x55808b98),4.f), pen(Color(0xff000000|rgb),4.f);
            if(k==9){Pen glow(Color(0x42000000|rgb),11.f);g.DrawArc(&glow,x+9,y+34-diam/2,diam,diam,-90.f,360.f*p);}
            g.DrawEllipse(&track,x+9,y+34-diam/2,diam,diam);
            if(c)g.DrawArc(&pen,x+9,y+34-diam/2,diam,diam,-90.f,360.f*p);
            Label(g,ico,x+9,y,diam,68,16,look.ink,true);
            Label(g,name,x+55,y+9,v-59,22,12,look.ink);
            Label(g,value,x+55,y+27,v-59,25,size+3,rgb);
            if(d.inventory.rows[i].dpi&&k==7)Label(g,std::to_wstring(d.inventory.rows[i].dpi)+L" DPI",x+54,y+49,v-58,14,10,look.ink);
        }
    }
}
std::wstring PositionFile(){return DataDirectory()+L"\\peripheral-position.ini";}
LRESULT CALLBACK PanelProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
    if(m==WM_NCHITTEST && h==widget)return HTCAPTION;
    if(m==WM_RBUTTONUP||m==WM_NCRBUTTONUP){PostMessageW(mainWindow,kDeviceTrayMessage,0,WM_RBUTTONUP);return 0;}
    if(m==WM_LBUTTONUP||m==WM_NCLBUTTONDBLCLK){PostMessageW(mainWindow,kDeviceTrayMessage,0,WM_LBUTTONUP);return 0;}
    if(m==WM_WINDOWPOSCHANGING && h==widget && Devices().snap){
        auto* p=reinterpret_cast<WINDOWPOS*>(l);
        if(!(p->flags&SWP_NOMOVE)){
            RECT r{};GetWindowRect(h,&r);
            MONITORINFO monitor{sizeof(monitor)};
            GetMonitorInfoW(MonitorFromPoint({p->x,p->y},MONITOR_DEFAULTTONEAREST),&monitor);
            auto a=monitor.rcWork;
            if(abs(p->x-a.left)<14)p->x=a.left;
            if(abs(p->y-a.top)<14)p->y=a.top;
            if(abs(p->x+r.right-r.left-a.right)<14)p->x=a.right-r.right+r.left;
            if(abs(p->y+r.bottom-r.top-a.bottom)<14)p->y=a.bottom-r.bottom+r.top;
        }
    }
    if(m==WM_EXITSIZEMOVE && h==widget){
        RECT r{};GetWindowRect(h,&r);
        auto path=PositionFile();
        WritePrivateProfileStringW(L"card",L"x",std::to_wstring(r.left).c_str(),path.c_str());
        WritePrivateProfileStringW(L"card",L"y",std::to_wstring(r.top).c_str(),path.c_str());
    }
    if(m==WM_TIMER && w==17){
        auto ex=GetWindowLongPtrW(h,GWL_EXSTYLE);
        bool through=Devices().locked && !((GetAsyncKeyState(VK_CONTROL)&0x8000)&&(GetAsyncKeyState(VK_LMENU)&0x8000));
        if(through!=bool(ex&WS_EX_TRANSPARENT))SetWindowLongPtrW(h,GWL_EXSTYLE,through?ex|WS_EX_TRANSPARENT:ex&~LONG_PTR(WS_EX_TRANSPARENT));
        return 0;
    }
    return DefWindowProcW(h,m,w,l);
}
void Panel(HWND& h,bool task,bool enabled,bool hide,Look look){
    auto& d=Devices();
    const int count=int(d.Visible().size());
    if(!enabled || !count){if(h)DestroyWindow(h);h=nullptr;return;}
    if(hide){if(h)ShowWindow(h,SW_HIDE);return;}
    if(!h){
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"Atrium.PeripheralSurface";
        wc.lpfnWndProc=PanelProc;wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.style=CS_DBLCLKS;
        RegisterClassExW(&wc);
        h=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"Atrium 外设",WS_POPUP,0,0,0,0,nullptr,nullptr,wc.hInstance,nullptr);
        if(!h)return;
    }
    if(!task){
        if(d.locked)SetTimer(h,17,150,nullptr);else KillTimer(h,17);
        SendMessageW(h,WM_TIMER,17,0);
    }
    int k=look.layout;
    int width=336,height=6+74*((count+1)/2);
    if(k==1||k==2||k==4||k==6){width=256;height=16+49*count;}
    if(k==3||k==5||k==10){width=108*count;height=146;}
    if(k==8||k==12){width=112*count;height=36;}
    if(task){width=d.edge<2?74*count:74;height=d.edge<2?30:30*count;}
    POINT pos{};
    RECT work{};SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    if(task){
        pos.x=d.edge==2?work.left:d.edge==3?work.right-width:std::max(work.left,work.right-width-170);
        pos.y=d.edge==0?work.bottom-height:d.edge==1?work.top:(work.bottom+work.top-height)/2;
    }else{
        auto path=PositionFile();
        pos.x=int(GetPrivateProfileIntW(L"card",L"x",work.right-width-32,path.c_str()));
        pos.y=int(GetPrivateProfileIntW(L"card",L"y",work.top+48,path.c_str()));
        MONITORINFO mi{sizeof(mi)};GetMonitorInfoW(MonitorFromPoint(pos,MONITOR_DEFAULTTONEAREST),&mi);work=mi.rcWork;
        pos.x=std::clamp(pos.x,work.left,std::max(work.left,work.right-width));
        pos.y=std::clamp(pos.y,work.top,std::max(work.top,work.bottom-height));
    }
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    HDC dc=CreateCompatibleDC(nullptr);void* pixels=nullptr;
    HBITMAP bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if(!bmp){DeleteDC(dc);return;}
    auto old=SelectObject(dc,bmp);
    {
        Bitmap back(width,height,width*4,PixelFormat32bppPARGB,static_cast<BYTE*>(pixels));
        Graphics g(&back);g.Clear(Color(0u));g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        DrawPanel(g,width,height,look,task);
    }
    POINT zero{};SIZE sz{width,height};
    BLENDFUNCTION blend{AC_SRC_OVER,0,BYTE(task?255:d.opacity*255/100),AC_SRC_ALPHA};
    UpdateLayeredWindow(h,nullptr,&pos,&sz,dc,&zero,0,&blend,ULW_ALPHA);
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
    SetWindowPos(h,(task||d.topmost)?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}
int Pick(int group){
    const auto& d=Devices();
    if(!group && d.pin>=0)return d.pin;
    int best=-1,score=-1;
    for(int i:d.order){
        int g=d.group[i]<d.groupCount?d.group[i]:0;
        if(g!=group || (d.pin==i && group)) continue;
        unsigned v=fusion_level(i);
        int level=v?int(v&127)-1:101;
        int r=v?120-level:0;
        int type=int(d.inventory.rows[i].kind);
        if(v && ((d.rule==0&&type==active)||(d.rule==2&&type==active&&level>0)||(d.rule==3&&type==0)||(d.rule==4&&type==2)||(d.rule==5&&type==1)))r+=150;
        if(d.rule==2 && v && level<=d.Threshold(i))r+=400;
        if(r>score){score=r;best=i;}
    }
    return best;
}
void Tray(HWND host,int group,int index){
    NOTIFYICONDATAW n{};n.cbSize=sizeof(n);n.hWnd=host;n.uID=701+group;
    if(index<0){if(icons[group])Shell_NotifyIconW(NIM_DELETE,&n);icons[group]=false;return;}
    const auto& d=Devices();
    n.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;n.uCallbackMessage=kDeviceTrayMessage;
    auto tip=d.groups[group]+L"  "+d.Name(index)+L"  "+PeripheralLabel(index);
    wcsncpy_s(n.szTip,tip.c_str(),_TRUNCATE);
    Bitmap bmp(48,48,PixelFormat32bppPARGB);
    {
        Graphics g(&bmp);g.Clear(Color(0u));g.SetSmoothingMode(SmoothingModeAntiAlias);g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        auto rgb=Tone(index,palette[d.theme]);
        if(d.trayStyle<=1)Box(g,0,0,48,48,d.trayStyle==0?24.f:10.f,0xff000000|rgb);
        if(d.trayStyle==3||d.trayStyle==4)Label(g,d.inventory.Icon(index),0,0,48,d.trayStyle==4?48.f:22.f,d.trayStyle==4?40.f:22.f,rgb,true);
        if(d.trayStyle!=4)Label(g,Percent(index,false),0,d.trayStyle==3?21.f:0.f,48,d.trayStyle==3?27.f:48.f,
             Percent(index,false).size()==3?20.f:d.trayStyle==3?23.f:29.f,d.trayStyle<=1?0xffffff:rgb);
    }
    if(bmp.GetHICON(&n.hIcon)!=Ok)return;
    icons[group]=Shell_NotifyIconW(icons[group]?NIM_MODIFY:NIM_ADD,&n)!=FALSE;
    if(!icons[group])forceUpdate=true;
    DestroyIcon(n.hIcon);
}
}
void DeviceExplorerRestart(){for(auto& v:icons)v=false;forceUpdate=true;}
void RefreshDeviceDisplays(HWND host,bool paused,bool reset){
    const auto& d=Devices();
    mainWindow=host;
    if(!d.tray && !d.widget && !d.task){
        if(token)StopDeviceDisplays(host);
        return;
    }
    if(!token){GdiplusStartupInput init;if(GdiplusStartup(&token,&init,nullptr)!=Ok)return;}
    POINT pt{};GetCursorPos(&pt);
    LASTINPUTINFO input{sizeof(input)};
    if(pt.x!=previousPointer.x||pt.y!=previousPointer.y)active=0;
    else if(GetLastInputInfo(&input)&&GetTickCount()-input.dwTime<3000)active=1;
    previousPointer=pt;
    auto look=d.widget?Skin(d):styles[0];
    auto sig=std::to_wstring(active)+std::to_wstring(paused)+std::to_wstring(fusion_dpi());
    for(int i:d.order)sig+=L";"+std::to_wstring(fusion_level(i));
    if(d.widget && d.skin==13)
        sig+=L";"+std::to_wstring(look.layout)+L";"+std::to_wstring(look.bg)+L";"+std::to_wstring(look.ink)+L";"+std::to_wstring(look.accent);
    if(!reset&&!forceUpdate&&sig==lastSignature)return;
    lastSignature=sig;forceUpdate=false;
    for(int i=0;i<4;++i)Tray(host,i,d.tray&&i<d.groupCount?Pick(i):-1);
    Panel(widget,false,d.widget,paused&&d.hideFull,look);
    Panel(strip,true,d.task,paused&&d.hideFull,{12,0xf0222936,0xffffff,palette[d.theme]});
}
void StopDeviceDisplays(HWND host){
    for(int i=0;i<4;++i)Tray(host,i,-1);
    if(widget)DestroyWindow(widget);
    if(strip)DestroyWindow(strip);
    widget=strip=nullptr;
    if(token){GdiplusShutdown(token);token=0;}
}
}
