#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "CubeScene.h"

// M3: 回転する立方体と3Dカメラ。
// WASD で移動、矢印キー / マウスドラッグで視点回転、Q/E で上下移動、Esc で終了。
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

    MuDX::App::CubeScene scene;
    if (!scene.Initialize(engine.GetGraphics(), engine.GetInput())) {
        MuDX::Core::LogError("Scene initialization failed");
        return 1;
    }

    return engine.Run(
        [&scene](float deltaTime) { scene.Update(deltaTime); },
        [&scene]() { scene.Render(); });
}
