#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "TriangleScene.h"

// M1: 回転する三角形を描画する。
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

    MuDX::App::TriangleScene scene;
    if (!scene.Initialize(engine.GetGraphics())) {
        MuDX::Core::LogError("Scene initialization failed");
        return 1;
    }

    return engine.Run(
        [&scene](float deltaTime) { scene.Update(deltaTime); },
        [&scene]() { scene.Render(); });
}
