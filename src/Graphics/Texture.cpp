#include "Texture.h"

#include <functional>
#include <vector>

#include <wincodec.h>

#include "../Core/Log.h"
#include "../Core/ThumbnailMath.h"

#pragma comment(lib, "windowscodecs.lib")

namespace MuDX::Graphics {

void Texture::AnalyzeAlpha(const std::uint8_t* rgbaPixels, std::uint32_t width,
                           std::uint32_t height) {
    m_hasAlpha = false;
    m_midAlphaRatio = 0.0f;
    if (rgbaPixels == nullptr || width == 0 || height == 0) {
        return;
    }
    const std::size_t count = static_cast<std::size_t>(width) * height;
    std::size_t midCount = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t alpha = rgbaPixels[i * 4 + 3];
        if (alpha < 250) {
            m_hasAlpha = true;
        }
        if (alpha > 5 && alpha < 250) {
            ++midCount;
        }
    }
    m_midAlphaRatio = static_cast<float>(midCount) / static_cast<float>(count);
}

bool Texture::CreateFromPixels(ID3D11Device* device, const std::uint8_t* rgbaPixels,
                               std::uint32_t width, std::uint32_t height, bool srgb) {
    if (rgbaPixels == nullptr || !IsSupportedTextureSize(width, height)) {
        Core::LogError("CreateTexture2D (texture) failed: unsupported size");
        return false;
    }
    m_width = width;
    m_height = height;
    AnalyzeAlpha(rgbaPixels, width, height);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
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

namespace {

// WICデコーダからRGBAピクセルを取り出す共通処理（D3Dデバイスには触れない）。
// maxDimension が0より大きい場合は長辺がその値以下になるよう縮小して取り出す。
bool DecodeWithWicToPixels(const std::function<HRESULT(IWICImagingFactory*, IWICBitmapDecoder**)>&
                               createDecoder,
                           std::uint32_t maxDimension, DecodedImage& out) {
    out = DecodedImage{};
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
            hr = createDecoder(factory.Get(), &decoder);
            if (FAILED(hr)) {
                Core::LogError("WIC decoder creation failed");
            } else {
                Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
                hr = decoder->GetFrame(0, &frame);
                if (SUCCEEDED(hr)) {
                    // サムネイル用に縮小する場合は、変換前にスケーラーを挟む
                    // （大きな画像の全ピクセルをメモリへ展開しないため）。
                    Microsoft::WRL::ComPtr<IWICBitmapSource> source = frame;
                    if (maxDimension > 0) {
                        UINT frameWidth = 0;
                        UINT frameHeight = 0;
                        hr = frame->GetSize(&frameWidth, &frameHeight);
                        // 元画像が異常に巨大な場合は、縮小デコードでも
                        // コーデック側の確保が膨らむため読み込まない。
                        // 上限は16384x16384相当（256Mピクセル）。現実のパノラマ
                        // 画像（16Kまで）はカバーし、それを超える異常な画像で
                        // デコードが長時間メインスレッドを占有するのを防ぐ。
                        if (SUCCEEDED(hr) &&
                            static_cast<std::uint64_t>(frameWidth) * frameHeight >
                                (256ull * 1024 * 1024)) {
                            Core::LogError("WIC image size is not supported");
                            hr = E_FAIL;
                        }
                        if (SUCCEEDED(hr)) {
                            const Core::ThumbnailSize target = Core::ComputeThumbnailDimensions(
                                frameWidth, frameHeight, maxDimension);
                            if (target.width != frameWidth || target.height != frameHeight) {
                                Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
                                hr = factory->CreateBitmapScaler(&scaler);
                                if (SUCCEEDED(hr)) {
                                    // 巨大画像へのFant補間は処理が重いため、
                                    // 元画像が大きい場合は高速なLinear補間を使う。
                                    const std::uint64_t sourcePixels =
                                        static_cast<std::uint64_t>(frameWidth) * frameHeight;
                                    const WICBitmapInterpolationMode interpolation =
                                        sourcePixels > (16ull * 1024 * 1024)
                                            ? WICBitmapInterpolationModeLinear
                                            : WICBitmapInterpolationModeFant;
                                    hr = scaler->Initialize(frame.Get(), target.width,
                                                            target.height, interpolation);
                                }
                                if (SUCCEEDED(hr)) {
                                    source = scaler;
                                }
                            }
                        }
                    }
                    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
                    if (SUCCEEDED(hr)) {
                        hr = factory->CreateFormatConverter(&converter);
                    }
                    if (SUCCEEDED(hr)) {
                        hr = converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                                   WICBitmapPaletteTypeCustom);
                    }
                    if (SUCCEEDED(hr)) {
                        UINT width = 0;
                        UINT height = 0;
                        converter->GetSize(&width, &height);
                        // 壊れた画像の巨大寸法で巨大な配列確保を試みない。
                        if (!IsSupportedTextureSize(width, height)) {
                            Core::LogError("WIC image size is not supported");
                            hr = E_FAIL;
                        } else {
                            std::vector<std::uint8_t> pixels(
                                static_cast<size_t>(width) * height * 4);
                            hr = converter->CopyPixels(nullptr, width * 4,
                                                       static_cast<UINT>(pixels.size()),
                                                       pixels.data());
                            if (SUCCEEDED(hr)) {
                                out.rgbaPixels = std::move(pixels);
                                out.width = width;
                                out.height = height;
                                succeeded = true;
                            } else {
                                Core::LogError("WIC CopyPixels failed");
                            }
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

} // namespace

bool DecodeImageFile(const std::wstring& path, std::uint32_t maxDimension, DecodedImage& out) {
    return DecodeWithWicToPixels(
        [&path](IWICImagingFactory* factory, IWICBitmapDecoder** decoder) {
            return factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, decoder);
        },
        maxDimension, out);
}

bool DecodeImageMemory(const std::uint8_t* data, std::size_t size, DecodedImage& out) {
    if (data == nullptr || size == 0) {
        return false;
    }
    return DecodeWithWicToPixels(
        [data, size](IWICImagingFactory* factory, IWICBitmapDecoder** decoder) {
            Microsoft::WRL::ComPtr<IWICStream> stream;
            HRESULT hr = factory->CreateStream(&stream);
            if (FAILED(hr)) {
                return hr;
            }
            hr = stream->InitializeFromMemory(const_cast<BYTE*>(data),
                                              static_cast<DWORD>(size));
            if (FAILED(hr)) {
                return hr;
            }
            return factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                    WICDecodeMetadataCacheOnDemand, decoder);
        },
        0, out);
}

bool Texture::LoadFromFile(ID3D11Device* device, const std::wstring& path, bool srgb) {
    DecodedImage image;
    if (!DecodeImageFile(path, 0, image)) {
        return false;
    }
    return CreateFromPixels(device, image.rgbaPixels.data(), image.width, image.height, srgb);
}

bool Texture::LoadThumbnailFromFile(ID3D11Device* device, const std::wstring& path,
                                    std::uint32_t maxDimension, bool srgb) {
    DecodedImage image;
    if (!DecodeImageFile(path, maxDimension, image)) {
        return false;
    }
    return CreateFromPixels(device, image.rgbaPixels.data(), image.width, image.height, srgb);
}

bool Texture::LoadFromMemory(ID3D11Device* device, const std::uint8_t* data, std::size_t size,
                             bool srgb) {
    DecodedImage image;
    if (!DecodeImageMemory(data, size, image)) {
        return false;
    }
    return CreateFromPixels(device, image.rgbaPixels.data(), image.width, image.height, srgb);
}

} // namespace MuDX::Graphics
