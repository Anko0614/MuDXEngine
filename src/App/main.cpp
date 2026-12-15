#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "BreakoutScene.h"

// M4a: ブロック崩し。
// マウス / 左右キーでパドル操作、スペースキーで発射、Esc で終了。
int main() {
    MuDX::Engine::EngineConfig config;
    config.title = L"MuDXEngine - Breakout";
    config.width = 1280;
    config.height = 720;
    config.clearColor = {0.05f, 0.06f, 0.10f, 1.0f};

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        return 1;
    }

    MuDX::App::BreakoutScene scene;
    if (!scene.Initialize(engine.GetGraphics(), engine.GetInput())) {
        MuDX::Core::LogError("Scene initialization failed");
        return 1;
    }

    return engine.Run(
        [&scene](float deltaTime) { scene.Update(deltaTime); },
        [&scene]() { scene.Render(); });
}
