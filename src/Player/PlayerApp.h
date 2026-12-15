#pragma once

#include <string>

#include "../Engine/Engine.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"
#include "../Engine/ScriptSystem.h"

namespace MuDX::Player {

// ビルドされたゲームを実行するプレイヤー。
// 実行ファイルと同じ場所の scene.json（または引数で指定されたシーン）を読み込み、
// メインカメラ視点で描画する。Escで終了。
class PlayerApp {
public:
    bool Initialize(Engine::Engine& engine, const std::wstring& scenePath);
    void Update(float deltaTime);
    void Render();

private:
    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::ScriptSystem m_scriptSystem;
};

} // namespace MuDX::Player
