#include "GraphicsDevice.h"

#include <string>
#include <utility>

#include "../Core/Log.h"

namespace MuDX::Graphics {

GraphicsDevice::~GraphicsDevice() {
    ReleaseRenderTargets();
    if (m_context) {
        m_context->ClearState();
    }
}

bool GraphicsDevice::Initialize(HWND hwnd, std::uint32_t width, std::uint32_t height,
                                int msaaSamples) {
    m_width = width;
    m_height = height;
    m_requestedMsaaSamples = NormalizeMsaaSamples(msaaSamples);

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
        Core::LogWarning("Flip swap chain failed; falling back to discard swap chain");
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

int GraphicsDevice::DetermineSampleDesc(int requestedSamples,
                                        std::uint32_t& outQuality) const {
    int samples = NormalizeMsaaSamples(requestedSamples);
    outQuality = 0;
    if (!m_device) {
        return 1;
    }
    // 色と深度の両フォーマットで対応する倍率まで下げる。
    // 品質レベル0（標準サンプル位置）を使うため、対応の有無だけを確認する。
    while (samples > 1) {
        UINT colorLevels = 0;
        UINT depthLevels = 0;
        UINT typelessDepthLevels = 0;
        const HRESULT colorHr = m_device->CheckMultisampleQualityLevels(
            DXGI_FORMAT_R8G8B8A8_UNORM, static_cast<UINT>(samples), &colorLevels);
        const HRESULT depthHr = m_device->CheckMultisampleQualityLevels(
            DXGI_FORMAT_D24_UNORM_S8_UINT, static_cast<UINT>(samples), &depthLevels);
        // 深度フォーマットでの照会結果はドライバによって型なし形式でしか
        // 返らない場合がある。どちらかで対応が確認できれば可とする
        // （実際の作成に失敗した場合は段下げ再試行で吸収する）。
        const HRESULT typelessDepthHr = m_device->CheckMultisampleQualityLevels(
            DXGI_FORMAT_R24G8_TYPELESS, static_cast<UINT>(samples), &typelessDepthLevels);
        const bool depthSupported =
            (SUCCEEDED(depthHr) && depthLevels > 0) ||
            (SUCCEEDED(typelessDepthHr) && typelessDepthLevels > 0);
        if (SUCCEEDED(colorHr) && colorLevels > 0 && depthSupported) {
            break;
        }
        samples = NextLowerMsaaSamples(samples);
    }
    return samples;
}

bool GraphicsDevice::CreateRenderTargets() {
    if (!m_device || !m_swapChain || m_width == 0 || m_height == 0) {
        m_msaaSamples = 1;
        m_renderTargetsValid = false;
        return false;
    }
    int samples = DetermineSampleDesc(m_requestedMsaaSamples, m_sampleQuality);
    // 失敗が続く間は毎フレーム再試行するため、エラーログは初回だけ出す。
    const bool logErrors = !m_renderTargetsErrorLogged;

    // 作成に失敗した場合は倍率を下げて再試行する（倍率1でも失敗したら諦める）。
    while (true) {
        m_depthTexture.Reset();
        m_depthStencilView.Reset();
        m_msaaColorTexture.Reset();
        m_msaaRenderTargetView.Reset();

        // 3D描画用の深度バッファ。MSAA時は色と同じサンプル設定にする
        // （選択輪郭のステンシルもこのMSAA深度ステンシルで動作する）。
        D3D11_TEXTURE2D_DESC depthDesc{};
        depthDesc.Width = m_width;
        depthDesc.Height = m_height;
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = 1;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = static_cast<UINT>(samples);
        depthDesc.SampleDesc.Quality = m_sampleQuality;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        HRESULT hr = m_device->CreateTexture2D(&depthDesc, nullptr, &m_depthTexture);
        if (SUCCEEDED(hr)) {
            hr = m_device->CreateDepthStencilView(m_depthTexture.Get(), nullptr,
                                                  &m_depthStencilView);
        }
        if (FAILED(hr)) {
            if (logErrors) {
                Core::LogError("CreateTexture2D (depth) failed");
            }
            if (samples <= 1) {
                // 1倍でも作れない場合は無効状態にする。古い実効倍率を
                // 残すと描画先の実態と食い違うため、倍率も1へ落とす。
                // 次の BeginFrame で再作成を試みて回復できる。
                m_depthTexture.Reset();
                m_depthStencilView.Reset();
                m_msaaColorTexture.Reset();
                m_msaaRenderTargetView.Reset();
                m_renderTargetView.Reset();
                m_msaaSamples = 1;
                m_sampleQuality = 0;
                m_renderTargetsValid = false;
                m_renderTargetsErrorLogged = true;
                return false;
            }
            samples = NextLowerMsaaSamples(samples);
            continue;
        }

        if (samples > 1) {
            // MSAA描画先。Present前にバックバッファへ解決する。
            D3D11_TEXTURE2D_DESC colorDesc{};
            colorDesc.Width = m_width;
            colorDesc.Height = m_height;
            colorDesc.MipLevels = 1;
            colorDesc.ArraySize = 1;
            colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            colorDesc.SampleDesc.Count = static_cast<UINT>(samples);
            colorDesc.SampleDesc.Quality = m_sampleQuality;
            colorDesc.Usage = D3D11_USAGE_DEFAULT;
            colorDesc.BindFlags = D3D11_BIND_RENDER_TARGET;

            hr = m_device->CreateTexture2D(&colorDesc, nullptr, &m_msaaColorTexture);
            if (SUCCEEDED(hr)) {
                hr = m_device->CreateRenderTargetView(m_msaaColorTexture.Get(), nullptr,
                                                      &m_msaaRenderTargetView);
            }
            if (FAILED(hr)) {
                if (logErrors) {
                    Core::LogError("CreateTexture2D (MSAA render target) failed");
                }
                samples = NextLowerMsaaSamples(samples);
                continue;
            }
        }
        break;
    }

    m_msaaSamples = samples;
    if (m_msaaSamples != m_requestedMsaaSamples && logErrors) {
        Core::LogWarning("MSAA samples reduced to " + std::to_string(m_msaaSamples) +
                      " (requested " + std::to_string(m_requestedMsaaSamples) + ")");
    }

    // 描画ターゲット（バックバッファ）はフレームごとに取得する。
    // バックバッファを取得できなければ描画先として使えないため無効とする。
    m_renderTargetsValid = AcquireCurrentRenderTarget();
    m_renderTargetsErrorLogged = !m_renderTargetsValid;
    return m_renderTargetsValid;
}

bool GraphicsDevice::SetMsaaSamples(int msaaSamples) {
    const int requested = NormalizeMsaaSamples(msaaSamples);
    if (requested == m_requestedMsaaSamples && m_renderTargetsValid) {
        return true;
    }
    m_requestedMsaaSamples = requested;
    if (!m_device || !m_swapChain) {
        return true; // 初期化前は要求だけ覚えておく
    }
    ReleaseRenderTargets();
    if (!CreateRenderTargets()) {
        // フレーム途中で作り直しに失敗した場合は、そのフレームを表示しない。
        m_frameValid = false;
        return false;
    }
    // フレーム途中の作り直しでは新しい描画先が未クリアになるため、
    // BeginFrame のクリア色で塗り直す。
    ReclearCurrentTargetsIfInFrame();
    return true;
}

bool GraphicsDevice::AcquireCurrentRenderTarget() {
    if (!m_device || !m_context || !m_swapChain) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        if (!m_renderTargetErrorLogged) {
            Core::LogError("SwapChain GetBuffer failed");
            m_renderTargetErrorLogged = true;
        }
        return false;
    }

    m_currentBackBuffer = backBuffer;

    // バッファごとに作ったビューを再利用する（バッファは2枚で交互に入れ替わる）。
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> backBufferView;
    for (const RenderTargetEntry& entry : m_renderTargetCache) {
        if (entry.texture.Get() == backBuffer.Get()) {
            backBufferView = entry.view;
            break;
        }
    }
    if (!backBufferView) {
        hr = m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &backBufferView);
        if (FAILED(hr)) {
            if (!m_renderTargetErrorLogged) {
                Core::LogError("CreateRenderTargetView failed");
                m_renderTargetErrorLogged = true;
            }
            return false;
        }
        m_renderTargetCache.push_back(RenderTargetEntry{backBuffer, backBufferView});
    }

    // MSAA有効時はMSAAテクスチャへ描き、EndFrameでバックバッファへ解決する。
    m_renderTargetView =
        (m_msaaSamples > 1 && m_msaaRenderTargetView) ? m_msaaRenderTargetView : backBufferView;
    BindRenderTarget();
    m_renderTargetErrorLogged = false;
    return true;
}

void GraphicsDevice::BindRenderTarget() {
    if (!m_context) {
        return;
    }
    m_context->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), m_depthStencilView.Get());
    // 描画先のサンプル数を記録する（MSAAテクスチャへ描いている場合のみ倍率が効く）。
    m_boundSampleCount = (m_msaaSamples > 1 && m_msaaRenderTargetView &&
                          m_renderTargetView.Get() == m_msaaRenderTargetView.Get())
                             ? m_msaaSamples
                             : 1;

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(m_width);
    viewport.Height = static_cast<float>(m_height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &viewport);
}

void GraphicsDevice::ClearCurrentTargets(const Core::Color& clearColor) {
    if (!m_context) {
        return;
    }
    // ビューが無い描画先はクリアしない（nullビューへの呼び出しを防ぐ）。
    if (m_renderTargetView) {
        const float color[4] = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
        m_context->ClearRenderTargetView(m_renderTargetView.Get(), color);
    }
    if (m_depthStencilView) {
        m_context->ClearDepthStencilView(
            m_depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    }
}

void GraphicsDevice::ReclearCurrentTargetsIfInFrame() {
    if (!m_frameValid) {
        return;
    }
    ClearCurrentTargets(m_frameClearColor);
}

void GraphicsDevice::ReleaseRenderTargets() {
    if (m_context) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    m_renderTargetView.Reset();
    m_msaaRenderTargetView.Reset();
    m_msaaColorTexture.Reset();
    m_currentBackBuffer.Reset();
    // キャッシュがバックバッファへの参照を持つため、ResizeBuffers の前に手放す。
    m_renderTargetCache.clear();
    m_depthStencilView.Reset();
    m_depthTexture.Reset();
    m_renderTargetsValid = false;
    m_boundSampleCount = 1;
}

void GraphicsDevice::Resize(std::uint32_t width, std::uint32_t height) {
    if (!m_swapChain || width == 0 || height == 0) {
        return;
    }
    if (width == m_width && height == m_height) {
        if (m_renderTargetsValid) {
            return;
        }
        // サイズは同じだが描画ターゲットが無効な場合は作り直しだけ試みる。
        if (CreateRenderTargets()) {
            ReclearCurrentTargetsIfInFrame();
        } else {
            m_frameValid = false;
        }
        return;
    }

    const std::uint32_t oldWidth = m_width;
    const std::uint32_t oldHeight = m_height;

    // バックバッファへの参照をすべて手放してからサイズを変更する。
    // m_width / m_height の更新は ResizeBuffers の成功後に行う
    // （失敗時に実態と食い違うサイズが残らないようにする）。
    ReleaseRenderTargets();
    HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (SUCCEEDED(hr)) {
        m_width = width;
        m_height = height;
        if (CreateRenderTargets()) {
            ReclearCurrentTargetsIfInFrame();
        } else {
            m_frameValid = false;
        }
        return;
    }

    Core::LogError("SwapChain ResizeBuffers failed");
    // 旧サイズで復旧を試みる。旧サイズも作れなければ描画ターゲット無効とし、
    // 次の BeginFrame で再作成を試みて回復できるようにする。
    if (oldWidth != 0 && oldHeight != 0) {
        hr = m_swapChain->ResizeBuffers(0, oldWidth, oldHeight, DXGI_FORMAT_UNKNOWN, 0);
        if (SUCCEEDED(hr) && CreateRenderTargets()) {
            ReclearCurrentTargetsIfInFrame();
            return;
        }
    }
    m_renderTargetsValid = false;
    m_msaaSamples = 1;
    m_frameValid = false;
}

void GraphicsDevice::BeginFrame(const Core::Color& clearColor) {
    m_frameClearColor = clearColor;
    m_frameValid = false;
    if (!m_device || !m_context || !m_swapChain) {
        return;
    }
    // 描画ターゲットが無効なら再作成を試みる。失敗したフレームでは
    // クリア等の描画呼び出しを一切行わない（nullビューへの到達を防ぐ）。
    if (!m_renderTargetsValid) {
        if (!CreateRenderTargets()) {
            return;
        }
    } else {
        // フリップモデルでは Present のたびにバックバッファが入れ替わる。
        // 初期化時に取得したビューを使い続けると、表示されていないバッファへ
        // 描き続けて画面が真っ黒になるため、フレームごとに取得し直す。
        if (!AcquireCurrentRenderTarget()) {
            m_renderTargetsValid = false;
            if (!CreateRenderTargets()) {
                return;
            }
        }
    }
    if (!m_renderTargetView || !m_depthStencilView) {
        m_renderTargetsValid = false;
        return;
    }
    m_frameValid = true;
    ClearCurrentTargets(clearColor);
}

void GraphicsDevice::EndFrame(bool vsync) {
    // 無効なフレームでは解決も表示もしない。
    if (!m_frameValid || !m_context || !m_swapChain) {
        m_frameValid = false;
        return;
    }
    m_frameValid = false;
    // MSAA描画結果をPresent前にバックバッファへ解決する。
    // 解決先と描画先のバインド競合を避けるため、先に出力先を外す。
    if (m_msaaSamples > 1 && m_msaaColorTexture && m_currentBackBuffer) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_context->ResolveSubresource(m_currentBackBuffer.Get(), 0, m_msaaColorTexture.Get(), 0,
                                      DXGI_FORMAT_R8G8B8A8_UNORM);
        m_boundSampleCount = 1;
    }
    m_swapChain->Present(vsync ? 1 : 0, 0);
}

bool GraphicsDevice::CreateRenderTarget(RenderTarget& target, std::uint32_t width,
                                        std::uint32_t height) {
    if (!m_device || width == 0 || height == 0) {
        return false;
    }
    const int desiredSamples = m_msaaSamples;
    const bool targetUsable = target.renderTargetView && target.depthStencilView &&
                              target.shaderResourceView && target.width == width &&
                              target.height == height;

    // 同じ条件で失敗済みの場合は再試行しない（毎フレームの作り直しと
    // ログ連発を防ぐ）。旧ターゲットがそのまま使える場合は成功として扱い、
    // 使えない場合は失敗のまま旧ターゲットを保持する。
    if (target.failedSamples != 0 && target.failedWidth == width &&
        target.failedHeight == height && target.failedSamples == desiredSamples) {
        return targetUsable;
    }
    // 既に要求どおりのターゲットがある場合は作り直さない。
    if (targetUsable && target.sampleCount == desiredSamples) {
        return true;
    }

    // ローカルに構築し、成功したときだけ target へ差し替える
    // （失敗時に旧ターゲットが壊れないようにする）。
    RenderTarget fresh;

    // 表示用テクスチャ（非MSAA）。MSAA有効時は解決先、無効時はそのまま描画先になる。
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

    HRESULT hr = m_device->CreateTexture2D(&colorDesc, nullptr, &fresh.texture);
    if (SUCCEEDED(hr)) {
        hr = m_device->CreateShaderResourceView(fresh.texture.Get(), nullptr,
                                                &fresh.shaderResourceView);
    }
    if (FAILED(hr)) {
        Core::LogError("CreateTexture2D (render target) failed");
        target.failedWidth = width;
        target.failedHeight = height;
        target.failedSamples = desiredSamples;
        return false;
    }

    // MSAA色または深度の作成に失敗したら、そのターゲットだけ倍率を
    // 下げて再試行する（倍率1でも失敗したら失敗条件を記録する）。
    int samples = desiredSamples;
    while (true) {
        fresh.msaaTexture.Reset();
        fresh.depthTexture.Reset();
        fresh.renderTargetView.Reset();
        fresh.depthStencilView.Reset();

        if (samples > 1) {
            // MSAA描画先。表示用テクスチャへ解決してからSRVとして使う
            // （MSAAテクスチャはSRVとして直接読めない）。
            D3D11_TEXTURE2D_DESC msaaDesc = colorDesc;
            msaaDesc.SampleDesc.Count = static_cast<UINT>(samples);
            msaaDesc.SampleDesc.Quality = m_sampleQuality;
            msaaDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            hr = m_device->CreateTexture2D(&msaaDesc, nullptr, &fresh.msaaTexture);
            if (SUCCEEDED(hr)) {
                hr = m_device->CreateRenderTargetView(fresh.msaaTexture.Get(), nullptr,
                                                      &fresh.renderTargetView);
            }
        } else {
            hr = m_device->CreateRenderTargetView(fresh.texture.Get(), nullptr,
                                                  &fresh.renderTargetView);
        }
        if (FAILED(hr)) {
            Core::LogError("CreateTexture2D (MSAA render target) failed");
            if (samples <= 1) {
                target.failedWidth = width;
                target.failedHeight = height;
                target.failedSamples = desiredSamples;
                return false;
            }
            samples = NextLowerMsaaSamples(samples);
            continue;
        }

        // 専用の深度バッファ（色と同じサンプル設定にする）。
        D3D11_TEXTURE2D_DESC depthDesc{};
        depthDesc.Width = width;
        depthDesc.Height = height;
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = 1;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = static_cast<UINT>(samples);
        depthDesc.SampleDesc.Quality = m_sampleQuality;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        hr = m_device->CreateTexture2D(&depthDesc, nullptr, &fresh.depthTexture);
        if (SUCCEEDED(hr)) {
            hr = m_device->CreateDepthStencilView(fresh.depthTexture.Get(), nullptr,
                                                  &fresh.depthStencilView);
        }
        if (FAILED(hr)) {
            Core::LogError("CreateTexture2D (render target depth) failed");
            if (samples <= 1) {
                target.failedWidth = width;
                target.failedHeight = height;
                target.failedSamples = desiredSamples;
                return false;
            }
            samples = NextLowerMsaaSamples(samples);
            continue;
        }
        break;
    }

    fresh.width = width;
    fresh.height = height;
    fresh.sampleCount = samples;
    fresh.sampleQuality = m_sampleQuality;
    if (samples != desiredSamples) {
        // 段下げで成功した条件を記録し、次回以降は作り直しを繰り返さない。
        fresh.failedWidth = width;
        fresh.failedHeight = height;
        fresh.failedSamples = desiredSamples;
        Core::LogWarning("Render target MSAA samples reduced to " + std::to_string(samples) +
                      " (requested " + std::to_string(desiredSamples) + ")");
    }
    target = std::move(fresh);
    return true;
}

void GraphicsDevice::ResolveRenderTarget(RenderTarget& target) {
    if (!m_context || target.sampleCount <= 1 || !target.msaaTexture || !target.texture) {
        return;
    }
    // 解決先がSRVとしてバインドされていると競合するため、出力先とSRVを外してから解決する。
    ID3D11ShaderResourceView* nullView = nullptr;
    m_context->PSSetShaderResources(0, 1, &nullView);
    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    m_boundSampleCount = 1;
    m_context->ResolveSubresource(target.texture.Get(), 0, target.msaaTexture.Get(), 0,
                                  DXGI_FORMAT_R8G8B8A8_UNORM);
}

void GraphicsDevice::BindRenderTarget(RenderTarget& target) {
    if (!m_context) {
        return;
    }
    // 表示用に使っているテクスチャを描画先にするため、SRVのバインドを外しておく。
    ID3D11ShaderResourceView* nullView = nullptr;
    m_context->PSSetShaderResources(0, 1, &nullView);
    m_context->OMSetRenderTargets(1, target.renderTargetView.GetAddressOf(),
                                  target.depthStencilView.Get());
    m_boundSampleCount = target.renderTargetView ? target.sampleCount : 1;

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
    if (!m_context) {
        return;
    }
    // ビューが無い描画先はクリアしない（nullビューへの呼び出しを防ぐ）。
    if (target.renderTargetView) {
        const float color[4] = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
        m_context->ClearRenderTargetView(target.renderTargetView.Get(), color);
    }
    if (target.depthStencilView) {
        m_context->ClearDepthStencilView(
            target.depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    }
}

void GraphicsDevice::BindBackBuffer() {
    if (!m_renderTargetsValid) {
        // 無効な場合は再作成を試みる（成功すればバックバッファがバインドされる）。
        CreateRenderTargets();
        return;
    }
    AcquireCurrentRenderTarget();
}

void GraphicsDevice::ClearStencil() {
    if (!m_context) {
        return;
    }
    ID3D11DepthStencilView* depthStencilView = nullptr;
    m_context->OMGetRenderTargets(0, nullptr, &depthStencilView);
    if (depthStencilView) {
        m_context->ClearDepthStencilView(depthStencilView, D3D11_CLEAR_STENCIL, 1.0f, 0);
        depthStencilView->Release();
    }
}

} // namespace MuDX::Graphics
