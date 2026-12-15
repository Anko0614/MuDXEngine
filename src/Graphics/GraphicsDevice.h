#pragma once

#include <cstdint>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// Windows.h の min/max マクロが std::max などと衝突しないようにする。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include "../Core/Math.h"

namespace MuDX::Graphics {

// DirectX 11 のデバイス、スワップチェーン、描画ターゲットを管理する。
// DirectX固有の型は Graphics 層の中に閉じ込め、エンジンの他層には
// このクラスと Core の型だけを見せる（将来の DirectX 12 移行に備える）。
class GraphicsDevice {
public:
    GraphicsDevice() = default;
    ~GraphicsDevice();

    GraphicsDevice(const GraphicsDevice&) = delete;
    GraphicsDevice& operator=(const GraphicsDevice&) = delete;

    bool Initialize(HWND hwnd, std::uint32_t width, std::uint32_t height);
    void Resize(std::uint32_t width, std::uint32_t height);

    // フレーム開始: 画面と深度バッファをクリアする。
    void BeginFrame(const Core::Color& clearColor);
    // フレーム終了: バックバッファを画面に表示する。
    void EndFrame(bool vsync = true);

    ID3D11Device* GetDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetContext() const { return m_context.Get(); }
    std::uint32_t GetWidth() const { return m_width; }
    std::uint32_t GetHeight() const { return m_height; }

private:
    bool CreateRenderTargets();
    void ReleaseRenderTargets();
    // 現在のバックバッファを取得し、描画ターゲットとしてバインドする。
    // フリップモデルでは Present のたびにバックバッファが入れ替わるため、
    // フレームごとに呼び直す必要がある。
    bool AcquireCurrentRenderTarget();
    void BindRenderTarget();

    // バックバッファごとの描画ターゲットビューのキャッシュ。
    struct RenderTargetEntry {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    };

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_renderTargetView;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_depthStencilView;
    std::vector<RenderTargetEntry> m_renderTargetCache;
    bool m_renderTargetErrorLogged = false;

    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
};

} // namespace MuDX::Graphics
