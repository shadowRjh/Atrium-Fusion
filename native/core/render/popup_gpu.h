#pragma once

#include <windows.h>
#include <d3d11_4.h>
#include <winrt/base.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <set>

namespace atrium {

inline constexpr UINT WM_POPUP_GPU_RETIRED = WM_APP + 0x46;

// Only the D3D device crosses threads. The UI owns a separate D2D factory,
// context, swap chain and composition target. Neither side borrows textures.
struct PopupGpu {
    winrt::com_ptr<ID3D11Device> device;
    HMONITOR monitor = nullptr;
    std::atomic<bool> active{true};
    void Watch(HWND hwnd)
    {
        std::lock_guard guard(windowsLock_);
        if (active)
            windows_.insert(hwnd);
        else
            PostMessageW(hwnd, WM_POPUP_GPU_RETIRED, 0, 0);
    }
    void Unwatch(HWND hwnd)
    {
        std::lock_guard guard(windowsLock_);
        windows_.erase(hwnd);
    }
    void Retire()
    {
        std::lock_guard guard(windowsLock_);
        active = false;
        for (HWND hwnd : windows_)
            PostMessageW(hwnd, WM_POPUP_GPU_RETIRED, 0, 0);
        windows_.clear();
    }
    std::mutex frame;

    static std::shared_ptr<PopupGpu> Find(HMONITOR monitor);

private:
    std::mutex windowsLock_;
    std::set<HWND> windows_;
};

// Lives inside one rendering session, after successful capture and renderer
// setup. A display switch, exception or device reset retires it automatically.
class PopupGpuSession {
public:
    PopupGpuSession(HMONITOR monitor, const winrt::com_ptr<ID3D11Device>& device);
    ~PopupGpuSession();
    PopupGpuSession(const PopupGpuSession&) = delete;
    PopupGpuSession& operator=(const PopupGpuSession&) = delete;

    std::unique_lock<std::mutex> BeginFrame() const;

private:
    std::shared_ptr<PopupGpu> gpu_;
};

} // namespace atrium
