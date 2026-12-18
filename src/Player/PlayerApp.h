#pragma once

#include <string>

#include "../Engine/Engine.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"
#include "../Engine/ScreenUi.h"
#include "../Engine/ScriptSystem.h"

namespace MuDX::Player {

// ビルドされたゲームを実行するプレイヤー。
// 実行ファイルと同じ場所の project.json（プロジェクト形式）または scene.json を読み込み、
// メインカメラ視点で描画する。スクリプトからのシーン遷移にも対応する。Escで終了。
class PlayerApp {
public:
    // baseDirectory: アセット解決の基準フォルダ（プロジェクトルート）。
    // startScene: 基準フォルダからの相対パス。titleOverride が空ならシーン名をタイトルにする。
    bool Initialize(Engine::Engine& engine, const std::wstring& baseDirectory,
                    const std::string& startScene, const std::string& titleOverride);
    void Update(float deltaTime);
    // フレーム単位の処理（画面固定UIのボタン判定とクリック通知）。
    void FrameUpdate(float deltaTime);
    void Render();

private:
    // 相対パスのシーンを読み込み、スクリプトを開始する。失敗時は false。
    bool LoadScene(const std::string& relativePath);

    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::ScriptSystem m_scriptSystem;
    Engine::ParticleSystem m_particleSystem;
    Engine::AnimationSystem m_animationSystem;
    Engine::ScreenUiSystem m_screenUi;
    std::wstring m_baseDirectory;
    std::string m_currentScenePath;
};

} // namespace MuDX::Player
