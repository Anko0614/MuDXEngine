#include "Engine.h"

#include <chrono>

#include "../Core/Log.h"

namespace MuDX::Engine {

bool Engine::Initialize(const EngineConfig& config) {
    m_config = config;
    m_clock.SetFixedDeltaTime(config.fixedDeltaTime);

    Platform::WindowConfig windowConfig;
    windowConfig.title = config.title;
    windowConfig.width = config.width;
    windowConfig.height = config.height;

    if (!m_window.Create(windowConfig)) {
        return false;
    }

    if (!m_graphics.Initialize(m_window.GetHandle(), config.width, config.height,
                               config.msaaSamples)) {
        return false;
    }

    m_audio.Initialize(); // 失敗しても無音で続行する
    m_input.Initialize(m_window.GetHandle());
    // ウィンドウメッセージを入力状態へ反映させる。
    m_window.SetInput(&m_input);

    // ウィンドウのリサイズに合わせて描画ターゲットを作り直す。
    m_window.SetResizeCallback([this](std::uint32_t width, std::uint32_t height) {
        m_graphics.Resize(width, height);
    });

    Core::LogInfo("MuDXEngine initialized");
    return true;
}

int Engine::Run(const UpdateCallback& update, const RenderCallback& render,
                const FrameUpdateCallback& frameUpdate,
                const AfterPresentCallback& afterPresent) {
    using Clock = std::chrono::steady_clock;

    auto previousTime = Clock::now();
    float fpsElapsed = 0.0f;
    int fpsFrames = 0;

    while (m_window.ProcessMessages()) {
        if (m_exitRequested) {
            break;
        }
        if (m_window.IsMinimized()) {
            // 最小化中は更新も描画もせず、短く待ってCPUを無駄遣いしない。
            // この間の入力イベントは蓄積され、復帰後の最初のフレームで確定する。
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
        m_frameDeltaTime = frameTime;

        // 蓄積した入力イベントを今フレーム分として確定する。
        // 以降の処理はすべて同じ入力スナップショットを見る。
        m_audio.Update();
        m_input.BeginFrame();

        if (m_config.exitOnEscape && m_input.IsKeyDown(Platform::Key::Escape)) {
            break;
        }

        // このフレームで進めるシミュレーション量を先に決める。
        // 一時停止中はコマ送り要求分だけ、通常時は倍率を掛けた蓄積分だけ進む。
        // FrameUpdate 側（アニメーション・パーティクル）は GetFrameSimulationTime
        // を見て同じ量だけ進めるため、先に確定しておく。
        const bool pausedAtAdvance = m_clock.IsPaused();
        const SimulationClock::AdvanceResult advance = m_clock.Advance(frameTime);
        m_frameSimulationTime = advance.simulationTime;
        m_frameStepCount = advance.steps;
        m_stopStepsThisFrame = false;

        // 入力破棄は Advance 時点の一時停止状態で判定する。FrameUpdate 内で
        // 再開しても、一時停止中に溜まったエッジとマウス移動量は漏れない。
        // 押しっぱなしの状態（IsKeyDown）は残る。
        if (advance.discardStepInput) {
            m_input.ConsumeStepEdges();
        }

        // フレーム単位の処理（カメラ、UI、クリック選択など）。
        // 入力の確定直後にちょうど1回実行されるため、取りこぼしや二重適用がない。
        if (frameUpdate) {
            frameUpdate(frameTime);
        }

        // FrameUpdate 内で一時停止へ変わったら、このフレームのステップは
        // 実行せず入力エッジも破棄する（止めた瞬間から止まる）。
        const bool pausedInFrameUpdate = !pausedAtAdvance && m_clock.IsPaused();
        if (pausedInFrameUpdate) {
            m_input.ConsumeStepEdges();
            m_frameStepCount = 0;
        } else {
            // 固定タイムステップでシミュレーションを進める。描画の速さにゲームの速度が引きずられない。
            // ステップ用エッジは最初のステップで消費され、ステップが走らなかった
            // フレームのエッジは次フレームへ持ち越される。
            // 固定dtは時計側の値に統一する（設定値が不正でも時計の代替値と一致させる）。
            for (int step = 0; step < advance.steps; ++step) {
                if (update) {
                    update(m_clock.GetFixedDeltaTime());
                }
                m_input.ConsumeStepEdges();
                if (m_stopStepsThisFrame) {
                    // シーン遷移を消費したフレームは残りステップを実行しない
                    // （遷移先シーンが同フレームで進まないように）。
                    break;
                }
            }
        }

        m_graphics.BeginFrame(m_config.clearColor);
        if (render) {
            render();
        }
        m_graphics.EndFrame(m_config.vsync);
        // メインのPresent後に行う処理（エディタのプラットフォームウィンドウ描画など）。
        if (afterPresent) {
            afterPresent();
        }
    }

    Core::LogInfo("MuDXEngine shutting down");
    return 0;
}

} // namespace MuDX::Engine
