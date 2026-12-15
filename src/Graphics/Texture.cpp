#include "Texture.h"

#include <vector>

#include <wincodec.h>

#include "../Core/Log.h"

#pragma comment(lib, "windowscodecs.lib")

namespace MuDX::Graphics {

bool Texture::CreateFromPixels(ID3D11Device* device, const std::uint8_t* rgbaPixels,
                               std::uint32_t width, std::uint32_t height) {
    m_width = width;
    m_height = height;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = rgbaPixels;
    initData.SysMemPitch = width * 4;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = device->CreateTexture2D(&desc, &initData, &texture);
    if (FAILED(hr)) {
        Core::LogError("CreateTexture2D (texture) failed");
        return false;
    }

    hr = device->CreateShaderResourceView(texture.Get(), nullptr, &m_view);
    if (FAILED(hr)) {
        Core::LogError("CreateShaderResourceView failed");
        return false;
    }
    return true;
}

bool Texture::LoadFromFile(ID3D11Device* device, const std::wstring& path) {
    // WIC（Windows Imaging Component）で画像を読み込み、RGBA 32bit へ変換する。
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninitialize = SUCCEEDED(hrCo);

    bool succeeded = false;
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&factory));
        if (FAILED(hr)) {
            Core::LogError("CoCreateInstance (WIC factory) failed");
        } else {
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
            hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnDemand, &decoder);
            if (FAILED(hr)) {
                Core::LogError("WIC CreateDecoderFromFilename failed");
            } else {
                Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
                hr = decoder->GetFrame(0, &frame);
                if (SUCCEEDED(hr)) {
                    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
                    hr = factory->CreateFormatConverter(&converter);
                    if (SUCCEEDED(hr)) {
                        hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                                   WICBitmapPaletteTypeCustom);
                    }
                    if (SUCCEEDED(hr)) {
                        UINT width = 0;
                        UINT height = 0;
                        converter->GetSize(&width, &height);
                        std::vector<std::uint8_t> pixels(static_cast<size_t>(width) * height * 4);
                        hr = converter->CopyPixels(nullptr, width * 4,
                                                   static_cast<UINT>(pixels.size()), pixels.data());
                        if (SUCCEEDED(hr)) {
                            succeeded = CreateFromPixels(device, pixels.data(), width, height);
                        } else {
                            Core::LogError("WIC CopyPixels failed");
                        }
                    } else {
                        Core::LogError("WIC format conversion failed");
                    }
                } else {
                    Core::LogError("WIC GetFrame failed");
                }
            }
        }
    }

    if (needUninitialize) {
        CoUninitialize();
    }
    return succeeded;
}

} // namespace MuDX::Graphics
