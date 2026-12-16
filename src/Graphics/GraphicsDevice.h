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
#include "MsaaSettings.h"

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

    // msaaSamples は 1（無効）/ 2 / 4 / 8。不正値は近い対応値へ丸め、
    // ハードウェアが対応しない倍率は自動で下げる。
    bool Initialize(HWND hwnd, std::uint32_t width, std::uint32_t height, int msaaSamples = 4);
    void Resize(std::uint32_t width, std::uint32_t height);
    // MSAA倍率を実行時に変更する（描画ターゲットを作り直す）。
    bool SetMsaaSamples(int msaaSamples);
    // 実際に使われているMSAA倍率（フォールバック後）。
    int GetMsaaSamples() const { return m_msaaSamples; }

    // フレーム開始: 画面と深度バッファをクリアする。
    void BeginFrame(const Core::Color& clearColor);
    // フレーム終了: バックバッファを画面に表示する。
    void EndFrame(bool vsync = true);

    // オフスクリーン描画ターゲット（エディタのViewport表示などに使う）。
    // MSAA有効時はMSAAテクスチャへ描き、解決先の色テクスチャを表示用に使う。
    // renderTargetView は描画先（MSAA有効時はMSAAテクスチャのビュー）。
    struct RenderTarget {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture; // 解決先・表示用（非MSAA）
        Microsoft::WRL::ComPtr<ID3D11Texture2D> msaaTexture;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> depthTexture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shaderResourceView;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthStencilView;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        int sampleCount = 1;
        std::uint32_t sampleQuality = 0;
    };

    // 指定サイズの描画ターゲットを作る（既存のものは置き換える）。
    bool CreateRenderTarget(RenderTarget& target, std::uint32_t width, std::uint32_t height);
    // MSAA描画結果を表示用テクスチャへ解決する（倍率1では何もしない）。
    // SRVとして使う前に必ず呼ぶこと。
    void ResolveRenderTarget(RenderTarget& target);
    // 描画ターゲットを現在の出力先にする（ビューポートも合わせる）。
    void BindRenderTarget(RenderTarget& target);
    // 描画ターゲットをクリアする（色と深度）。
    void ClearRenderTarget(RenderTarget& target, const Core::Color& clearColor);
    // 出力先をバックバッファに戻す。
    void BindBackBuffer();
    // 現在バインド中の深度ステンシルのステンシルだけをクリアする。
    void ClearStencil();

    ID3D11Device* GetDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetContext() const { return m_context.Get(); }
    std::uint32_t GetWidth() const { return m_width; }
    std::uint32_t GetHeight() const { return m_height; }

private:
    bool CreateRenderTargets();
    void ReleaseRenderTargets();
    // 要求倍率から、色・深度の両フォーマットで使えるサンプル設定を求める。
    // 戻り値は実際に使う倍率。非対応の倍率は1段ずつ下げる。
    int DetermineSampleDesc(int requestedSamples, std::uint32_t& outQuality) const;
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
    // 現在の描画先（MSAA有効時はMSAAテクスチャ、無効時はバックバッファ）。
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_renderTargetView;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_depthStencilView;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_depthTexture;
    // MSAA描画先と、解決先の現在のバックバッファ。
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_msaaColorTexture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_msaaRenderTargetView;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_currentBackBuffer;
    std::vector<RenderTargetEntry> m_renderTargetCache;
    bool m_renderTargetErrorLogged = false;

    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    int m_requestedMsaaSamples = 4;
    int m_msaaSamples = 1; // 実際に使われている倍率（フォールバック後）
    std::uint32_t m_sampleQuality = 0;
};

} // namespace MuDX::Graphics
