#pragma once

#include <functional>
#include <string>

#include "../Core/Math.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Platform/Audio.h"
#include "../Platform/Input.h"
#include "../Platform/Window.h"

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
};

// ウィンドウとグラフィックスデバイスを所有し、ゲームループを回す。
// 更新は固定タイムステップ、描画はフレームごとに1回実行される。
class Engine {
public:
    using UpdateCallback = std::function<void(float deltaTime)>;
    using RenderCallback = std::function<void()>;

    bool Initialize(const EngineConfig& config);
    int Run(const UpdateCallback& update, const RenderCallback& render);

    // 次のフレームでゲームループを終了するよう要求する。
    void RequestExit() { m_exitRequested = true; }

    Graphics::GraphicsDevice& GetGraphics() { return m_graphics; }
    Platform::Window& GetWindow() { return m_window; }
    Platform::Input& GetInput() { return m_input; }
    Platform::AudioPlayer& GetAudio() { return m_audio; }

    // 直近の描画速度（0.5秒ごとに更新）。FPS表示などに使う。
    float GetFps() const { return m_fps; }
    float GetFrameTimeMs() const { return m_frameTimeMs; }

private:
    EngineConfig m_config;
    bool m_exitRequested = false;
    Platform::Window m_window;
    Platform::Input m_input;
    Platform::AudioPlayer m_audio;
    Graphics::GraphicsDevice m_graphics;
    float m_fps = 0.0f;
    float m_frameTimeMs = 0.0f;
};

} // namespace MuDX::Engine
