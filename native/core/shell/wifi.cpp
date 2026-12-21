#include "shell/wifi.h"

#include "log.h"

#include <windows.h>
#include <wlanapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>

namespace atrium {

namespace {

// One client handle per call; the API is cheap to open and this keeps every
// function usable from any thread.
class Wlan {
public:
    Wlan()
    {
        DWORD version = 0;
        openError_ = WlanOpenHandle(2, nullptr, &version, &handle_);
        if (openError_ != ERROR_SUCCESS)
            handle_ = nullptr;
    }
    ~Wlan()
    {
        if (list_)
            WlanFreeMemory(list_);
        if (handle_)
            WlanCloseHandle(handle_, nullptr);
    }
    Wlan(const Wlan&) = delete;
    Wlan& operator=(const Wlan&) = delete;
    HANDLE Handle() const { return handle_; }
    DWORD EnumInterfaces(std::vector<GUID>& out)
    {
        if (!handle_)
            return openError_;
        if (DWORD r = list_ ? ERROR_SUCCESS : WlanEnumInterfaces(handle_, nullptr, &list_); r != ERROR_SUCCESS)
            return r;
        for (DWORD i = 0; list_ && i < list_->dwNumberOfItems; ++i)
            out.push_back(list_->InterfaceInfo[i].InterfaceGuid);
        return ERROR_SUCCESS;
    }
    const WLAN_INTERFACE_INFO_LIST* InterfaceList()
    {
        if (!handle_)
            return nullptr;
        if (!list_ && WlanEnumInterfaces(handle_, nullptr, &list_) != ERROR_SUCCESS)
            return nullptr;
        return list_;
    }
    // The connected Wi-Fi interface, or the first if none is connected.
    const GUID* Interface()
    {
        if (!handle_)
            return nullptr;
        if (!list_ && WlanEnumInterfaces(handle_, nullptr, &list_) != ERROR_SUCCESS)
            return nullptr;
        if (!list_ || !list_->dwNumberOfItems)
            return nullptr;
        for (DWORD i = 0; i < list_->dwNumberOfItems; ++i)
            if (list_->InterfaceInfo[i].isState == wlan_interface_state_connected)
                return &list_->InterfaceInfo[i].InterfaceGuid;
        return &list_->InterfaceInfo[0].InterfaceGuid;
    }

private:
    HANDLE handle_ = nullptr;
    DWORD openError_ = ERROR_SUCCESS;
    WLAN_INTERFACE_INFO_LIST* list_ = nullptr;
};

std::wstring Ssid(const DOT11_SSID& s)
{
    std::string bytes(reinterpret_cast<const char*>(s.ucSSID), std::min<ULONG>(s.uSSIDLength, DOT11_SSID_MAX_LENGTH));
    // SSIDs are bytes; nearly always UTF-8.
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0);
    UINT cp = n > 0 ? CP_UTF8 : CP_ACP;
    n = MultiByteToWideChar(cp, 0, bytes.data(), int(bytes.size()), nullptr, 0);
    std::wstring out(size_t(std::max(n, 0)), L'\0');
    MultiByteToWideChar(cp, 0, bytes.data(), int(bytes.size()), out.data(), n);
    return out;
}

} // namespace

std::wstring ResolveWifiSsid(std::wstring ssid, bool hasProfile, const wchar_t* profileName)
{
    if (ssid.empty() && hasProfile && profileName && profileName[0] != L'\0')
        return profileName;
    return ssid;
}

WifiState QueryWifi()
{
    WifiState s;
    Wlan w;
    const GUID* itf = w.Interface();
    if (!itf)
        return s;
    s.adapter = true;
    DWORD size = 0;
    WLAN_CONNECTION_ATTRIBUTES* conn = nullptr;
    if (WlanQueryInterface(w.Handle(), itf, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<void**>(&conn), nullptr) == ERROR_SUCCESS &&
        conn) {
        if (conn->isState == wlan_interface_state_connected) {
            s.connected = true;
            s.ssid = ResolveWifiSsid(Ssid(conn->wlanAssociationAttributes.dot11Ssid), true, conn->strProfileName);
            s.signal = int(conn->wlanAssociationAttributes.wlanSignalQuality);
        }
        WlanFreeMemory(conn);
    }
    return s;
}

std::vector<WifiConnection> QueryConnectedWifi()
{
    std::vector<WifiConnection> out;
    Wlan w;
    const WLAN_INTERFACE_INFO_LIST* list = w.InterfaceList();
    for (DWORD i = 0; list && i < list->dwNumberOfItems; ++i) {
        const GUID& g = list->InterfaceInfo[i].InterfaceGuid;
        DWORD sz = 0;
        WLAN_CONNECTION_ATTRIBUTES* c = nullptr;
        if (list->InterfaceInfo[i].isState != wlan_interface_state_connected ||
            WlanQueryInterface(w.Handle(), &g, wlan_intf_opcode_current_connection, nullptr, &sz, reinterpret_cast<void**>(&c), nullptr) != ERROR_SUCCESS || !c)
            continue;
        if (c->isState == wlan_interface_state_connected)
            out.push_back({g, ResolveWifiSsid(Ssid(c->wlanAssociationAttributes.dot11Ssid), true, c->strProfileName),
                           int(c->wlanAssociationAttributes.wlanSignalQuality)});
        WlanFreeMemory(c);
    }
    return out;
}

bool QueryWifiRadioState(bool& present, bool& on)
{
    present = false;
    on = false;
    Wlan w;
    const WLAN_INTERFACE_INFO_LIST* list = w.InterfaceList();
    if (!list)
        return false;
    present = list->dwNumberOfItems > 0;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        const WLAN_INTERFACE_INFO& info = list->InterfaceInfo[i];
        DWORD size = 0;
        WLAN_RADIO_STATE* rs = nullptr;
        bool itfOn = false;
        if (WlanQueryInterface(w.Handle(), &info.InterfaceGuid, wlan_intf_opcode_radio_state, nullptr, &size, reinterpret_cast<void**>(&rs), nullptr) ==
                ERROR_SUCCESS &&
            rs) {
            const DWORD phys = std::min<DWORD>(rs->dwNumberOfPhys, DWORD(std::size(rs->PhyRadioState)));
            for (DWORD p = 0; p < phys; ++p) {
                const WLAN_PHY_RADIO_STATE& phy = rs->PhyRadioState[p];
                if (phy.dot11HardwareRadioState == dot11_radio_state_on && phy.dot11SoftwareRadioState == dot11_radio_state_on) {
                    itfOn = true;
                    break;
                }
            }
            WlanFreeMemory(rs);
        } else {
            itfOn = info.isState != wlan_interface_state_not_ready;
        }
        on = on || itfOn;
    }
    return true;
}

bool SetWifiRadioState(bool on)
{
    Wlan w;
    const WLAN_INTERFACE_INFO_LIST* list = w.InterfaceList();
    if (!list || list->dwNumberOfItems == 0)
        return false;
    bool anyOk = false;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        const GUID& guid = list->InterfaceInfo[i].InterfaceGuid;
        std::vector<DWORD> phyIndices;
        DWORD size = 0;
        WLAN_RADIO_STATE* rs = nullptr;
        if (WlanQueryInterface(w.Handle(), &guid, wlan_intf_opcode_radio_state, nullptr, &size, reinterpret_cast<void**>(&rs), nullptr) == ERROR_SUCCESS &&
            rs) {
            const DWORD phys = std::min<DWORD>(rs->dwNumberOfPhys, DWORD(std::size(rs->PhyRadioState)));
            for (DWORD p = 0; p < phys; ++p)
                phyIndices.push_back(rs->PhyRadioState[p].dwPhyIndex);
            WlanFreeMemory(rs);
        }
        if (phyIndices.empty())
            phyIndices.push_back(0);
        for (DWORD phyIndex : phyIndices) {
            WLAN_PHY_RADIO_STATE phy{};
            phy.dwPhyIndex = phyIndex;
            phy.dot11SoftwareRadioState = on ? dot11_radio_state_on : dot11_radio_state_off;
            const DWORD sr = WlanSetInterface(w.Handle(), &guid, wlan_intf_opcode_radio_state, sizeof(phy), &phy, nullptr);
            if (sr == ERROR_SUCCESS)
                anyOk = true;
            else
                Log(L"wifi: WlanSetInterface radio state (%s, phy %lu) failed: %lu", on ? L"on" : L"off", phyIndex, sr);
        }
    }
    return anyOk;
}

std::vector<WifiNetwork> MergeWifiNetworks(std::vector<WifiNetwork> networks)
{
    std::map<std::wstring, WifiNetwork> bySsid;
    for (WifiNetwork& n : networks) {
        if (n.ssid.empty())
            continue;
        auto [it, inserted] = bySsid.emplace(n.ssid, n);
        if (inserted)
            continue;
        WifiNetwork& m = it->second;
        int sig = std::max(m.signal, n.signal);
        if (n.connected && !m.connected)
            m = std::move(n);
        else if (n.connected == m.connected && m.profile.empty() && !n.profile.empty())
            m = {m.ssid, std::move(n.profile), sig, n.secured, m.connected, n.interfaceGuid};
        else
            m.secured |= n.secured;
        m.signal = sig;
    }
    std::vector<WifiNetwork> out;
    out.reserve(bySsid.size());
    for (auto& [ssid, n] : bySsid)
        out.push_back(std::move(n));
    std::ranges::sort(out, [](const WifiNetwork& a, const WifiNetwork& b) { return a.connected != b.connected ? a.connected : a.signal > b.signal; });
    return out;
}

WifiListStatus ClassifyWifiListStatus(int interfaceCount, bool anySuccess, bool anyAccessDenied, DWORD enumError)
{
    if (enumError != ERROR_SUCCESS)
        return enumError == ERROR_ACCESS_DENIED ? WifiListStatus::AccessDenied : WifiListStatus::Error;
    if (interfaceCount <= 0)
        return WifiListStatus::NoAdapter;
    if (anySuccess)
        return WifiListStatus::Ok;
    return anyAccessDenied ? WifiListStatus::AccessDenied : WifiListStatus::Error;
}

WifiListSummary ClassifyWifiListRead(int interfaceCount, bool anyConnOk, bool anyListOk, bool anyAccessDenied, bool anyListDenied, DWORD enumError)
{
    WifiListSummary summary;
    summary.status = ClassifyWifiListStatus(interfaceCount, anyConnOk || anyListOk, anyAccessDenied || anyListDenied, enumError);
    summary.listAccessDenied = enumError == ERROR_SUCCESS && interfaceCount > 0 && !anyListOk && anyListDenied;
    return summary;
}

namespace {

struct InterfaceReadFlags {
    bool anyConnOk = false;
    bool anyListOk = false;
    bool anyAccessDenied = false;
    bool anyListDenied = false;
    DWORD lastErr = ERROR_SUCCESS;
};

struct ScanWaitState {
    HANDLE doneEvent = nullptr;
    std::vector<GUID> guids;
    std::unique_ptr<std::atomic<uint8_t>[]> done;
    ScanWaitState() = default;
    ScanWaitState(const ScanWaitState&) = delete;
    ScanWaitState& operator=(const ScanWaitState&) = delete;
    ~ScanWaitState()
    {
        if (doneEvent)
            CloseHandle(doneEvent);
    }
};

void WINAPI WifiScanNotifyCallback(PWLAN_NOTIFICATION_DATA data, PVOID ctx)
{
    if (!data || !ctx || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM)
        return;
    if (data->NotificationCode != wlan_notification_acm_scan_complete && data->NotificationCode != wlan_notification_acm_scan_fail &&
        data->NotificationCode != wlan_notification_acm_interface_removal)
        return;
    auto* state = static_cast<ScanWaitState*>(ctx);
    bool allDone = true;
    for (size_t i = 0; i < state->guids.size(); ++i) {
        if (IsEqualGUID(state->guids[i], data->InterfaceGuid))
            state->done[i].store(1, std::memory_order_release);
        if (state->done[i].load(std::memory_order_acquire) == 0)
            allDone = false;
    }
    if (allDone && state->doneEvent)
        SetEvent(state->doneEvent);
}

class WlanNotifyGuard {
public:
    WlanNotifyGuard(HANDLE wlan, ScanWaitState* state) : wlan_(wlan)
    {
        if (!wlan_ || !state || !state->doneEvent)
            return;
        DWORD prev = 0;
        const DWORD r = WlanRegisterNotification(wlan_, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, WifiScanNotifyCallback, state, nullptr, &prev);
        registered_ = (r == ERROR_SUCCESS);
    }
    ~WlanNotifyGuard()
    {
        // Synchronous unregister waits for any running callback before stack state is destroyed.
        if (registered_ && wlan_)
            WlanRegisterNotification(wlan_, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
    }
    WlanNotifyGuard(const WlanNotifyGuard&) = delete;
    WlanNotifyGuard& operator=(const WlanNotifyGuard&) = delete;
    bool Registered() const { return registered_; }

private:
    HANDLE wlan_ = nullptr;
    bool registered_ = false;
};

bool WaitForScanCompletion(HANDLE wlan, const std::vector<GUID>& itfs, HANDLE stopEvent, InterfaceReadFlags& flags, ScanWaitState& waitState)
{
    waitState.doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    waitState.guids = itfs;
    waitState.done = std::make_unique<std::atomic<uint8_t>[]>(itfs.size());
    for (size_t i = 0; i < itfs.size(); ++i)
        waitState.done[i].store(0, std::memory_order_relaxed);
    WlanNotifyGuard notifyGuard(wlan, &waitState);

    bool anyScanOk = false;
    for (size_t i = 0; i < itfs.size(); ++i) {
        if (const DWORD sr = WlanScan(wlan, &itfs[i], nullptr, nullptr, nullptr); sr == ERROR_SUCCESS) {
            anyScanOk = true;
        } else {
            waitState.done[i].store(1, std::memory_order_release);
            flags.lastErr = sr;
            if (sr == ERROR_ACCESS_DENIED)
                flags.anyAccessDenied = true;
        }
    }
    if (!anyScanOk)
        return false;
    if (notifyGuard.Registered() && waitState.doneEvent) {
        bool allDone = true;
        for (size_t i = 0; i < itfs.size(); ++i) {
            if (waitState.done[i].load(std::memory_order_acquire) == 0) {
                allDone = false;
                break;
            }
        }
        if (allDone)
            return false;
        HANDLE handles[2] = {waitState.doneEvent, stopEvent};
        const DWORD count = stopEvent ? 2u : 1u;
        const DWORD waitRes = WaitForMultipleObjects(count, handles, FALSE, 4500);
        return stopEvent && waitRes == WAIT_OBJECT_0 + 1;
    }
    HANDLE waitEvent = stopEvent ? stopEvent : CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const bool stopped = waitEvent && WaitForSingleObject(waitEvent, 3500) == WAIT_OBJECT_0;
    if (!stopEvent && waitEvent)
        CloseHandle(waitEvent);
    return stopped;
}

void ReadInterface(HANDLE h, const GUID& guid, std::vector<WifiNetwork>& raw, InterfaceReadFlags& flags)
{
    auto noteConn = [&](DWORD r) {
        flags.anyAccessDenied |= (r == ERROR_ACCESS_DENIED);
        flags.lastErr = r;
    };
    auto noteList = [&](DWORD r) {
        flags.anyListDenied |= (r == ERROR_ACCESS_DENIED);
        flags.lastErr = r;
    };
    DWORD size = 0;
    WLAN_CONNECTION_ATTRIBUTES* conn = nullptr;
    DWORD qr = WlanQueryInterface(h, &guid, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<void**>(&conn), nullptr);
    if (qr == ERROR_SUCCESS && conn) {
        if (conn->isState == wlan_interface_state_connected) {
            std::wstring ssid = ResolveWifiSsid(Ssid(conn->wlanAssociationAttributes.dot11Ssid), true, conn->strProfileName);
            if (!ssid.empty()) {
                flags.anyConnOk = true;
                raw.push_back({std::move(ssid), conn->strProfileName, int(conn->wlanAssociationAttributes.wlanSignalQuality),
                               conn->wlanSecurityAttributes.bSecurityEnabled != FALSE, true, guid});
            }
        }
        WlanFreeMemory(conn);
    } else if (qr != ERROR_INVALID_STATE) {
        noteConn(qr);
    }
    WLAN_AVAILABLE_NETWORK_LIST* list = nullptr;
    DWORD lr = WlanGetAvailableNetworkList(h, &guid, WLAN_AVAILABLE_NETWORK_INCLUDE_ALL_MANUAL_HIDDEN_PROFILES, nullptr, &list);
    if (lr == ERROR_SUCCESS && list) {
        flags.anyListOk = true;
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
            const WLAN_AVAILABLE_NETWORK& a = list->Network[i];
            const bool hasProfile = (a.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0;
            if (std::wstring ssid = ResolveWifiSsid(Ssid(a.dot11Ssid), hasProfile, a.strProfileName); !ssid.empty())
                raw.push_back({std::move(ssid), hasProfile ? a.strProfileName : L"", int(a.wlanSignalQuality), a.bSecurityEnabled != FALSE,
                               (a.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0, guid});
        }
        WlanFreeMemory(list);
    } else {
        noteList(lr);
    }
}

} // namespace

WifiListResult ListWifi(bool rescan, HANDLE stopEvent)
{
    WifiListResult result;
    if (stopEvent && WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0)
        return result;
    // Declared before `Wlan` so callback state outlives WlanCloseHandle even if unregister fails.
    ScanWaitState scanWaitState;
    Wlan w;
    std::vector<GUID> itfs;
    DWORD enumErr = w.EnumInterfaces(itfs);
    InterfaceReadFlags flags;
    flags.lastErr = enumErr;
    if (enumErr == ERROR_SUCCESS && !itfs.empty()) {
        if (rescan && WaitForScanCompletion(w.Handle(), itfs, stopEvent, flags, scanWaitState))
            return result;
        std::vector<WifiNetwork> raw;
        for (const GUID& guid : itfs)
            ReadInterface(w.Handle(), guid, raw, flags);
        result.networks = MergeWifiNetworks(std::move(raw));
    }
    const WifiListSummary summary =
        ClassifyWifiListRead(int(itfs.size()), flags.anyConnOk, flags.anyListOk, flags.anyAccessDenied, flags.anyListDenied, enumErr);
    result.status = summary.status;
    result.listAccessDenied = summary.listAccessDenied;
    DWORD logErr = result.status == WifiListStatus::Ok ? (result.listAccessDenied ? ERROR_ACCESS_DENIED : ERROR_SUCCESS) :
                                                         (result.status == WifiListStatus::AccessDenied ? ERROR_ACCESS_DENIED : flags.lastErr);
    static std::atomic<uint64_t> lastLogged{~uint64_t{0}};
    if (uint64_t key = (uint64_t(result.status) << 33) | (uint64_t(result.listAccessDenied ? 1 : 0) << 32) | uint64_t(logErr); lastLogged.exchange(key) != key)
        Log(L"wifi: list status=%d listDenied=%d err=%lu", int(result.status), result.listAccessDenied ? 1 : 0, logErr);
    return result;
}

bool ConnectWifi(const WifiNetwork& network)
{
    if (network.profile.empty())
        return false;
    Wlan w;
    const GUID* itf = !IsEqualGUID(network.interfaceGuid, GUID{}) ? &network.interfaceGuid : w.Interface();
    if (!itf)
        return false;
    WLAN_CONNECTION_PARAMETERS p{};
    p.wlanConnectionMode = wlan_connection_mode_profile;
    p.strProfile = network.profile.c_str();
    p.dot11BssType = dot11_BSS_type_any;
    DWORD r = WlanConnect(w.Handle(), itf, &p, nullptr);
    Log(L"wifi: connect to a saved network: %lu", r);
    return r == ERROR_SUCCESS;
}

bool DisconnectWifi(const GUID* interfaceGuid)
{
    Wlan w;
    const GUID* itf = interfaceGuid && !IsEqualGUID(*interfaceGuid, GUID{}) ? interfaceGuid : w.Interface();
    DWORD r = itf ? WlanDisconnect(w.Handle(), itf, nullptr) : ERROR_NOT_FOUND;
    Log(L"wifi: disconnect: %lu", r);
    return r == ERROR_SUCCESS;
}

} // namespace atrium
