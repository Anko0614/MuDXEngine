#pragma once

#include <cstdint>
#include <string>

#include "../Engine/Camera.h"
#include "../Engine/Engine.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"

namespace MuDX::Editor {

// MuDXエディタ本体。Dear ImGui で Hierarchy / Inspector / Console パネルを表示し、
// シーンを編集・保存・再生・ビルドできる。
// 操作: 右マウスドラッグで視点回転（WASD/QEで移動）、ホイールで前後移動、
// 左クリックでエンティティ選択。
class EditorScene {
public:
    EditorScene() = default;
    ~EditorScene();

    EditorScene(const EditorScene&) = delete;
    EditorScene& operator=(const EditorScene&) = delete;

    bool Initialize(Engine::Engine& engine);
    void Update(float deltaTime);
    void Render();

private:
    void BuildDefaultDockLayout(unsigned int dockspaceId);
    void DrawMenuBar();
    void DrawHierarchyPanel();
    void DrawHierarchyNode(Engine::Entity& entity);
    void DrawInspectorPanel();
    void DrawConsolePanel();
    void DrawResultPopup();

    void UpdateEditorCamera(float deltaTime);
    void PickEntityAtMouse();
    void UpdateWindowTitle();

    void NewScene();
    void OpenScene();
    void SaveScene(bool saveAs);
    void BuildGame();
    void StartPlay();
    void StopPlay();
    void ShowResult(const std::string& title, const std::string& message);

    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::Camera m_editorCamera;

    bool m_initialized = false;
    bool m_playing = false;
    bool m_dockLayoutBuilt = false;
    std::uint32_t m_selectedId = 0;

    std::wstring m_scenePath;   // 空なら未保存
    std::string m_savedJson;    // 保存時点のシリアライズ（未保存変更の検出用）
    std::string m_playSnapshot; // Play開始時点のスナップショット
    std::string m_lastTitle;

    bool m_popupRequested = false;
    std::string m_popupTitle;
    std::string m_popupMessage;
};

} // namespace MuDX::Editor
