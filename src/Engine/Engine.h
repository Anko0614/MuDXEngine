#pragma once

#include <functional>
#include <string>

#include "../Core/Math.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Platform/Input.h"
#include "../Platform/Window.h"
#include "AudioSystem.h"
#include "SimulationClock.h"

namespace MuDX::Engine {

struct EngineConfig {
    std::wstring title = L"MuDXEngine";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    Core::Color clearColor{0.08f, 0.10f, 0.16f, 1.0f};
    // 更新処理の固定タイムステップ（既定は60Hz）。
    float fixedDeltaTime = 1.0f / 60.0f;
    // Escキーで自動終了するか。メニューへ戻るなどEscを自前で使いたい場合は false にする。
    bool exitOnEscape = true;
    // 垂直同期。フリップモデル＋最大フレーム遅延1と組み合わせることで、
    // 同期を保ちながら入力から表示までの遅れを小さくする。
    bool vsync = true;
    // MSAA倍率（1: 無効 / 2 / 4 / 8）。非対応環境では自動で下がる。
    int msaaSamples = 4;
};

// ウィンドウとグラフィックスデバイスを所有し、ゲームループを回す。
// 更新は固定タイムステップ、描画はフレームごとに1回実行される。
class Engine {
public:
    using UpdateCallback = std::function<void(float deltaTime)>;
    using RenderCallback = std::function<void()>;
    // 描画フレームごとにちょうど1回呼ばれる処理。入力の確定直後に実行されるため、
    // カメラ操作やUIなど「今フレームの入力」に反応する処理はこちらに書く。
    // 固定タイムステップの Update は、フレームにより0回または複数回呼ばれるため、
    // クリックやマウス移動量のようなフレーム単位の入力を扱う場所には向かない。
    using FrameUpdateCallback = std::function<void(float frameDeltaTime)>;
    // メインウィンドウのPresent直後に呼ばれる処理。
    // エディタのマルチビューポート（プラットフォームウィンドウの描画）のように、
    // メインの表示が終わってから行う必要がある処理に使う。
    using AfterPresentCallback = std::function<void()>;

    bool Initialize(const EngineConfig& config);
    int Run(const UpdateCallback& update, const RenderCallback& render,
            const FrameUpdateCallback& frameUpdate = nullptr,
            const AfterPresentCallback& afterPresent = nullptr);

    // 次のフレームでゲームループを終了するよう要求する。
    void RequestExit() { m_exitRequested = true; }

    Graphics::GraphicsDevice& GetGraphics() { return m_graphics; }
    // フレーム開始時のクリア色（ポストプロセスの背景色に使う）。
    Core::Color GetClearColor() const { return m_config.clearColor; }
    AudioSystem& GetAudio() { return m_audio; }
    Platform::Window& GetWindow() { return m_window; }
    Platform::Input& GetInput() { return m_input; }

    // 直近の描画速度（0.5秒ごとに更新）。FPS表示などに使う。
    float GetFps() const { return m_fps; }
    float GetFrameTimeMs() const { return m_frameTimeMs; }
    // 今フレームの実経過時間（秒）。フレーム単位の処理で使う。
    float GetFrameDeltaTime() const { return m_frameDeltaTime; }

    // 一時停止・コマ送り・時間倍率（エディタのPlay制御用）。
    // 既定は一時停止なし・倍率1.0で、Playerでは従来どおりに動く。
    void SetPaused(bool paused) { m_clock.SetPaused(paused); }
    bool IsPaused() const { return m_clock.IsPaused(); }
    // 一時停止中に固定ステップを1回だけ進めるよう要求する。
    void RequestStep() { m_clock.RequestStep(); }
    void SetTimeScale(float timeScale) { m_clock.SetTimeScale(timeScale); }
    float GetTimeScale() const { return m_clock.GetTimeScale(); }
    // 蓄積時間とコマ送り要求を捨てる（Play開始・終了時に呼ぶ）。
    void ResetSimulationClock() { m_clock.Reset(); }
    // 今フレームの残り固定ステップを実行しないよう要求する。
    // シーン遷移を消費したステップから呼び、遷移先シーンが同フレームで
    // 進んでしまわないようにする。
    void StopRemainingStepsThisFrame() { m_stopStepsThisFrame = true; }
    // 今フレームでシミュレーションが進んだ時間（秒）。
    // フレーム単位で進むシステム（アニメーション・パーティクル）はこちらを使う。
    // 一時停止中はコマ送り分だけ、通常時は実経過時間×倍率になる。
    float GetFrameSimulationTime() const { return m_frameSimulationTime; }
    // 今フレームで実行される固定ステップ数。
    int GetFrameStepCount() const { return m_frameStepCount; }

private:
    EngineConfig m_config;
    bool m_exitRequested = false;
    Platform::Window m_window;
    Platform::Input m_input;
    Graphics::GraphicsDevice m_graphics;
    AudioSystem m_audio;
    SimulationClock m_clock;
    float m_fps = 0.0f;
    float m_frameTimeMs = 0.0f;
    float m_frameDeltaTime = 0.0f;
    float m_frameSimulationTime = 0.0f;
    int m_frameStepCount = 0;
    bool m_stopStepsThisFrame = false; // 遷移消費時に残りステップを止める
};

} // namespace MuDX::Engine
