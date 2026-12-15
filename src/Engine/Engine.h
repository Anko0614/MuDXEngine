#pragma once

#include <functional>
#include <string>

#include "../Core/Math.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Platform/Window.h"

namespace MuDX::Engine {

struct EngineConfig {
    std::wstring title = L"MuDXEngine";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    Core::Color clearColor{0.08f, 0.10f, 0.16f, 1.0f};
    float fixedDeltaTime = 1.0f / 60.0f;
};

// Owns the window and graphics device and runs the game loop.
// Update runs on a fixed timestep; Render runs once per frame.
class Engine {
public:
    using UpdateCallback = std::function<void(float deltaTime)>;
    using RenderCallback = std::function<void()>;

    bool Initialize(const EngineConfig& config);
    int Run(const UpdateCallback& update, const RenderCallback& render);

    Graphics::GraphicsDevice& GetGraphics() { return m_graphics; }
    Platform::Window& GetWindow() { return m_window; }

private:
    EngineConfig m_config;
    Platform::Window m_window;
    Graphics::GraphicsDevice m_graphics;
};

} // namespace MuDX::Engine
