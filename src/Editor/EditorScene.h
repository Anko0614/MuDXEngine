#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

#include "AssetTree.h"
#include "HierarchySearch.h"
#include "ThumbnailCache.h"

#include "../Engine/Camera.h"
#include "../Engine/Engine.h"
#include "../Engine/Project.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"
#include "../Engine/ScriptSystem.h"

namespace MuDX::Editor {

// MuDXエディタ本体。Dear ImGui で Hierarchy / Inspector / Viewport / Console パネルを表示し、
// シーンを編集・保存・再生・ビルドできる。シーンはレンダーターゲットへ描き、
// Viewportパネルに表示する（3D表示と2D表示を切り替えられる）。
// 操作: 右マウスドラッグで視点回転（WASD/QEで移動、Shiftで高速）、
// 中マウスドラッグで平行移動、ホイールで前後移動、左クリックでエンティティ選択。
// 2D表示ではドラッグでパン、ホイールでズームする。
// 入力処理は FrameUpdate（描画フレームごとに1回）で行い、Update は
// Play中のシーンシミュレーション（固定タイムステップ）専用にする。
class EditorScene {
public:
    EditorScene() = default;
    ~EditorScene();

    EditorScene(const EditorScene&) = delete;
    EditorScene& operator=(const EditorScene&) = delete;

    bool Initialize(Engine::Engine& engine);
    // フレーム単位の処理。ImGuiフレーム開始と入力処理（カメラ・選択・キー）を行う。
    void FrameUpdate(float deltaTime);
    // 固定タイムステップの処理。Play中のシーン更新だけを行う。
    void Update(float deltaTime);
    void Render();

private:
    void BuildDefaultDockLayout(unsigned int dockspaceId);
    void DrawMenuBar();
    void DrawHierarchyPanel();
    void DrawHierarchyNode(Engine::Entity& entity, const HierarchyFilterResult& filter);

    // Inspectorのコンポーネント欄。開閉状態は種別ごとに保持し、
    // 別のエンティティを選んでも同じ種別の開閉が維持される。
    enum class InspectorSection {
        Transform,
        MeshRenderer,
        SpriteRenderer,
        TextRenderer,
        AudioSource,
        ParticleEmitter,
        Animator,
        Light,
        Camera,
        Rotator,
        Collider,
        Rigidbody,
        Script,
        Count,
    };
    // コンポーネント欄のヘッダーを描く。開いていて本文を描くべき場合に true を返す。
    // removable の場合はヘッダー行の右端に Remove ボタンを出し、押されたら
    // removeClicked を true にして false を返す（呼び出し側でコンポーネントを外す）。
    bool DrawInspectorSection(InspectorSection section, const char* label, bool removable,
                              bool& removeClicked);
    // 作成メニューの項目を描く（parentId が0ならルートに作成）。
    void DrawCreateEntityMenuItems(std::uint32_t parentId);
    // 保留中の作成・削除を実行する（描画中のリスト変更を避けるため）。
    void ExecutePendingHierarchyAction();
    void DrawInspectorPanel();

    // 生成済みサムネイル1件（画像・フォントはTexture、モデルはレンダーターゲット）。
    struct AssetThumbnail {
        Graphics::Texture texture;
        Graphics::GraphicsDevice::RenderTarget modelTarget;
        bool useModelTarget = false;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool hasAlpha = false; // 透明部分があるか（市松背景の表示判定用）
    };

    void DrawProjectPanel();
    // アセットツリーのノードを描く（forceOpen は検索中などにフォルダを強制展開する）。
    void DrawAssetTreeNode(const AssetTreeNode& node, bool forceOpen);
    // グリッド表示: フォルダごとにタイルを並べる。
    void DrawAssetGridNode(const AssetTreeNode& node);
    // グリッド表示のタイル1件（サムネイル＋ファイル名）を描く。
    void DrawAssetTile(const AssetTreeNode& node, float tileWidth, float tileHeight,
                       float imageBoxSize);
    // ファイル行の左端に小さなサムネイル（または種類バッジ）を描く。
    void DrawAssetRowThumbnail(const AssetTreeNode& node, float size);
    // アセット1件分の共通操作（選択・ダブルクリック・ドラッグ・右クリック）を処理する。
    // 呼び出し直前に描いたアイテムに対して行う。
    void HandleAssetItemInteraction(const AssetTreeNode& node);
    // サムネイル生成待ちを少しずつ処理する（1フレームあたり最大2件、モデルは1件まで）。
    void ProcessThumbnailQueue();
    // サムネイル1件を生成する（失敗時は false）。
    bool GenerateThumbnail(const std::string& relativePath, AssetThumbnail& out);
    // 生成済みサムネイルのSRVを返す（未生成なら生成待ちへ登録して nullptr）。
    ID3D11ShaderResourceView* GetOrRequestThumbnailView(const AssetTreeNode& node,
                                                        std::uint32_t& outWidth,
                                                        std::uint32_t& outHeight,
                                                        bool& outHasAlpha);
    void DrawViewportPanel();
    void DrawConsolePanel();
    void DrawResultPopup();
    void DrawUnsavedChangesPopup();
    void DrawProjectSettingsPopup();
    void DrawGizmo();

    // 未保存変更がある場合に確認を挟むための保留アクション。
    enum class PendingAction {
        None,
        NewScene,
        NewProject,
        OpenProject,
        OpenSceneDialog,
        OpenSceneFile,
    };
    bool IsSceneDirty() const;
    void RequestAction(PendingAction action, const std::wstring& scenePath = L"");
    void ExecutePendingAction();

    void UpdateEditorCamera(float deltaTime);
    void PickEntityAtMouse();
    void UpdateWindowTitle();

    // Viewport表示用レンダーターゲットをパネルサイズに合わせる。
    void EnsureViewportRenderTarget();
    // エディタカメラのビュー/投影行列（2D表示では平行投影の正面ビュー）。
    Core::Mat4 GetEditorView() const;
    Core::Mat4 GetEditorProjection(float aspect) const;
    // マウスがViewport画像の範囲内にあるか。
    bool IsMouseInViewport() const;

    // アセット関連。
    std::wstring GetSceneDirectory() const;
    // アセット解決の基準フォルダ（プロジェクトが開いていればそのルート、なければシーンフォルダ）。
    std::wstring GetProjectDirectory() const;
    void RefreshAssetBaseDirectory();
    // 選択ファイルを取り込み、シーン基準の相対パス（UTF-8）を返す。失敗時は空。
    std::string ImportAssetFile(const std::wstring& sourcePath);
    void ApplyAssetDrop(const std::string& relativePath, bool createEntity);
    void CreateEntityFromAsset(const std::string& relativePath);
    // エンティティ用のC#スクリプト雛形を assets/ に作って割り当てる。
    void CreateScriptForEntity(Engine::Entity& entity);
    // スクリプトファイルを既定のテキストエディタで開く。
    void OpenScriptFile(const std::string& relativePath);

    void NewProject();
    void OpenProject();
    void NewScene();
    void OpenScene();
    void OpenSceneFile(const std::wstring& path);
    void SaveScene(bool saveAs);
    void BuildGame();
    // Play中にスクリプト要求でシーンを差し替える（空パスは現在のシーンの再読み込み）。
    void LoadSceneForPlay(const std::string& relativePath);
    void StartPlay();
    void StopPlay();
    void ShowResult(const std::string& title, const std::string& message);

    // Undo/Redo（シーンJSONスナップショット方式）。
    void Undo();
    void Redo();
    // 編集が確定していたら（ドラッグ中でなければ）履歴へ積む。
    void CommitUndoIfChanged();
    void ResetUndoHistory();
    void DuplicateSelected();

    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::ScriptSystem m_scriptSystem;
    Engine::ParticleSystem m_particleSystem;
    Engine::AnimationSystem m_animationSystem;
    Engine::Camera m_editorCamera;

    bool m_initialized = false;
    bool m_playing = false;
    bool m_dockLayoutBuilt = false;
    unsigned int m_dockspaceId = 0;
    std::uint32_t m_selectedId = 0;
    char m_hierarchySearchBuffer[128] = {}; // Hierarchy検索の入力
    // Hierarchyで開いているエンティティID（検索の強制展開で開閉状態を壊さないため自前で保持）。
    std::unordered_set<std::uint32_t> m_hierarchyOpenIds;
    // Inspectorで閉じているコンポーネント欄（InspectorSection の値。入っていない欄は開いている）。
    std::unordered_set<int> m_closedInspectorSections;
    int m_pendingCreateKind = -1;          // 作成する種類（-1: なし）
    std::uint32_t m_pendingCreateParent = 0;
    std::uint32_t m_pendingDeleteId = 0;   // 削除するエンティティID（0: なし）
    std::uint32_t m_pendingDuplicateId = 0;
    int m_gizmoOperation = 0; // 0:移動 1:回転 2:拡大（ImGuizmo::OPERATIONと対応）
    bool m_gizmoLocal = true; // true:ローカル軸、false:ワールド軸

    // Viewportパネル（前フレームの描画結果を入力判定に使う）。
    Graphics::GraphicsDevice::RenderTarget m_viewportTarget;
    float m_viewportPosX = 0.0f;
    float m_viewportPosY = 0.0f;
    float m_viewportWidth = 0.0f;
    float m_viewportHeight = 0.0f;
    bool m_viewportHovered = false;

    // 2D表示モードのカメラ（XY平面の中心と平行投影の半分の高さ）。
    bool m_viewport2D = false;
    Core::Vec2 m_camera2DCenter{0.0f, 0.0f};
    float m_orthoHalfHeight = 5.0f;

    std::wstring m_scenePath;   // 空なら未保存
    std::string m_savedJson;    // 保存時点のシリアライズ（未保存変更の検出用）
    std::string m_playSnapshot; // Play開始時点のスナップショット
    std::wstring m_projectPath; // project.json のパス（空ならプロジェクト未オープン）
    Engine::ProjectSettings m_projectSettings;
    std::string m_playScenePath; // Play中の現在シーン（プロジェクト基準の相対パス）

    // Undo/Redo履歴（シーンJSONのスナップショット）。
    std::vector<std::string> m_undoStack;
    std::vector<std::string> m_redoStack;
    std::string m_lastEditJson; // 最後に確定した編集状態
    std::string m_lastTitle;

    bool m_popupRequested = false;
    std::string m_popupTitle;
    std::string m_popupMessage;

    PendingAction m_pendingAction = PendingAction::None;
    std::wstring m_pendingScenePath;
    bool m_unsavedPopupRequested = false;

    // Projectパネル（アセットツリーと検索）。
    char m_assetSearchBuffer[128] = {};
    std::vector<std::string> m_cachedAssetPaths; // ツリー再構築の判定用
    AssetTreeNode m_assetTree;
    std::string m_selectedAssetPath;
    std::string m_pendingAssetPath; // 描画後に適用するアセット（空ならなし）
    bool m_pendingAssetCreate = false; // true: エンティティ作成、false: 選択中へ適用

    // Projectパネルのサムネイル表示。
    enum class AssetViewMode {
        List, // フォルダツリー＋行頭サムネイル
        Grid, // サムネイルタイルのグリッド
    };
    AssetViewMode m_assetViewMode = AssetViewMode::Grid;
    float m_thumbnailSize = 72.0f; // グリッドの画像表示枠（ピクセル）
    ThumbnailWorkQueue m_thumbnailQueue;
    std::map<std::string, AssetThumbnail> m_thumbnails;
    std::map<std::string, ThumbnailFileStamp> m_assetStamps; // 現在の更新情報

    bool m_projectSettingsRequested = false;
    std::string m_settingsName;
    int m_settingsWidth = 1280;
    int m_settingsHeight = 720;
    int m_settingsMsaaSamples = 4;
    std::string m_settingsStartScene;
};

} // namespace MuDX::Editor
