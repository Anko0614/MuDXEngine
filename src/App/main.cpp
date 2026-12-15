#include "../Core/Log.h"
#include "../Engine/Engine.h"

// M0: ウィンドウを開き、毎フレーム画面をクリアする。
// 更新と描画の中身は M1（三角形）と M2（スプライト）で追加する。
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
            // 固定タイムステップ（60Hz）の更新処理。ゲームロジックは M2 以降で書く。
        },
        []() {
            // 描画処理は M1 以降で書く。M0 では画面クリアのみ。
        });
}
