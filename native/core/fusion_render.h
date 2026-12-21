#pragma once
// A development-only smoke test. Read only the control centre's own swap
// chain, never the desktop, a monitor or another application's window.
#include "app_launch.h"
#include <d3d11.h>
#include <wincodec.h>
#include <filesystem>
#include <winrt/base.h>

namespace atrium {
inline bool SaveFusionFrame(IDXGISwapChain1* swap, unsigned page)
{
    winrt::com_ptr<ID3D11Texture2D> src, readback;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(src.put())))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    src->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || !desc.Width || !desc.Height) return false;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = desc.MiscFlags = 0;
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> ctx;
    src->GetDevice(device.put());
    device->GetImmediateContext(ctx.put());
    if (FAILED(device->CreateTexture2D(&desc, nullptr, readback.put()))) return false;
    ctx->CopyResource(readback.get(), src.get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(ctx->Map(readback.get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    const auto dst = std::filesystem::path(ExeDir()) / (page ? L"microphone.png" : L"playback.png");
    winrt::com_ptr<IWICImagingFactory> factory;
    winrt::com_ptr<IWICStream> stream;
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    winrt::com_ptr<IWICBitmap> bitmap;
    WICPixelFormatGUID pixel = GUID_WICPixelFormat32bppBGRA;
    const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()))) &&
        SUCCEEDED(factory->CreateBitmapFromMemory(desc.Width, desc.Height, GUID_WICPixelFormat32bppPBGRA,
                  map.RowPitch, map.RowPitch*desc.Height, static_cast<BYTE*>(map.pData), bitmap.put())) &&
        SUCCEEDED(factory->CreateStream(stream.put())) &&
        SUCCEEDED(stream->InitializeFromFilename(dst.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) &&
        SUCCEEDED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(frame.put(), nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(desc.Width, desc.Height)) && SUCCEEDED(frame->SetPixelFormat(&pixel)) &&
        SUCCEEDED(frame->WriteSource(bitmap.get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    ctx->Unmap(readback.get(), 0);
    return ok;
}
}
