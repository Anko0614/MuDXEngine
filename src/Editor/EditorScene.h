#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "AlignmentMath.h"
#include "AssetOperations.h"
#include "AssetReferences.h"
#include "AssetTree.h"
#include "Autosave.h"
#include "AxisViews.h"
#include "CameraBookmarks.h"
#include "ConsoleLog.h"
#include "GameViewMath.h"
#include "HelpWindow.h"
#include "HierarchyDrag.h"
#include "HierarchySearch.h"
#include "ImportSettingsPanel.h"
#include "MaterialEditing.h"
#include "PlayEditCopy.h"
#include "RecentItems.h"
#include "SceneStats.h"
#include "SelectionMath.h"
#include "Shortcuts.h"
#include "ThumbnailCache.h"
#include "UndoHistory.h"
#include "UndoHistoryPanel.h"
#include "UndoLabel.h"

#include "../Engine/Camera.h"
#include "../Engine/Engine.h"
#include "../Engine/Project.h"
#include "../Engine/Scene.h"
#include "../Engine/SceneRenderer.h"
#include "../Engine/ScreenUi.h"
#include "../Engine/ScriptSystem.h"

namespace MuDX::Editor {

// MuDXエディタ本体。Dear ImGui で Hierarchy / Inspector / Scene / Game / Console パネルを表示し、
// シーンを編集・保存・再生・ビルドできる。シーンはレンダーターゲットへ描き、
// Sceneパネル（エディタカメラ、3D表示と2D表示を切り替えられる）と
// Gameパネル（メインカメラ）に表示する。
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
    // メインウィンドウのPresent直後の処理。
    // マルチビューポート有効時はプラットフォームウィンドウを描画する。
    void AfterPresent();

private:
    void BuildDefaultDockLayout(unsigned int dockspaceId);
    void DrawMenuBar();
    // 整列・等間隔配置の対象（選択ルート）のワールド境界を求める。
    // ルートとその子孫の見た目の境界をまとめ、境界が取れない場合は
    // ルートのピボット位置の点境界にする。
    AlignBounds ComputeAlignBounds(std::uint32_t rootId);
    // 整列・配置の移動量を適用する。変換できない対象がある場合は
    // シーンを変更せず false を返す。適用できたらUndo履歴へ1件積む。
    bool ApplyAlignDeltas(const std::vector<AlignItem>& items,
                          const std::vector<float>& deltas, AlignAxis axis,
                          const std::string& undoLabel);
    void DrawHierarchyPanel();
    // childrenById は表示対象の子一覧（親ID→子ID列）、entityById はID→エンティティの
    // 対応表（どちらもパネル側で一度だけ作る。行ごとに全件走査しないため）。
    void DrawHierarchyNode(
        Engine::Entity& entity, const HierarchyFilterResult& filter,
        const std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>& childrenById,
        const std::unordered_map<std::uint32_t, Engine::Entity*>& entityById);
    // Hierarchyのドラッグ並び替えの状態を更新する（ドラッグ中の判定用情報を作る）。
    void UpdateHierarchyDragState();
    // ドロップ先の表示（挿入線・ハイライト）を描く。直前に描いた行が対象。
    void DrawHierarchyDropIndicator(const HierarchyDropPlan& plan, HierarchyDropZone zone);
    // ドラッグ中のエンティティ行のドロップ受け付け（直前に描いた行が対象）。
    void HandleHierarchyEntityDropTarget(std::uint32_t targetId);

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
        Prefab,
        UiElement,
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
    // 選択アセットのインポート設定欄をInspectorへ描く（テクスチャ/モデル時のみ）。
    void DrawImportSettingsSection();
    // インポート設定を保存して再インポートする。
    void ApplyImportSettings();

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
    // グリッド表示: 現在フォルダの中身を、フォルダアイコンとファイルの
    // タイルで並べる（検索中は全体の一致一覧）。パンくずもここで描く。
    void DrawAssetGridBrowser(bool searching);
    // グリッド表示のパンくず（assets > models 等）を描く。
    // クリックで移動し、区間へのドロップでそのフォルダへ移動できる。
    void DrawAssetBreadcrumb();
    // グリッド表示のフォルダタイル1件（フォルダアイコン＋フォルダ名）を描く。
    // ダブルクリックでそのフォルダへ入る。
    void DrawAssetFolderTile(const AssetTreeNode& node, float tileWidth, float tileHeight,
                             float imageBoxSize);
    // グリッド表示のタイル1件（サムネイル＋ファイル名）を描く。
    // showPath の場合は種類ラベルの代わりに親フォルダのパスを表示する（検索中用）。
    void DrawAssetTile(const AssetTreeNode& node, float tileWidth, float tileHeight,
                       float imageBoxSize, bool showPath);
    // グリッド表示のパネル背景への操作（現在フォルダへのドロップ受け付けと
    // 新規フォルダ作成）。呼び出し直前に描いたアイテムに対して行う。
    void HandleAssetGridBackgroundInteraction(const std::string& folderPath);
    // ファイル行の左端に小さなサムネイル（または種類バッジ）を描く。
    void DrawAssetRowThumbnail(const AssetTreeNode& node, float size);
    // アセット1件分の共通操作（選択・ダブルクリック・ドラッグ・右クリック）を処理する。
    // 呼び出し直前に描いたアイテムに対して行う。
    void HandleAssetItemInteraction(const AssetTreeNode& node);
    // フォルダ1件分の操作（右クリックメニュー・ドラッグ移動・ドロップ受け付け）。
    // 呼び出し直前に描いたアイテムに対して行う。
    void HandleAssetFolderInteraction(const AssetTreeNode& node);
    // assets ルートへの操作（ドロップ受け付けと新規フォルダ作成）。
    // 呼び出し直前に描いたアイテムに対して行う。idScope はポップアップIDの分離用。
    void HandleAssetsRootInteraction(const char* idScope);
    // アセット操作のメニュー項目（Rename / Delete / New Folder）を描く。
    void DrawAssetOperationMenuItems(const std::string& path, bool isFolder);
    // 指定フォルダへ既定値のマテリアルファイルを作成し、選択状態にする。
    void CreateMaterialAsset(const std::string& folderPath);
    // アセット操作の実行文脈を組み立てる。
    AssetOperationContext MakeAssetOperationContext() const;
    // 改名・削除ダイアログを描き、実行要求があれば処理する。
    void DrawAssetOperationPopups();
    // ダイアログやドロップで要求されたアセット操作を実行する。
    void ExecutePendingAssetOperation();
    // アセット操作の結果をエディタ状態へ反映する（参照追随・キャッシュ整合）。
    void ApplyAssetOperationResult(const AssetOperationResult& result);
    // サムネイル生成待ちを少しずつ処理する（1フレームあたり最大2件、モデルは1件まで）。
    void ProcessThumbnailQueue();
    // サムネイル1件を生成する（失敗時は false）。
    // サムネイル生成の結果。Pending は非同期デコード待ちで、次フレーム以降に
    // 再試行する（失敗として確定しない）。
    enum class ThumbnailGenerateResult {
        Succeeded,
        Failed,
        Pending,
    };
    ThumbnailGenerateResult GenerateThumbnail(const std::string& relativePath,
                                              AssetThumbnail& out);
    // 生成済みサムネイルのSRVを返す（未生成なら生成待ちへ登録して nullptr）。
    ID3D11ShaderResourceView* GetOrRequestThumbnailView(const AssetTreeNode& node,
                                                        std::uint32_t& outWidth,
                                                        std::uint32_t& outHeight,
                                                        bool& outHasAlpha);
    // Sceneパネル（エディタカメラの編集用ビュー。ギズモ・ピッキング・
    // 軸ギズモ・ブックマーク・軸方向ビューはこちらに付く）。
    void DrawScenePanel();
    // Gameパネル（メインカメラのゲーム用ビュー。Play中は実行中の映像、
    // 編集時はプレビュー。ギズモや選択輪郭は出さない）。
    void DrawGamePanel();
    void DrawConsolePanel();
    // シーンの統計表示（Scene Statsパネル）。集計は指紋が変わったときだけ行う。
    void DrawSceneStatsPanel();
    // 統計を再計算する（SceneRenderer経由でメッシュ・テクスチャ情報を解決する）。
    void RefreshSceneStats();
    // アセットの参照先表示（Asset Referencesパネル）。選択中アセットが
    // どのシーン・プレハブ・エンティティで使われているかを表示する。
    void DrawAssetReferencesPanel();
    // Undo/Redo履歴の一覧表示（Undo Historyパネル）。
    void DrawUndoHistoryPanel();
    // エディタの機能一覧と説明（Helpウィンドウ）。
    void DrawHelpWindow();
    // プロジェクト内のシーン・プレハブファイルを走査し、参照インデックスを
    // 作り直す（現在のシーンのファイルは除く。メモリ上の内容で置き換える）。
    void RefreshAssetReferenceIndex();
    // 走査結果の有効性判定用の指紋（アセット一覧・ファイル更新情報・
    // 開始シーン・現在のシーンから作る）。
    std::string ComputeAssetReferenceFingerprint() const;
    // 参照先表示で「現在のシーン」とみなす相対パス（Play中は遷移先を含む）。
    std::string ReferenceCurrentScenePath() const;
    // 参照先へジャンプする（現在のシーン内は選択、他シーンは開いて選択、
    // 開始シーンはプロジェクト設定を開く）。
    void JumpToAssetReference(const AssetReferenceHit& hit);
    // シーンを開いた後に保留中の参照先選択を適用する。
    void ApplyPendingReferenceSelection(const std::wstring& openedPath);
    // ログの発生源ファイルを開く（VS Codeがあれば行ジャンプ、無ければ通常の開き方）。
    void OpenLogSource(const Core::LogEntry& entry);
    void DrawResultPopup();
    void DrawUnsavedChangesPopup();
    void DrawProjectSettingsPopup();
    // シーンの自動保存と復旧（復旧ファイルは .mudx/autosave/ 配下）。
    // 現在のシーンのプロジェクト基準相対パス（プロジェクト外・未保存は空）。
    std::string CurrentSceneRelativePath() const;
    // 自動保存のタイマーを進め、条件が揃えば復旧ファイルへ書き出す。
    void UpdateAutosave(float deltaTime);
    // 現在の編集状態を復旧ファイルへ書き出す（成功したら true）。
    bool WriteAutosaveNow();
    // 指定したシーンJSONを復旧ファイルへ書き出す（Play中の編集スナップショット用）。
    AutosaveWriteResult WriteAutosaveJson(const std::string& json);
    // 指定シーン（相対パス。空は未保存シーン）の復旧ファイルを消す。
    void DeleteAutosaveFile(const std::string& sceneRelativePath);
    // 現在のシーンの復旧ファイルを消す（通常保存・破棄・正常終了時）。
    void DeleteCurrentSceneAutosave();
    // プロジェクトオープン時に復旧ファイルを探し、候補があればダイアログを出す。
    void ScanForRecovery();
    // 復旧ダイアログを描き、選ばれた操作を実行する。
    void DrawRecoveryPopup();
    // 候補のシーンを復旧して開く（未保存状態として扱う）。
    void RecoverCandidate(std::size_t index);
    // 候補を破棄する（復旧ファイルを消す）。
    void DiscardCandidate(std::size_t index);
    // シーン切り替え時に自動保存のタイマーと前回内容を戻す。
    void ResetAutosaveState();
    void DrawGizmo();

    // 未保存変更がある場合に確認を挟むための保留アクション。
    enum class PendingAction {
        None,
        NewScene,
        NewProject,
        OpenProject,
        OpenProjectFile,
        OpenSceneDialog,
        OpenSceneFile,
    };
    bool IsSceneDirty() const;
    void RequestAction(PendingAction action, const std::wstring& scenePath = L"");
    void ExecutePendingAction();

    void UpdateEditorCamera(float deltaTime);
    // カメラブックマーク（シーンごとに .mudx/editor_views.json へ保存する）。
    // 現在のシーンの保存キー（プロジェクト基準の相対パス。未保存シーンは空）。
    std::string CurrentBookmarkSceneKey() const;
    // 現在のシーンのブックマーク（無ければ作る）。
    SceneCameraBookmarks& CurrentSceneBookmarks();
    // シーン/プロジェクト切り替え時に保存キーとファイル内容を合わせる。
    void RefreshCameraBookmarkScene();
    // ブックマークをプロジェクトの .mudx/editor_views.json へ書き出す。
    void SaveCameraBookmarks();
    // 現在のエディタカメラ状態を視点として取り出す。
    EditorViewState CaptureEditorView() const;
    // 視点をエディタカメラへ適用する。
    void ApplyEditorView(const EditorViewState& view);
    // 視点へ補間アニメーションで移動する（Play中は何もしない）。
    void GoToEditorView(const EditorViewState& view);
    // 補間の進行と中断判定（補間中に入力があったらその場で止まる）。
    void UpdateViewTransition(float deltaTime);
    // 補間を取り消す。補間途中だった場合は軸方向の表示も外す
    // （中間姿勢はどの軸方向にも合っていないため）。
    void CancelViewTransition();
    // スロット（1〜9）へ現在の視点を保存する／スロットの視点へ移動する。
    void SaveBookmarkSlot(int slot);
    void RecallBookmarkSlot(int slot);
    // 軸方向ビュー（正面・上・右など）へ注視点まわりの補間で移動する。
    // 平行投影へ切り替わり、注視点と距離は保たれる。Play中・2D表示中は何もしない。
    void GoToAxisView(AxisView view);
    // 透視投影と平行投影を切り替える（見た目の大きさが跳ばないよう換算する）。
    void ToggleEditorProjection();
    // マウスが軸ギズモの範囲内にあるか（ピッキングと競合させないため）。
    bool IsMouseOverAxisGizmo() const;
    void PickEntityAtMouse();
    void UpdateWindowTitle();

    // ショートカット判定（割り当て表経由）。キー入力待ち中と文字入力中は
    // 発火しない。文脈（編集中/Play中）と競合時の優先は ShortcutManager が決める。
    bool ShortcutPressed(const char* commandId);
    // ショートカット設定ファイルの読み込みと保存（%LOCALAPPDATA%\MuDXEditor\shortcuts.json）。
    void LoadShortcuts();
    void SaveShortcuts();

    // エディタ設定（マルチビューポート有効/無効など）の読み込みと保存
    // （%LOCALAPPDATA%\MuDXEditor\editor_settings.json）。
    void LoadEditorSettings();
    void SaveEditorSettings();

    // マルチビューポート有効時の入力取得。
    // プラットフォームウィンドウにフォーカスがある間はメインウィンドウへ
    // 入力が届かないため、ImGui側のマウス・キー状態を併用する。
    // 無効時は従来どおり Platform::Input の値をそのまま返す。
    Core::Vec2 GetEditorMousePosition() const;
    Core::Vec2 GetEditorMouseDelta() const;
    float GetEditorMouseWheel() const;
    bool IsEditorMouseDown(Platform::MouseButton button) const;
    bool IsEditorMousePressed(Platform::MouseButton button) const;
    bool IsEditorMouseReleased(Platform::MouseButton button) const;
    // 抑止・UI消費の影響を受けない物理的な押下状態（画面固定UIの判定用）。
    bool IsEditorMousePhysicallyDown(Platform::MouseButton button) const;
    bool IsEditorKeyDown(Platform::Key key) const;
    // メインウィンドウがOSフォーカスを持っているか。
    bool IsMainWindowForeground() const;
    // Play中、プラットフォームウィンドウ内のGameパネルへフォーカスがあるときに
    // ImGui側の入力をゲーム入力へ転送する（外のパネル操作は転送しない）。
    void ForwardPlatformGameInput();
    // ゲーム入力の受け付け可否を決めて Platform::Input へ反映する。
    // Gameパネルへのホバー/フォーカス（とドラッグ継続）で判定し、
    // Sceneビューや他パネルの操作がゲームへ漏れないようにする。
    void UpdateGameInputRouting();

    // 選択状態（複数選択）。末尾が主選択（Inspector・ギズモの基準）。
    std::uint32_t PrimarySelectedId() const {
        return m_selectedIds.empty() ? 0 : m_selectedIds.back();
    }
    bool IsSelected(std::uint32_t id) const {
        return std::find(m_selectedIds.begin(), m_selectedIds.end(), id) != m_selectedIds.end();
    }
    void SetSingleSelection(std::uint32_t id);
    void ClearSelection();
    void ToggleSelection(std::uint32_t id);
    // 存在しないエンティティを選択から除く。
    void PruneSelection();
    // 選択のうち、祖先に他の選択を含まないもの（変換・削除・複製を直接適用する対象）。
    std::vector<std::uint32_t> SelectionRoots() const;
    // 選択全体を削除する（子孫ごと。親子同時選択でも1回だけ消す）。
    void DeleteSelection();
    // 選択全体（子孫ごと）が画面に収まるようエディタカメラを移動する。
    void FocusSelected();
    // 選択全体のワールド境界（選択＋子孫）。選択が無ければ valid=false。
    SphereBounds ComputeSelectionBounds();
    // 選択ルートを軸方向へ整列する（境界の端・中央を全体の基準へ合わせる）。
    // 選択ルートが2個未満・Play中・変換できない親がある場合は何もしない。
    void AlignSelection(AlignAxis axis, AlignMode mode);
    // 選択ルートを軸方向へ等間隔に配置する（両端は固定、隙間を等しくする）。
    // 選択ルートが3個未満・Play中・変換できない親がある場合は何もしない。
    void DistributeSelection(AlignAxis axis);

    // Scene表示用レンダーターゲットをパネルサイズに合わせる。
    void EnsureViewportRenderTarget();
    // Game表示用レンダーターゲットを画像矩形サイズに合わせる。
    void EnsureGameRenderTarget();
    // エディタカメラのビュー/投影行列（2D表示では平行投影の正面ビュー）。
    Core::Mat4 GetEditorView() const;
    Core::Mat4 GetEditorProjection(float aspect) const;
    // Scene表示に使うビュー/投影行列（常にエディタカメラ。Play中も同じ）。
    // orthographic には平行投影かどうかを返す（ギズモ・ピッキング用）。
    void GetViewportViewProjection(float aspect, Core::Mat4& outView,
                                   Core::Mat4& outProjection, bool& outOrthographic) const;
    // Game表示に使うメインカメラのビュー/投影行列。
    // メインカメラが無い場合は false を返す。
    bool GetGameViewProjection(float aspect, Core::Mat4& outView,
                               Core::Mat4& outProjection) const;
    // Play中の選択値を編集シーンへ書き戻せるか
    // （Play開始時のシーンのままである場合だけ。遷移先シーンでは対応が取れない）。
    bool CanCopyToEditScene() const;
    // 選択エンティティの現在の値を編集シーン（Stopで復元される側）へ書き戻す。
    // 書き戻し自体はUndo可能（Stop後のCtrl+Zで書き戻し前に戻る）。
    void CopySelectionToEditScene();
    // マウスがScene画像の範囲内にあるか。
    bool IsMouseInViewport() const;
    // マウスがGame画像の範囲内にあるか。
    bool IsMouseInGameView() const;
    // Play中の画面固定UI更新（ボタン判定・入力消費・クリック通知）。
    // FrameUpdate のPlay分岐で、ピッキングより前に呼ぶ。
    void UpdateScreenUiPlay();
    // 編集モードでViewport上のUI要素を掴んだ場合に選択とドラッグを開始し、
    // ドラッグ中は offset を更新する。UI要素を掴んだ（3Dピッキングを
    // 行わない）場合は true を返す。
    bool HandleUiElementPickingAndDrag();

    // アセット関連。
    std::wstring GetSceneDirectory() const;
    // アセット解決の基準フォルダ（プロジェクトが開いていればそのルート、なければシーンフォルダ）。
    std::wstring GetProjectDirectory() const;
    void RefreshAssetBaseDirectory();
    // 選択ファイルを取り込み、シーン基準の相対パス（UTF-8）を返す。失敗時は空。
    std::string ImportAssetFile(const std::wstring& sourcePath);
    void ApplyAssetDrop(const std::string& relativePath, bool createEntity);
    void CreateEntityFromAsset(const std::string& relativePath);

    // プレハブ関連。パスはプロジェクト基準の相対パス（'/'区切り）。
    // プレハブファイルを読み込む（プロジェクトフォルダ基準）。
    // プロジェクト外へ出るパスは拒否する。
    bool LoadPrefabText(const std::string& relativePath, std::string& outText);
    // ネスト展開用のローダー（LoadPrefabText を束ねる）。
    Engine::Scene::PrefabLoader MakePrefabLoader();
    // プレハブ書き込みの結果（追随失敗の通知用）。
    struct PrefabWriteResult {
        bool written = false;
        std::string error;                          // 書き込まなかった理由（英語）
        std::vector<std::string> failedFollowers;   // 追随に失敗したインスタンス名
    };
    // プレハブJSONをファイルへ書き、他のインスタンスを追随させる。
    // 自己参照サイクルや展開不能（ネスト先欠落等）が見込まれる場合は
    // 書き込まずに失敗を返す。excludeRootId は書き込み元（追随対象外）。
    PrefabWriteResult WritePrefabAndUpdateFollowers(std::uint32_t excludeRootId,
                                                    const std::string& relativePath,
                                                    const std::string& prefabJson);
    // サブツリー内に、指定プレハブへのリンクを持つ子孫インスタンスが
    // あるか（ルート自身のリンクは保存時に外れるため数えない）。
    bool SubtreeLinksToPrefab(std::uint32_t rootId, const std::string& relativePath) const;
    // 配置先（親）が、配置するプレハブ自身のインスタンス内部かどうか。
    bool IsInsideOwnPrefabInstance(const std::string& relativePath,
                                   std::uint32_t parentId) const;
    // プレハブを配置して選択する。worldPosition を渡すとワールド座標で置く。
    void InstantiatePrefabAsset(const std::string& relativePath, std::uint32_t parentId,
                                const Core::Vec3* worldPosition = nullptr);
    // 選択ルートをプレハブとして保存し、リンクする（単一は保存ダイアログ、
    // 複数は assets/ 配下へ名前で直接保存する）。
    void CreatePrefabsFromSelection();
    // Inspectorのプレハブ操作（Apply / Revert / Unpack）の保留実行。
    void ExecutePendingPrefabAction();
    // エンティティ用のC#スクリプト雛形を assets/ に作って割り当てる。
    void CreateScriptForEntity(Engine::Entity& entity);
    // スクリプトファイルを既定のテキストエディタで開く。
    void OpenScriptFile(const std::string& relativePath);

    void NewProject();
    void OpenProject();
    // 指定した project.json のプロジェクトを開く（ダイアログ経由と
    // 最近使った一覧からの共通経路。現在のプロジェクトなら何もしない）。
    void OpenProjectFile(const std::wstring& path);
    // 最近使った一覧への記録（開く・保存の成功時に呼ぶ。記録の失敗は
    // ログのみで、開く操作自体の成否には影響させない）。
    void RecordRecentScene(const std::wstring& path);
    void RecordRecentProject(const std::wstring& path, const std::string& name);
    // Fileメニューの「Recent Scenes」「Recent Projects」サブメニュー。
    void DrawRecentScenesMenu();
    void DrawRecentProjectsMenu();
    void NewScene();
    void OpenScene();
    void OpenSceneFile(const std::wstring& path);
    void SaveScene(bool saveAs);
    void BuildGame();
    // Play中にスクリプト要求でシーンを差し替える（空パスは現在のシーンの再読み込み）。
    void LoadSceneForPlay(const std::string& relativePath);
    void StartPlay();
    void StopPlay();
    // Playの一時停止を切り替える（音声も連動する）。
    void SetPlayPaused(bool paused);
    // コマ送り: 一時停止していなければ一時停止し、固定ステップを1回分進める。
    void RequestStepFrame();
    void ShowResult(const std::string& title, const std::string& message);

    // Undo/Redo（シーンJSONスナップショット方式）。
    void Undo();
    void Redo();
    // 履歴パネルから複数段まとめて移動する（delta は負でUndo方向、正でRedo方向）。
    void JumpUndoHistory(int delta);
    // 編集が確定していたら（ドラッグ中でなければ）履歴へ積む。
    void CommitUndoIfChanged();
    // ドラッグ操作（Inspectorの数値ドラッグ・ギズモ・文字入力）が進行中か。
    // 進行中はUndo確定を待ち、シーンを書き換えるショートカットも発火させない。
    bool IsDragInteractionActive() const;
    void ResetUndoHistory();
    void DuplicateSelected();

    // 共有マテリアルアセットの編集（MaterialEditing.h のセッション）。
    // 編集は確定時にファイルへ即時保存され、Undo履歴の補助状態でも戻せる。
    void EnsureMaterialEditCallbacks();
    // マテリアルを編集対象にする（初めての場合は基準状態を全履歴へ挿入する）。
    // 読み込めない場合は false。
    bool EnsureMaterialTracked(const std::string& path, Engine::MaterialData& outCurrent);
    // 編集中プレビューを確定する（ファイル保存＋描画側プレビュー解除）。
    // 書き込みに失敗した場合は false。
    bool CommitMaterialPreview();
    // Undo/Redo時に補助状態（マテリアル内容）を適用する。
    // 書き込みに失敗した場合は false（呼び出し側はUndo自体を中止する）。
    bool ApplyMaterialAuxiliary(const std::string& auxiliary);
    // 現在の補助状態（Undo履歴へ渡す用）。
    std::string CurrentMaterialAuxiliary() const { return m_materialEdit.AuxiliaryJson(); }
    // マテリアルを現在の選択（MeshRendererを持つもの）へ割り当てる。
    void AssignMaterialToSelection(const std::string& path);
    // 現在のインライン値からマテリアルアセットを作成して割り当てる。
    void CreateMaterialFromSelection();
    // テクスチャスロット（クリック選択・ドロップ・クリア）を描く。
    // 値が変わったら true。
    bool DrawTextureSlotField(const char* id, const char* label, std::string& path,
                              const char* tooltip);

    Engine::Engine* m_engine = nullptr;
    Engine::Scene m_scene;
    Engine::SceneRenderer m_sceneRenderer;
    Engine::ScriptSystem m_scriptSystem;
    Engine::ParticleSystem m_particleSystem;
    Engine::AnimationSystem m_animationSystem;
    // アニメーションプレビューのUI側選択（保存対象外。実体は AnimationSystem）。
    std::string m_previewMotionPath;
    std::string m_previewClipName;
    bool m_previewLoop = true;
    float m_previewSpeed = 1.0f;
    // Inspectorのアニメーションプレビュー欄を描く（編集モードのみ）。
    void DrawAnimationPreviewControls(Engine::Entity& entity);
    // 選択解除・対象消失・Play開始でプレビューを止める。
    void UpdateAnimationPreviewStopConditions();
    Engine::ScreenUiSystem m_screenUi; // 画面固定UIの実行時状態（Play中のみ更新）
    Engine::Camera m_editorCamera;

    bool m_initialized = false;
    // マルチビューポート（パネルをメインウィンドウ外へ出せる）。
    // m_multiViewportSetting は保存された希望値、m_multiViewportEnabled は
    // 今回の起動で実際に有効か（切替は次回起動から反映される）。
    bool m_multiViewportSetting = true;
    bool m_multiViewportEnabled = false;
    // 最近使ったシーンとプロジェクト（editor_settings.json に保存する）。
    RecentItems m_recentItems;
    bool m_platformWindowsPending = false; // Present後に描画すべきプラットフォームウィンドウがあるか
    // プラットフォームウィンドウからの入力転送の状態。
    bool m_platformInputForwarded = false;   // 前フレームに転送していたか（解放判定用）
    bool m_platformWasMainForeground = true; // 前フレームにメインが前面だったか（移動量の二重計上防止）
    bool m_forwardedMouseDown[3] = {};       // 転送中のマウスボタン（左・右・中、ドラッグ継続用）
    // ショートカット割り当てと一覧ウィンドウの状態。
    ShortcutManager m_shortcuts;
    ShortcutWindowState m_shortcutWindowState;
    bool m_showShortcuts = false;
    // シーンの統計表示（Scene Statsパネル）。
    bool m_showSceneStats = false;
    SceneStats m_sceneStats;
    // アセットの参照先表示（Asset Referencesパネル）。
    bool m_showAssetReferences = false;
    // Undo/Redo履歴の一覧表示（Undo Historyパネル）。
    bool m_showUndoHistory = false;
    // エディタの機能一覧と説明（Helpウィンドウ）。
    bool m_showHelp = false;
    HelpWindowState m_helpWindowState;
    bool m_assetRefFocusRequested = false; // 次の描画でパネルへフォーカスを移す
    AssetReferenceIndex m_assetRefIndex;   // ファイル走査のキャッシュ
    bool m_assetRefCacheValid = false;
    std::string m_assetRefFingerprint;     // 前回走査時の指紋
    // 参照ジャンプの保留（シーンを開いた後に選択するエンティティ）。
    bool m_pendingRefSelect = false;
    std::wstring m_pendingRefScenePath;
    std::uint32_t m_pendingRefEntityId = 0;
    std::string m_pendingRefEntityName;
    std::uint64_t m_sceneStatsFingerprint = 0; // 前回集計時の指紋
    bool m_sceneStatsValid = false;
    FrameStatsAccumulator m_frameStats; // フレーム時間の実測（統計表示用）
    // フレーム間隔の実測用（エンジン側dtは0.25秒でクランプされ、
    // ヒッチの実測にならないため自前で測る）。
    std::chrono::steady_clock::time_point m_lastFrameTime{};
    bool m_hasLastFrameTime = false;
    bool m_playing = false;
    bool m_paused = false;    // Playの一時停止中か（コマ送りで1ステップずつ進める）
    float m_timeScale = 1.0f; // Playの時間倍率（0.1〜2.0）
    bool m_dockLayoutBuilt = false;
    unsigned int m_dockspaceId = 0;
    std::vector<std::uint32_t> m_selectedIds; // 選択中エンティティ（末尾が主選択）
    std::uint32_t m_selectionAnchorId = 0;    // Shift範囲選択の起点
    bool m_hierarchyFocused = false;          // Hierarchyパネルにフォーカスがあるか（Fキー用）
    std::vector<std::uint32_t> m_hierarchyDisplayOrder; // 前フレームのHierarchy表示順（範囲選択用）
    std::vector<std::uint32_t> m_hierarchyDisplayOrderBuilding; // 今フレーム構築中の表示順
    char m_hierarchySearchBuffer[128] = {}; // Hierarchy検索の入力
    // Hierarchy検索のコンポーネント条件等（セッション内のみ保持し、保存しない）。
    HierarchyFilterState m_hierarchyFilters;
    bool m_hierarchyFilterActive = false; // 今フレーム絞り込み中か（ドロップ判定用）
    // Consoleパネルの表示状態（フィルタ・検索・選択・自動スクロール）。
    ConsoleFilter m_consoleFilter;
    char m_consoleSearchBuffer[128] = {};
    std::uint64_t m_consoleSelectedSequence = 0; // 選択中ログの通し番号（0: なし）
    bool m_consoleAutoScroll = true;             // Auto Scrollチェック（明示的な有効/無効）
    bool m_consoleScrollFollowing = true;        // 末尾追従中か（スクロールで止まる）
    std::uint64_t m_consoleLastSequence = 0;     // 前フレーム時点の最新通し番号
    std::uint64_t m_consolePendingOpenSequence = 0; // 描画後に開くログの通し番号（0: なし）
    // Hierarchyで開いているエンティティID（検索の強制展開で開閉状態を壊さないため自前で保持）。
    std::unordered_set<std::uint32_t> m_hierarchyOpenIds;
    // Inspectorで閉じているコンポーネント欄（InspectorSection の値。入っていない欄は開いている）。
    std::unordered_set<int> m_closedInspectorSections;
    // Inspectorの名前欄（編集中はローカルバッファに保持し、確定時だけ改名する）。
    char m_nameEditBuffer[128] = {};
    std::uint32_t m_nameEditEntityId = 0; // バッファが対応するエンティティ
    bool m_nameEditActive = false;        // 名前欄が編集中か
    int m_pendingCreateKind = -1;          // 作成する種類（-1: なし）
    std::uint32_t m_pendingCreateParent = 0;
    std::vector<std::uint32_t> m_pendingDeleteIds;    // 削除するエンティティID（描画後に実行）
    std::vector<std::uint32_t> m_pendingDuplicateIds; // 複製するエンティティID（描画後に実行）
    bool m_pendingCreatePrefab = false;               // 選択からプレハブを作成する（描画後に実行）
    std::string m_pendingInstantiatePrefabPath;       // 配置するプレハブ（空ならなし）
    std::uint32_t m_pendingInstantiatePrefabParent = 0;
    // Hierarchyのドラッグ並び替え（描画中のリスト変更を避けるため保留する）。
    bool m_pendingHierarchyMove = false;
    std::vector<std::uint32_t> m_pendingHierarchyMoveIds;
    std::uint32_t m_pendingHierarchyMoveParent = 0;
    std::uint32_t m_pendingHierarchyMoveBefore = 0; // 0: その親の子どもの末尾
    // ドラッグ並び替えの進行中状態（判定用情報はフレームごとに作り直す）。
    std::vector<HierarchyDragEntityInfo> m_hierarchyDragInfos;
    std::vector<std::uint32_t> m_hierarchyDragIds; // 実際に動かす対象（ルートのみ）
    bool m_hierarchyDragCanceled = false;          // Escで取り消されたか
    // 選択済み行の押下で単一化を保留しているエンティティID（0: なし）。
    // ドラッグ開始で破棄し、ドラッグせず離したら単一化する（複数選択ドラッグ用）。
    std::uint32_t m_hierarchyPendingCollapseId = 0;
    // Inspectorのプレハブ操作（描画中のエンティティ差し替えを避けるため保留する）。
    enum class PrefabAction { None, Apply, Revert, Unpack };
    PrefabAction m_pendingPrefabAction = PrefabAction::None;
    std::uint32_t m_pendingPrefabRootId = 0;
    int m_gizmoOperation = 0; // 0:移動 1:回転 2:拡大（ImGuizmo::OPERATIONと対応）
    bool m_gizmoLocal = true; // true:ローカル軸、false:ワールド軸

    // スナップ設定（エディタ内に保持し、シーンJSONには含めない）。
    bool m_snapEnabled = false;
    float m_snapMove = 0.25f;       // 移動の刻み
    float m_snapRotateDegrees = 15.0f; // 回転の刻み（度）
    float m_snapScale = 0.1f;       // 拡縮の刻み

    // ギズモドラッグ中の状態。ドラッグ開始時のピボットと各対象のワールド行列を
    // 保持し、現在のピボットとの差分を適用する（グループ変換とスナップのため）。
    bool m_gizmoDragging = false;
    Core::Mat4 m_gizmoPivotStart = Core::Mat4Identity();
    Core::Mat4 m_gizmoPivotCurrent = Core::Mat4Identity();
    std::vector<std::pair<std::uint32_t, Core::Mat4>> m_gizmoStartWorlds;

    // Sceneパネル（前フレームの描画結果を入力判定に使う）。
    Graphics::GraphicsDevice::RenderTarget m_viewportTarget;
    float m_viewportPosX = 0.0f;
    float m_viewportPosY = 0.0f;
    float m_viewportWidth = 0.0f;
    float m_viewportHeight = 0.0f;
    bool m_viewportHovered = false;
    bool m_viewportFocused = false; // Sceneパネルにフォーカスがあるか
    bool m_sceneViewVisible = true; // Sceneパネルが表示されているか（描画省略判定用）
    bool m_showSceneView = true;    // Viewメニューでの表示切替

    // Gameパネル（メインカメラの映像。矩形は画像部分の画面座標）。
    Graphics::GraphicsDevice::RenderTarget m_gameTarget;
    float m_gamePosX = 0.0f;
    float m_gamePosY = 0.0f;
    float m_gameWidth = 0.0f;
    float m_gameHeight = 0.0f;
    bool m_gameHovered = false;  // Gameパネルがホバーされているか
    bool m_gameFocused = false;  // Gameパネルにフォーカスがあるか（Play入力転送用）
    bool m_gameViewVisible = true; // Gameパネルが表示されているか（描画省略判定用）
    bool m_showGameView = true;    // Viewメニューでの表示切替
    GameAspectMode m_gameAspectMode = GameAspectMode::Free; // 表示アスペクト比
    bool m_gameFocusRequested = false; // 次の描画でGameパネルへフォーカスを移す
    bool m_gameDragCaptured = false;   // ゲーム側で始まったドラッグが継続中か
    bool m_sceneDragActive = false;    // Scene側で始まったドラッグが継続中か（越境漏れ防止）

    // 編集モードでのUI要素ドラッグ（Sceneビュー上のUI要素を掴んで offset を変える）。
    bool m_uiDragActive = false;
    std::uint32_t m_uiDragEntityId = 0;
    float m_uiDragStartMouseX = 0.0f; // ドラッグ開始時のViewport内マウス座標（ピクセル）
    float m_uiDragStartMouseY = 0.0f;
    Core::Vec2 m_uiDragStartOffset{}; // ドラッグ開始時の offset（デザインピクセル）

    // 2D表示モードのカメラ（XY平面の中心と平行投影の半分の高さ）。
    bool m_viewport2D = false;
    Core::Vec2 m_camera2DCenter{0.0f, 0.0f};
    float m_orthoHalfHeight = 5.0f;

    // 3D表示の平行投影と軸方向ビュー。
    bool m_editorOrtho = false;          // 3D表示で平行投影か
    float m_ortho3DHalfHeight = 5.0f;    // 3D平行投影の半分の高さ
    float m_viewDistance = 10.0f;        // 注視点までの距離（軸方向ビューと換算用）
    AxisView m_currentAxisView = AxisView::None; // 現在合っている軸方向（None: なし）
    AxisView m_pendingAxisView = AxisView::None; // 補間完了時に確定する軸方向
    // 軸ギズモの表示矩形（前フレーム分。ピッキング判定に使う）。
    bool m_axisGizmoVisible = false;
    float m_axisGizmoMinX = 0.0f;
    float m_axisGizmoMinY = 0.0f;
    float m_axisGizmoMaxX = 0.0f;
    float m_axisGizmoMaxY = 0.0f;

    // カメラブックマーク（キーはシーンのプロジェクト基準相対パス、空は未保存シーン分）。
    std::map<std::string, SceneCameraBookmarks> m_cameraBookmarks;
    std::string m_bookmarkSceneKey;    // 現在のシーンのキー
    std::wstring m_bookmarksFilePath;  // 読み込み済みの保存ファイル（切り替え検出用）
    ViewTransition m_viewTransition;   // ブックマーク呼び出しの補間
    CameraBookmarkUiState m_bookmarkUiState; // 一覧ポップアップの表示状態

    std::wstring m_scenePath;   // 空なら未保存
    std::string m_savedJson;    // 保存時点のシリアライズ（未保存変更の検出用）
    std::string m_playSnapshot; // Play開始時点のスナップショット
    std::wstring m_projectPath; // project.json のパス（空ならプロジェクト未オープン）
    Engine::ProjectSettings m_projectSettings;
    std::string m_playScenePath; // Play中の現在シーン（プロジェクト基準の相対パス）
    std::string m_playInitialScenePath; // Play開始時のシーン（書き戻しの対応付け用）

    // Undo/Redo履歴（シーンJSONのスナップショット。集約規則はUndoHistory参照）。
    UndoHistory m_undoHistory;
    // 共有マテリアルアセットの編集セッション（補助状態でUndoと連動する）。
    MaterialEditSession m_materialEdit;
    bool m_materialEditReady = false;
    // 複数選択Transform編集のドラッグセッション（開始値から適用するため）。
    MultiTransformDragSession m_multiDragSession;
    std::string m_lastTitle;

    bool m_popupRequested = false;
    std::string m_popupTitle;
    std::string m_popupMessage;

    PendingAction m_pendingAction = PendingAction::None;
    std::wstring m_pendingScenePath;
    std::wstring m_pendingProjectPath; // OpenProjectFile 用の保留パス
    bool m_unsavedPopupRequested = false;

    // Projectパネル（アセットツリーと検索）。
    char m_assetSearchBuffer[128] = {};
    std::vector<std::string> m_cachedAssetPaths; // ツリー再構築の判定用
    AssetTreeNode m_assetTree;
    std::string m_selectedAssetPath;
    ImportSettingsPanelState m_importSettings; // 選択アセットのインポート設定編集状態
    std::string m_pendingAssetPath; // 描画後に適用するアセット（空ならなし）
    bool m_pendingAssetCreate = false; // true: エンティティ作成、false: 選択中へ適用
    AssetOperationUiState m_assetOpUi; // アセット操作ダイアログと実行要求

    // Projectパネルのサムネイル表示。
    enum class AssetViewMode {
        List, // フォルダツリー＋行頭サムネイル
        Grid, // サムネイルタイルのグリッド
    };
    AssetViewMode m_assetViewMode = AssetViewMode::Grid;
    float m_thumbnailSize = 72.0f; // グリッドの画像表示枠（ピクセル）
    // グリッド表示で開いているフォルダ（プロジェクト基準の相対パス）。
    std::string m_assetGridFolder = "assets";
    ThumbnailWorkQueue m_thumbnailQueue;
    // テクスチャサムネイルの非同期デコード（大きな画像で固まらないため）。
    Graphics::AsyncImageDecoder m_thumbnailDecoder;
    std::map<std::string, AssetThumbnail> m_thumbnails;
    std::map<std::string, ThumbnailFileStamp> m_assetStamps; // 現在の更新情報

    bool m_projectSettingsRequested = false;
    std::string m_settingsName;
    int m_settingsWidth = 1280;
    int m_settingsHeight = 720;
    int m_settingsMsaaSamples = 4;
    std::string m_settingsStartScene;
    bool m_settingsAutosaveEnabled = true;
    int m_settingsAutosaveIntervalMinutes = 2;

    // 自動保存と復旧の状態。
    double m_autosaveTimerSeconds = 0.0; // 前回の自動保存判定からの経過秒
    std::string m_lastAutosavedJson;     // 前回書き出したシーンJSON（変化検出用）
    std::string m_autosaveStatusText;    // メニューバー表示（例: "Autosaved 18:20"）
    std::vector<RecoveryCandidate> m_recoveryCandidates; // 復旧未決定の候補
    bool m_recoveryPopupRequested = false;
};

} // namespace MuDX::Editor
