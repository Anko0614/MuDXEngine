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

    while (m_window.ProcessMessages()) {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
            break;
        }
        if (m_window.IsMinimized()) {
            Sleep(16);
            previousTime = Clock::now();
            continue;
        }

        const auto currentTime = Clock::now();
        float frameTime = std::chrono::duration<float>(currentTime - previousTime).count();
        previousTime = currentTime;

        // Clamp long frames (e.g. after dragging the window) to avoid a spiral of death.
        if (frameTime > 0.25f) {
            frameTime = 0.25f;
        }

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
