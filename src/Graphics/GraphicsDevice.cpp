#include "GraphicsDevice.h"

#include "../Core/Log.h"

namespace MuDX::Graphics {

GraphicsDevice::~GraphicsDevice() {
    ReleaseRenderTargets();
    if (m_context) {
        m_context->ClearState();
    }
}

bool GraphicsDevice::Initialize(HWND hwnd, std::uint32_t width, std::uint32_t height) {
    m_width = width;
    m_height = height;

    // フリップモデル（バッファ2枚）を使う。旧来の DISCARD（1枚）と違い、
    // 描画済みフレームが表示待ちで滞留しにくく、入力から表示までの遅れが小さい。
    DXGI_SWAP_CHAIN_DESC swapChainDesc{};
    swapChainDesc.BufferCount = 2;
    swapChainDesc.BufferDesc.Width = width;
    swapChainDesc.BufferDesc.Height = height;
    swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapChainDesc.BufferDesc.RefreshRate.Numerator = 60;
    swapChainDesc.BufferDesc.RefreshRate.Denominator = 1;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.OutputWindow = hwnd;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.SampleDesc.Quality = 0;
    swapChainDesc.Windowed = TRUE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    UINT deviceFlags = 0;
#ifdef _DEBUG
    // Debug構成ではDirectXのデバッグレイヤーを有効にし、警告を出力ウィンドウで確認できるようにする。
    deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    const D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    D3D_FEATURE_LEVEL featureLevel{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        deviceFlags,
        featureLevels,
        static_cast<UINT>(std::size(featureLevels)),
        D3D11_SDK_VERSION,
        &swapChainDesc,
        &m_swapChain,
        &m_device,
        &featureLevel,
        &m_context);

    if (FAILED(hr)) {
        // フリップモデルが使えない古い環境では、従来方式で作り直す。
        Core::LogInfo("Flip swap chain failed; falling back to discard swap chain");
        swapChainDesc.BufferCount = 1;
        swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            deviceFlags,
            featureLevels,
            static_cast<UINT>(std::size(featureLevels)),
            D3D11_SDK_VERSION,
            &swapChainDesc,
            &m_swapChain,
            &m_device,
            &featureLevel,
            &m_context);
        if (FAILED(hr)) {
            Core::LogError("D3D11CreateDeviceAndSwapChain failed");
            return false;
        }
    }

    // 表示待ちフレームを1枚までに制限し、入力の遅れを抑える。
    Microsoft::WRL::ComPtr<IDXGIDevice1> dxgiDevice;
    if (SUCCEEDED(m_device.As(&dxgiDevice))) {
        dxgiDevice->SetMaximumFrameLatency(1);
    }

    // Alt+Enter による全画面切り替えは当面無効化する。サイズ管理はエンジン側で行う。
    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    if (SUCCEEDED(m_swapChain->GetParent(IID_PPV_ARGS(&factory)))) {
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    return CreateRenderTargets();
}

bool GraphicsDevice::CreateRenderTargets() {
    // 3D描画用の深度バッファ（M1以降で使う）。
    D3D11_TEXTURE2D_DESC depthDesc{};
    depthDesc.Width = m_width;
    depthDesc.Height = m_height;
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.SampleDesc.Quality = 0;
    depthDesc.Usage = D3D11_USAGE_DEFAULT;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthBuffer;
    HRESULT hr = m_device->CreateTexture2D(&depthDesc, nullptr, &depthBuffer);
    if (FAILED(hr)) {
        Core::LogError("CreateTexture2D (depth) failed");
        return false;
    }

    hr = m_device->CreateDepthStencilView(depthBuffer.Get(), nullptr, &m_depthStencilView);
    if (FAILED(hr)) {
        Core::LogError("CreateDepthStencilView failed");
        return false;
    }

    // 描画ターゲット（バックバッファ）はフレームごとに取得する。
    return AcquireCurrentRenderTarget();
}

bool GraphicsDevice::AcquireCurrentRenderTarget() {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        if (!m_renderTargetErrorLogged) {
            Core::LogError("SwapChain GetBuffer failed");
            m_renderTargetErrorLogged = true;
        }
        return false;
    }

    // バッファごとに作ったビューを再利用する（バッファは2枚で交互に入れ替わる）。
    for (const RenderTargetEntry& entry : m_renderTargetCache) {
        if (entry.texture.Get() == backBuffer.Get()) {
            m_renderTargetView = entry.view;
            BindRenderTarget();
            m_renderTargetErrorLogged = false;
            return true;
        }
    }

    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    hr = m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &view);
    if (FAILED(hr)) {
        if (!m_renderTargetErrorLogged) {
            Core::LogError("CreateRenderTargetView failed");
            m_renderTargetErrorLogged = true;
        }
        return false;
    }

    m_renderTargetCache.push_back(RenderTargetEntry{backBuffer, view});
    m_renderTargetView = view;
    BindRenderTarget();
    m_renderTargetErrorLogged = false;
    return true;
}

void GraphicsDevice::BindRenderTarget() {
    m_context->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), m_depthStencilView.Get());

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(m_width);
    viewport.Height = static_cast<float>(m_height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &viewport);
}

void GraphicsDevice::ReleaseRenderTargets() {
    if (m_context) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    m_renderTargetView.Reset();
    // キャッシュがバックバッファへの参照を持つため、ResizeBuffers の前に手放す。
    m_renderTargetCache.clear();
    m_depthStencilView.Reset();
}

void GraphicsDevice::Resize(std::uint32_t width, std::uint32_t height) {
    if (!m_swapChain || width == 0 || height == 0) {
        return;
    }
    if (width == m_width && height == m_height) {
        return;
    }

    m_width = width;
    m_height = height;

    // バックバッファへの参照をすべて手放してからサイズを変更する。
    ReleaseRenderTargets();
    HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        Core::LogError("SwapChain ResizeBuffers failed");
        return;
    }
    CreateRenderTargets();
}

void GraphicsDevice::BeginFrame(const Core::Color& clearColor) {
    // フリップモデルでは Present のたびにバックバッファが入れ替わる。
    // 初期化時に取得したビューを使い続けると、表示されていないバッファへ
    // 描き続けて画面が真っ黒になるため、フレームごとに取得し直す。
    if (!AcquireCurrentRenderTarget()) {
        return;
    }
    const float color[4] = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
    m_context->ClearRenderTargetView(m_renderTargetView.Get(), color);
    m_context->ClearDepthStencilView(
        m_depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
}

void GraphicsDevice::EndFrame(bool vsync) {
    m_swapChain->Present(vsync ? 1 : 0, 0);
}

bool GraphicsDevice::CreateRenderTarget(RenderTarget& target, std::uint32_t width,
                                        std::uint32_t height) {
    if (width == 0 || height == 0) {
        return false;
    }
    target = RenderTarget{};

    // 色テクスチャ: 描画先（RTV）と表示用（SRV）の両方に使う。
    D3D11_TEXTURE2D_DESC colorDesc{};
    colorDesc.Width = width;
    colorDesc.Height = height;
    colorDesc.MipLevels = 1;
    colorDesc.ArraySize = 1;
    colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    colorDesc.SampleDesc.Count = 1;
    colorDesc.SampleDesc.Quality = 0;
    colorDesc.Usage = D3D11_USAGE_DEFAULT;
    colorDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = m_device->CreateTexture2D(&colorDesc, nullptr, &target.texture);
    if (FAILED(hr)) {
        Core::LogError("CreateTexture2D (render target) failed");
        return false;
    }
    hr = m_device->CreateRenderTargetView(target.texture.Get(), nullptr,
                                          &target.renderTargetView);
    if (FAILED(hr)) {
        Core::LogError("CreateRenderTargetView (render target) failed");
        return false;
    }
    hr = m_device->CreateShaderResourceView(target.texture.Get(), nullptr,
                                            &target.shaderResourceView);
    if (FAILED(hr)) {
        Core::LogError("CreateShaderResourceView (render target) failed");
        return false;
    }

    // 専用の深度バッファ。
    D3D11_TEXTURE2D_DESC depthDesc{};
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.SampleDesc.Quality = 0;
    depthDesc.Usage = D3D11_USAGE_DEFAULT;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthBuffer;
    hr = m_device->CreateTexture2D(&depthDesc, nullptr, &depthBuffer);
    if (FAILED(hr)) {
        Core::LogError("CreateTexture2D (render target depth) failed");
        return false;
    }
    hr = m_device->CreateDepthStencilView(depthBuffer.Get(), nullptr, &target.depthStencilView);
    if (FAILED(hr)) {
        Core::LogError("CreateDepthStencilView (render target) failed");
        return false;
    }

    target.width = width;
    target.height = height;
    return true;
}

void GraphicsDevice::BindRenderTarget(RenderTarget& target) {
    // 表示用に使っているテクスチャを描画先にするため、SRVのバインドを外しておく。
    ID3D11ShaderResourceView* nullView = nullptr;
    m_context->PSSetShaderResources(0, 1, &nullView);
    m_context->OMSetRenderTargets(1, target.renderTargetView.GetAddressOf(),
                                  target.depthStencilView.Get());

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(target.width);
    viewport.Height = static_cast<float>(target.height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &viewport);
}

void GraphicsDevice::ClearRenderTarget(RenderTarget& target, const Core::Color& clearColor) {
    const float color[4] = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
    m_context->ClearRenderTargetView(target.renderTargetView.Get(), color);
    m_context->ClearDepthStencilView(
        target.depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
}

void GraphicsDevice::BindBackBuffer() {
    AcquireCurrentRenderTarget();
}

void GraphicsDevice::ClearStencil() {
    ID3D11DepthStencilView* depthStencilView = nullptr;
    m_context->OMGetRenderTargets(0, nullptr, &depthStencilView);
    if (depthStencilView) {
        m_context->ClearDepthStencilView(depthStencilView, D3D11_CLEAR_STENCIL, 1.0f, 0);
        depthStencilView->Release();
    }
}

} // namespace MuDX::Graphics
