#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "Game.h"

// メニューから2つのゲーム（ブロック崩し / コイン集め）とエディタを選べる。
// 効果音とBGM（コード生成）、FPS表示（F1キー）、ミュート（Mキー）付き。
int main() {
    MuDX::Engine::EngineConfig config;
    config.title = L"MuDXEngine";
    config.width = 1280;
    config.height = 720;
    config.clearColor = {0.05f, 0.06f, 0.10f, 1.0f};
    config.exitOnEscape = false; // Escはメニュー遷移に使う

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        return 1;
    }

    MuDX::App::Game game;
    if (!game.Initialize(engine)) {
        MuDX::Core::LogError("Game initialization failed");
        return 1;
    }

    return engine.Run(
        [&game](float deltaTime) { game.Update(deltaTime); },
        [&game]() { game.Render(); });
}
