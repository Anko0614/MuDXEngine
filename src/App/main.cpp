#include "../Core/Log.h"
#include "../Engine/Engine.h"

// M0: open a window and clear the screen every frame.
// Update/Render are intentionally empty until M1 (triangle) and M2 (sprites).
int main() {
    MuDX::Engine::EngineConfig config;
    config.title = L"MuDXEngine";
    config.width = 1280;
    config.height = 720;
    config.clearColor = {0.08f, 0.10f, 0.16f, 1.0f};

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        return 1;
    }

    return engine.Run(
        [](float /*deltaTime*/) {
            // Fixed-step update (60 Hz). Game logic goes here from M2 onward.
        },
        []() {
            // Rendering goes here from M1 onward. M0 only clears the screen.
        });
}
