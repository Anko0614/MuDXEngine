#pragma once

#include <cstdint>

#include "../Engine/Camera.h"
#include "../Engine/Engine.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"

namespace MuDX::App {

// E0a: エディタ画面。Dear ImGui で Hierarchy / Inspector / Console パネルを表示し、
// シーンのエンティティを編集できる。Viewport はウィンドウ中央に3D描画する。
// 操作: 右マウスドラッグで視点回転（WASD/QEで移動）、ホイールで前後移動。
class EditorScene {
public:
    EditorScene() = default;
    ~EditorScene();

    EditorScene(const EditorScene&) = delete;
    EditorScene& operator=(const EditorScene&) = delete;

    bool Initialize(Engine::Engine& engine);
    void SetActive(bool active);
    void Update(float deltaTime);
    void Render();

    // ImGuiがキーボード入力を受け付けているか（Escでメニューへ戻る判定に使う）。
    bool WantsKeyboardCapture() const { return m_wantsKeyboardCapture; }
    // メニューバーの「Back to Menu」が押されたら true を返してフラグを消す。
    bool ConsumeBackToMenuRequest();

private:
    void BuildDefaultDockLayout(unsigned int dockspaceId);
    void DrawMenuBar();
    void DrawHierarchyPanel();
    void DrawHierarchyNode(Engine::Entity& entity);
    void DrawInspectorPanel();
    void DrawConsolePanel();
    void UpdateEditorCamera(float deltaTime);

    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::Camera m_editorCamera;

    bool m_initialized = false;
    bool m_active = false;
    bool m_wantsKeyboardCapture = false;
    bool m_backToMenuRequested = false;
    bool m_dockLayoutBuilt = false;
    std::uint32_t m_selectedId = 0;
};

} // namespace MuDX::App
