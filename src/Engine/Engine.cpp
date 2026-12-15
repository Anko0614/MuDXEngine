#include "Engine.h"

#include <chrono>

#include "../Core/Log.h"

namespace MuDX::Engine {

bool Engine::Initialize(const EngineConfig& config) {
    m_config = config;

    Platform::WindowConfig windowConfig;
    windowConfig.title = config.title;
    windowConfig.width = config.width;
    windowConfig.height = config.height;

    if (!m_window.Create(windowConfig)) {
        return false;
    }

    if (!m_graphics.Initialize(m_window.GetHandle(), config.width, config.height)) {
        return false;
    }

    m_input.Initialize(m_window.GetHandle());

    // 音声は初期化に失敗しても無音で続行する（音声デバイスがない環境向け）。
    if (!m_audio.Initialize()) {
        Core::LogInfo("Audio unavailable; continuing without sound");
    }

    // ウィンドウのリサイズに合わせて描画ターゲットを作り直す。
    m_window.SetResizeCallback([this](std::uint32_t width, std::uint32_t height) {
        m_graphics.Resize(width, height);
    });

    Core::LogInfo("MuDXEngine initialized");
    return true;
}

int Engine::Run(const UpdateCallback& update, const RenderCallback& render) {
    using Clock = std::chrono::steady_clock;

    auto previousTime = Clock::now();
    float accumulator = 0.0f;
    float fpsElapsed = 0.0f;
    int fpsFrames = 0;

    while (m_window.ProcessMessages()) {
        // 入力状態をフレームの最初に取り込む。「押された瞬間」の判定はこのフレーム内で有効。
        m_input.Update();

        if (m_exitRequested) {
            break;
        }
        if (m_config.exitOnEscape && m_input.IsKeyDown(Platform::Key::Escape)) {
            break;
        }
        if (m_window.IsMinimized()) {
            // 最小化中は描画せず、短く待ってCPUを無駄遣いしない。
            Sleep(16);
            previousTime = Clock::now();
            continue;
        }

        const auto currentTime = Clock::now();
        float frameTime = std::chrono::duration<float>(currentTime - previousTime).count();
        previousTime = currentTime;

        // FPS計測（0.5秒ごとに平均を更新する）。
        fpsElapsed += frameTime;
        ++fpsFrames;
        if (fpsElapsed >= 0.5f) {
            m_fps = static_cast<float>(fpsFrames) / fpsElapsed;
            m_frameTimeMs = fpsElapsed / static_cast<float>(fpsFrames) * 1000.0f;
            fpsElapsed = 0.0f;
            fpsFrames = 0;
        }

        // ウィンドウドラッグ後などの長いフレームは上限で切り、更新が雪だるま式に増えるのを防ぐ。
        if (frameTime > 0.25f) {
            frameTime = 0.25f;
        }

        // 固定タイムステップで更新を進める。描画の速さにゲームの速度が引きずられない。
        accumulator += frameTime;
        while (accumulator >= m_config.fixedDeltaTime) {
            if (update) {
                update(m_config.fixedDeltaTime);
            }
            accumulator -= m_config.fixedDeltaTime;
        }

        m_graphics.BeginFrame(m_config.clearColor);
        if (render) {
            render();
        }
        m_graphics.EndFrame(true);
    }

    Core::LogInfo("MuDXEngine shutting down");
    return 0;
}

} // namespace MuDX::Engine
