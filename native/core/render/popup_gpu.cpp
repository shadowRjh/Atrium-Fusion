#include "render/popup_gpu.h"

#include <map>

namespace atrium {
namespace {
std::mutex devicesLock;
std::map<HMONITOR, std::weak_ptr<PopupGpu>> devices;
}

PopupGpuSession::PopupGpuSession(HMONITOR monitor, const winrt::com_ptr<ID3D11Device>& device)
{
    if (!monitor || !device || (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED))
        return;
    // The Dock enables this at device creation for Windows Graphics Capture.
    const auto mt = device.try_as<ID3D11Multithread>();
    if (!mt || !mt->GetMultithreadProtected() || FAILED(device->GetDeviceRemovedReason()))
        return;
    gpu_ = std::make_shared<PopupGpu>();
    gpu_->device = device;
    gpu_->monitor = monitor;
    std::lock_guard guard(devicesLock);
    auto& slot = devices[monitor];
    if (auto retiring = slot.lock())
        retiring->Retire();
    slot = gpu_;
}

PopupGpuSession::~PopupGpuSession()
{
    if (!gpu_)
        return;
    gpu_->Retire();
    {
        std::lock_guard guard(devicesLock);
        auto it = devices.find(gpu_->monitor);
        if (it != devices.end() && it->second.lock() == gpu_)
            devices.erase(it);
    }
    // Drain a frame already in progress before the render objects unwind.
    std::lock_guard drain(gpu_->frame);
}

std::shared_ptr<PopupGpu> PopupGpu::Find(HMONITOR monitor)
{
    std::lock_guard guard(devicesLock);
    const auto it = devices.find(monitor);
    auto gpu = it == devices.end() ? nullptr : it->second.lock();
    return gpu && gpu->active ? gpu : nullptr;
}

std::unique_lock<std::mutex> PopupGpuSession::BeginFrame() const
{
    if (!gpu_)
        return {};
    return std::unique_lock(gpu_->frame);
}

} // namespace atrium
