#include "peripheral.h"
#include "shell/audio_devices.h"
#include <algorithm>
#include <cwctype>
#include <roapi.h>
#include <winstring.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace atrium {
namespace {
namespace json = winrt::Windows::Data::Json;
using V=json::JsonValue;
using Obj=json::JsonObject;
using List=std::vector<AudioOutput>;
const AudioOutput* Resolve(const List& endpoints,const std::wstring& id,int role){
    const AudioOutput* best=nullptr;
    int score=0;
    Inventory live;
    const int current=live.First(2);
    std::wstring headset=current>=0?live.rows[current].name:L"";
    std::transform(headset.begin(),headset.end(),headset.begin(),[](wchar_t c){return wchar_t(std::towlower(c));});
    for(auto& v:endpoints){
        if(!id.empty()){if(v.id==id)return &v; continue;}
        auto title=v.adapter+L" "+v.name;
        std::transform(title.begin(),title.end(),title.begin(),[](wchar_t c){return wchar_t(std::towlower(c));});
        bool branded=headset.size()>=4 && title.find(headset)!=title.npos;
        bool phones=branded || v.kind==AudioOutput::Headphones || title.find(L"耳机")!=title.npos || title.find(L"headset")!=title.npos;
        bool virt=title.find(L"virtual")!=title.npos;
        int rating=role==1?(branded?10:phones?5:0):role==2?(branded?10:v.isDefault?4:1):
            phones||virt?0:v.kind==AudioOutput::Speakers?5:v.kind==AudioOutput::Display?2:1;
        if(rating>score){best=&v;score=rating;}
    }
    return best;
}
// Windows.Media.Internal.AudioPolicyConfig. The two supported factory IIDs
// have 19 methods before the app-specific render-route setter (EarTrumpet).
struct Routing : IInspectable {
#define SLOT(n) virtual HRESULT STDMETHODCALLTYPE Reserved##n()=0
    SLOT(0); SLOT(1); SLOT(2); SLOT(3); SLOT(4); SLOT(5); SLOT(6);
    SLOT(7); SLOT(8); SLOT(9); SLOT(10); SLOT(11); SLOT(12); SLOT(13);
    SLOT(14); SLOT(15); SLOT(16); SLOT(17); SLOT(18);
#undef SLOT
    virtual HRESULT STDMETHODCALLTYPE Set(UINT32,int,int,HSTRING)=0;
    virtual HRESULT STDMETHODCALLTYPE Get(UINT32,int,int,HSTRING*)=0;
};
winrt::com_ptr<Routing> Routes(){
    winrt::com_ptr<Routing> p;
    winrt::hstring cls(L"Windows.Media.Internal.AudioPolicyConfig");
    for(auto s:{L"{ab3d4648-e242-459f-b02f-541c70306324}",L"{2a59116d-6c4f-45e0-a74f-707e3fef9258}"}){
        GUID id{};
        if(SUCCEEDED(CLSIDFromString(s,&id)) && SUCCEEDED(RoGetActivationFactory(static_cast<HSTRING>(winrt::get_abi(cls)),id,p.put_void())))break;
    }
    return p;
}
bool Route(unsigned pid,const std::wstring& id){
    auto p=Routes(); if(!p||!pid)return false;
    winrt::hstring path;
    if(!id.empty())path=winrt::hstring(LR"(\\?\SWD#MMDEVAPI#)"+id+L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}");
    auto target=static_cast<HSTRING>(winrt::get_abi(path));
    HSTRING before=nullptr;
    HRESULT snapshot=p->Get(pid,0,0,&before);
    bool ok=SUCCEEDED(p->Set(pid,0,0,target));
    if(ok && FAILED(p->Set(pid,0,1,target))){
        if(SUCCEEDED(snapshot))p->Set(pid,0,0,before);
        ok=false;
    }
    WindowsDeleteString(before);
    return ok;
}
}
bool BoundAudio(int action,const DevicePrefs& d){
    const bool scope=d.headsetScope && (HasHeadset() || action==4);
    const auto list=ListAudioOutputs(action==3);
    auto resolve=[&](int role){
        auto& id=d.audio[role+3];
        return Resolve(list,scope && !id.empty()?id:d.audio[role],role);
    };
    const auto phones=resolve(1);
    if(action==0)action=phones && phones->isDefault?1:2;
    if(action==4)action=1;
    const auto endpoint=resolve(action-1);
    return endpoint && SetDefaultOutput(endpoint->id);
}
std::wstring AudioReply(const std::wstring& request){
    const auto q=Obj::Parse(request);
    std::wstring cmd(q.GetNamedString(L"action",L"")), id(q.GetNamedString(L"id",L"")), key(q.GetNamedString(L"key",L""));
    Obj reply;
    auto result=[&](bool ok){
        reply.SetNamedValue(L"ok",V::CreateBooleanValue(ok));
        return std::wstring(reply.Stringify());
    };
    if(cmd==L"vibrate"){
        auto read=[&](const wchar_t* k){auto n=q.GetNamedNumber(k,0);return n>=1 && n<=600?int(n):0;};
        return result(DeviceVibration(read(L"pulses"),read(L"strength"),read(L"duration")));
    }
    auto out=ListAudioOutputs(), in=ListAudioOutputs(true);
    if(cmd==L"mic" || cmd==L"output")
        return result(!id.empty() && Resolve(cmd==L"mic"?in:out,id,0) && SetDefaultOutput(id));
    if(cmd==L"list"){
        auto endpoints=[](const List& items){
            json::JsonArray a;
            for(auto& v:items){
                Obj o;
                o.SetNamedValue(L"id",V::CreateStringValue(v.id));
                o.SetNamedValue(L"name",V::CreateStringValue(v.adapter.empty()?v.name:v.name+L" · "+v.adapter));
                o.SetNamedValue(L"current",V::CreateBooleanValue(v.isDefault));a.Append(o);
            }
            return a;
        };
        reply.SetNamedValue(L"outputs",endpoints(out));
        reply.SetNamedValue(L"inputs",endpoints(in));
    }
    json::JsonArray apps;
    for(auto& dev:out){
        if(cmd!=L"list" && dev.id!=std::wstring(q.GetNamedString(L"source",L"")))continue;
        for(auto& a:ListAudioApps(0,dev.id)){
            if(cmd!=L"list"){
                if(key.empty() || a.key!=key)continue;
                if(cmd==L"route")return result((id.empty()||Resolve(out,id,0)) && a.key!=L"#system" && Route(a.process,id));
                if(cmd==L"volume") {
                    auto percent=q.GetNamedNumber(L"value",-1);
                    if(!(percent>=0 && percent<=100))return result(false);
                    SetAppVolume(key,int(percent),dev.id);
                } else if(cmd==L"mute")SetAppMute(key,q.GetNamedBoolean(L"muted",false),dev.id);
                else return result(false);
                auto current=ListAudioApps(0,dev.id);
                for(auto& item:current)if(item.key==key)return result(cmd==L"mute"?item.muted==q.GetNamedBoolean(L"muted",false):item.volume==int(q.GetNamedNumber(L"value")));
                return result(false);
            }
            Obj o;
            o.SetNamedValue(L"name",V::CreateStringValue(a.name));
            o.SetNamedValue(L"key",V::CreateStringValue(a.key));
            o.SetNamedValue(L"source",V::CreateStringValue(dev.id));
            o.SetNamedValue(L"volume",V::CreateNumberValue(a.volume));
            o.SetNamedValue(L"muted",V::CreateBooleanValue(a.muted));
            o.SetNamedValue(L"active",V::CreateBooleanValue(a.active));
            apps.Append(o);
        }
    }
    reply.SetNamedValue(L"apps",apps);
    return result(cmd==L"list");
}
}
