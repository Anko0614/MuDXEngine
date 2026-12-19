#pragma once

#include "imgui.h"

namespace MuDX::Editor {

// エディタのツールチップ説明文の一覧。
//
// 説明文は日本語で書く（エディタのフォントは日本語グリフを読み込むため
// そのまま表示できる。日本語フォントが無い環境では標準フォントへ
// フォールバックし、説明文は「?」の並びになるが操作自体は壊れない）。
// ラベルは従来どおり英語のままにし、説明文だけを日本語にする。
//
// Xマクロで定数と一覧（kAllTooltipTexts）を同時に生成し、説明文の
// 網羅を単体テストで機械的に確認できるようにする。
// 1行は全角30文字程度を目安に改行し、1〜2文で「何ができるか」
// 「値を変えるとどうなるか」が分かる文にする。
#define MUDX_TOOLTIP_LIST(X)                                                              \
    /* ---- メニュー: File ---- */                                                        \
    X(MenuNewProject,                                                                     \
      "新しいプロジェクトを作成します。\nプロジェクトはシーンやアセットをまとめる入れ物です。") \
    X(MenuOpenProject, "既存のプロジェクト（project.json）を開きます。")                  \
    X(MenuProjectSettings,                                                                \
      "プロジェクト名、ウィンドウサイズ、開始シーン、自動保存などの設定を変更します。")   \
    X(MenuNewScene, "新しいシーンを作成します（カメラ・ライト・地面付き）。\n未保存の変更がある場合は保存確認が出ます。") \
    X(MenuOpenScene, "シーンファイルを選んで開きます。")                                 \
    X(MenuSaveScene, "現在のシーンを保存します。\n保存先が未設定の場合は保存ダイアログが出ます。")                                  \
    X(MenuSaveSceneAs, "現在のシーンを別のファイル名で保存します。")                      \
    X(MenuSetStartScene,                                                                  \
      "現在のシーンを、ゲーム開始時に最初に開くシーン（開始シーン）に設定します。\nプロジェクト内に保存されたシーンである必要があります。")       \
    X(MenuBuildGame,                                                                      \
      "ゲームを配布できる形（実行ファイルとアセット）に書き出します。")                   \
    X(MenuExit, "エディタを終了します。\n未保存の変更は自動保存され、次回起動時に復旧を提案されます。")           \
    /* ---- メニュー: Edit ---- */                                                        \
    X(MenuUndo, "直前の編集を取り消します。")                                             \
    X(MenuRedo, "取り消した編集をやり直します。")                                         \
    X(MenuDuplicate, "選択中のエンティティを複製します。")                               \
    X(MenuDelete, "選択中のエンティティを削除します。")                                   \
    X(MenuFrameSelected, "選択中のエンティティが画面中央に来るようカメラを移動します。") \
    X(MenuAlign,                                                                          \
      "選択中のエンティティの端や中央を揃えます。\n2個以上選択してください。")          \
    X(MenuDistribute,                                                                     \
      "選択中のエンティティの間隔を等しくします。\n両端は動かさず、3個以上選択してください。") \
    X(AlignMin,                                                                           \
      "選択全体の最小端（-側の端）に、\n各エンティティの最小端を合わせます。")          \
    X(AlignCenter, "選択全体の中央に、各エンティティの中央を合わせます。")               \
    X(AlignMax,                                                                           \
      "選択全体の最大端（+側の端）に、\n各エンティティの最大端を合わせます。")          \
    X(DistributeAxis,                                                                     \
      "両端のエンティティは動かさず、\n間の隙間が等しくなるよう配置します。")          \
    X(AlignNeedTwoReason, "整列には2個以上のエンティティを選択してください。")           \
    X(DistributeNeedThreeReason,                                                          \
      "等間隔配置には3個以上のエンティティを選択してください。")                         \
    X(ToolbarAlign,                                                                       \
      "整列と等間隔配置のメニューを開きます。\n複数選択時に使えます。")                 \
    X(MenuPlayStop,                                                                       \
      "ゲームを実行します。実行中にもう一度押すと止まります。\nPlay中の変更はStopで元に戻ります。") \
    X(MenuPauseResume, "実行中のゲームを一時停止／再開します。")                         \
    X(MenuStepFrame,                                                                      \
      "ゲームを自動で一時停止し、1コマ（1/60秒）だけ進めます。") \
    X(MenuShortcuts, "ショートカットキーの一覧を表示し、割り当てを変更できます。")       \
    /* ---- メニュー: View ---- */                                                        \
    X(MenuAxisView, "この方向からシーンを見ます（平行投影になります）。")                 \
    X(MenuPerspective,                                                                    \
      "遠くのものが小さく見える通常の見え方（透視投影）にします。")                       \
    X(MenuOrthographic,                                                                   \
      "遠近感のない見え方（平行投影）にします。\n寸法の確認や2D的な配置に向いています。") \
    X(MenuShowScene, "Sceneパネル（編集用ビュー）の表示を切り替えます。")                \
    X(MenuShowGame,                                                                       \
      "Gameパネル（ゲーム画面のプレビュー）の表示を切り替えます。")                       \
    X(MenuShowSceneStats, "シーンの描画コストや重いエンティティの一覧を表示します。")   \
    X(MenuShowAssetReferences,                                                            \
      "選択中のアセットがどこで使われているかを表示します。")                             \
    X(MenuShowUndoHistory,                                                                \
      "編集の履歴（Undo/Redo）を一覧表示します。\\nクリックでその時点へ移動できます。")   \
    /* ---- Undo履歴パネル ---- */                                                        \
    X(UndoHistoryPanel,                                                                   \
      "編集操作の履歴です。行をクリックすると、\\nその操作の直後の状態へ移動します。")     \
    X(UndoHistoryCurrent, "いまのシーンの状態です。")                                     \
    X(UndoHistoryPast, "クリックすると、この操作の直後の状態へ戻ります。")                 \
    X(UndoHistoryFuture,                                                                  \
      "取り消し済みの操作です。クリックすると、\\nこの操作の直後の状態へ進みます。")     \
    X(UndoHistoryPlayReason,                                                              \
      "Play中は履歴を移動できません。Stop後に操作してください。")                         \
    X(MenuMultiViewport,                                                                  \
      "パネルをメインウィンドウの外へドラッグできるようにします。\n変更はエディタの再起動後に反映されます。") \
    /* ---- メニュー: Help ---- */                                                        \
    X(MenuHelpWindow,                                                                     \
      "エディタの機能一覧と説明（ヘルプ）を表示します。\nキーワードで絞り込めます。")   \
    /* ---- ヘルプウィンドウ ---- */                                                       \
    X(HelpSearch, "キーワードでヘルプの項目を絞り込みます。")                            \
    X(HelpOpenShortcuts, "ショートカットの一覧ウィンドウを開いて割り当てを変更します。") \
    /* ---- ツールバー ---- */                                                             \
    X(ToolbarPlay,                                                                        \
      "ゲームを実行します。Gameパネルで実際の画面を確認できます。")                       \
    X(ToolbarStop, "ゲームの実行を止めます。Play中の変更は元に戻ります。")               \
    X(ToolbarPause, "ゲームを一時停止／再開します。")                                    \
    X(ToolbarStep,                                                                        \
      "ゲームを1コマ（1/60秒）だけ進めます。押し続けると連続で進みます。")              \
    X(ToolbarSpeed, "ゲームの進行速度（時間倍率）を変えます。1.0xが通常速度です。")     \
    X(GizmoMove, "移動ツール: ドラッグで選択中のエンティティを移動します。")             \
    X(GizmoRotate, "回転ツール: ドラッグで選択中のエンティティを回転します。")           \
    X(GizmoScale, "拡大縮小ツール: ドラッグで選択中のエンティティの大きさを変えます。")  \
    X(GizmoLocal,                                                                         \
      "ギズモの軸をエンティティ自身の向きに合わせます。\nオフのときは世界の軸（X/Y/Z）に合わせます。") \
    X(SnapEnabled,                                                                        \
      "移動・回転・拡大縮小を決まった刻みで止まるようにします。\nCtrlキーを押している間も一時的に有効になります。") \
    X(SnapMove, "移動スナップの刻み幅（メートル）です。")                                \
    X(SnapRotate, "回転スナップの刻み幅（度）です。")                                    \
    X(SnapScale, "拡大縮小スナップの刻み幅です。")                                       \
    /* ---- Hierarchy ---- */                                                              \
    X(HierarchySceneName, "シーンの名前です。保存ファイル名とは別に付けられます。")       \
    X(HierarchyAddCube, "キューブ（立方体）のエンティティを追加します。")                \
    X(HierarchyDelete, "選択中のエンティティを削除します。")                             \
    X(HierarchySearch,                                                                    \
      "名前でエンティティを絞り込みます（部分一致）。\n一致したエンティティとその親が表示されます。") \
    X(HierarchyFilters,                                                                   \
      "持っているコンポーネントの種類で絞り込みます。\n複数選ぶとすべてに当てはまるものだけが残ります。") \
    X(HierarchySearchClear, "検索と絞り込み条件をすべて消します。")                      \
    X(FilterComponent, "このコンポーネントを持つエンティティを表示します。\n階層表示のため、その親も表示されます。")         \
    X(FilterPrefabOnly, "プレハブのインスタンスを表示します。\n階層表示のため、その親も表示されます。")                      \
    X(FilterRootsOnly, "親を持たないエンティティ（ルート）を表示します。\n階層表示のため、その親も表示されます。")           \
    X(FilterClearFilters, "絞り込み条件をすべて外します。")                              \
    X(HierarchyDuplicate, "このエンティティを複製します。")                              \
    X(HierarchyCreatePrefab,                                                              \
      "このエンティティをプレハブ（再利用できる部品）として保存します。")               \
    X(HierarchyDeleteEntity, "このエンティティを削除します。")                           \
    /* ---- エンティティ作成メニュー ---- */                                               \
    X(CreateEmpty, "何も付いていない空のエンティティを作ります。")                       \
    X(CreateCube, "キューブ（立方体）のエンティティを作ります。")                        \
    X(CreateSphere, "球体のエンティティを作ります。")                                     \
    X(CreateCylinder, "円柱のエンティティを作ります。")                                   \
    X(CreatePlane, "平面（板）のエンティティを作ります。地面などに使えます。")           \
    X(CreateSprite, "2D画像（スプライト）を表示するエンティティを作ります。")            \
    X(CreateParticleSystem, "粒子（パーティクル）を出すエンティティを作ります。")        \
    X(CreateAudioSource, "音を再生するエンティティを作ります。")                         \
    X(CreateText, "3D空間に文字を表示するエンティティを作ります。")                      \
    X(CreateCamera, "カメラのエンティティを作ります。")                                   \
    X(CreateLight, "方向性ライトのエンティティを作ります。") \
    X(CreatePointLight, "ポイントライト（全方向へ放射）のエンティティを作ります。") \
    X(CreateSpotLight, "スポットライト（前方へ円錐状に放射）のエンティティを作ります。") \
    X(CreateUiImage, "画面に固定表示する画像（UI）を作ります。")                         \
    X(CreateUiText, "画面に固定表示する文字（UI）を作ります。")                           \
    X(CreateUiButton, "画面に固定表示するボタン（UI）を作ります。")                       \
    /* ---- Project ---- */                                                                \
    X(ProjectImportAsset,                                                                 \
      "ファイルを選んでプロジェクトへ取り込みます（テクスチャ、モデル、音声など）。")     \
    X(ProjectSearch, "名前でアセットを絞り込みます。")                                   \
    X(ProjectSearchClear, "検索文字を消します。")                                         \
    X(ProjectViewList, "フォルダの階層をツリーで表示します。")                           \
    X(ProjectViewGrid,                                                                    \
      "フォルダをアイコンで表示します。フォルダをダブルクリックすると中へ入ります。")     \
    X(ProjectThumbnailSize, "グリッド表示のサムネイルの大きさを変えます。")              \
    X(ProjectNewFolder, "assetsフォルダと、その中の新しいフォルダを作成します。")                                  \
    X(SceneEntryOpen, "このシーンを開きます。")                                           \
    X(AssetShowReferences, "このアセットが使われている場所を表示します。")               \
    X(AssetRename,                                                                        \
      "名前を変更します。\n参照しているシーン・プレハブ・プロジェクト設定のパスも追随します。") \
    X(AssetDelete,                                                                        \
      "削除します。使われている場合は参照先が警告として表示されます。")                   \
    X(AssetNewFolder, "この場所に新しいフォルダを作ります。")                            \
    X(AssetApply, "選択中のエンティティへ適用します。\n適用先が無い場合は新規作成し、シーンは開き、プレハブは配置します。\nPlay中は値の適用のみです。")                    \
    X(AssetCreateEntity, "このアセットから新しいエンティティを作ります。")               \
    X(AssetInstantiate, "このプレハブのインスタンスをシーンへ配置します。")             \
    X(BreadcrumbFolder,                                                                   \
      "クリックでこのフォルダへ移動します。\nアセットをドロップすると移動できます（Play中は不可）。") \
    X(AssetTileHint,                                                                      \
      "ダブルクリックで適用します（プレハブは配置、シーンは開きます）。\nドラッグでシーンやInspectorへ配置できます。")                \
    X(AssetPathClear, "設定を解除します。")                                               \
    /* ---- Inspector 共通 ---- */                                                         \
    X(InspectorName, "エンティティの名前です。スクリプトから名前で探すときにも使います。") \
    X(InspectorParent,                                                                    \
      "親エンティティです。親を動かすと子も一緒に動きます。\n(None)で親子関係を解除します。") \
    X(InspectorExpandAll, "すべての欄を開きます。")                                       \
    X(InspectorCollapseAll, "すべての欄を閉じます。")                                     \
    X(RemoveComponent, "このコンポーネントを取り外します。")                             \
    X(AddComponent, "このエンティティへ機能（コンポーネント）を追加します。")           \
    X(CopyToEditScene,                                                                    \
      "Play中に変更した値を、編集用シーンへコピーします。\nコピーしない変更はStopで元に戻ります。") \
    X(PrefabSelectRoot, "このプレハブインスタンスのルートを選択します。")                 \
    X(PrefabApply,                                                                        \
      "このインスタンスの変更をプレハブ本体へ書き戻します。\n同じプレハブの他のインスタンスにも反映されます。") \
    X(PrefabRevert, "このインスタンスの変更を破棄し、プレハブ本体の内容へ戻します。")   \
    X(PrefabUnpack,                                                                       \
      "プレハブとのつながりを切り、通常のエンティティにします。\n本体を変えても反映されなくなります。") \
    X(TransformPosition, "位置（X: 左右、Y: 上下、Z: 前後）です。")                      \
    X(TransformRotation, "回転（度）です。X/Y/Zの順で回ります。")                         \
    X(TransformScale, "大きさの倍率です。1で元の大きさになります。")                     \
    /* ---- コンポーネント欄の説明（見出しと追加メニューで共用） ---- */                 \
    X(SectionTransform, "位置・回転・大きさを決める、すべてのエンティティ共通の欄です。") \
    X(SectionPrefab, "プレハブ（再利用できる部品）とのつながりに関する欄です。")         \
    X(SectionMeshRenderer, "3Dモデルや図形を表示するための欄です。")                      \
    X(SectionSpriteRenderer, "2D画像（スプライト）を表示するための欄です。")             \
    X(SectionTextRenderer, "3D空間に文字を表示するための欄です。")                        \
    X(SectionAudioSource, "音声を再生するための欄です。")                                 \
    X(SectionParticleEmitter, "粒子（パーティクル）を発生させるための欄です。")          \
    X(SectionAnimator,                                                                    \
      "ボーンアニメーション（モーションの再生・遷移・揺れ・IK）の欄です。")             \
    X(SectionLight, "光源（ライト）の欄です。シーンの明るさと影を決めます。\nライトは複数置けます。局所ライトは最大256灯、\n影は方向性1灯・スポット4灯・ポイント4灯までです。")           \
    X(SectionCamera, "カメラの欄です。Gameパネルと実行時の見え方を決めます。")           \
    X(SectionRotator, "エンティティを自動で回し続けるための欄です。")                    \
    X(SectionCollider, "当たり判定の形を決める欄です。")                                 \
    X(SectionRigidbody, "重力や衝突で動く物理挙動の欄です。")                            \
    X(SectionScript, "C#スクリプトで動きを付けるための欄です。")                         \
    X(SectionUiElement, "画面に固定表示するUI（画像・文字・ボタン）の欄です。")           \
    /* ---- Mesh Renderer ---- */                                                          \
    X(MeshKind, "表示する図形の種類です。Customでモデルファイル（OBJ/FBX）を使います。")      \
    X(MeshModel, "表示するモデルファイルです。クリックで選ぶか、ドロップで設定します。")  \
    X(MeshColor, "モデルの色です。テクスチャがある場合は色が掛け合わされます。")          \
    X(MeshCheckerTexture, "市松模様のテクスチャを表示します（UVの確認用）。")            \
    X(MeshTexture, "表面に貼る画像（テクスチャ）です。")                                 \
    X(MeshClearTexture, "テクスチャの設定を解除します。")                                \
    X(MeshUvRepeat, "テクスチャの繰り返し回数です。大きいほど模様が細かくなります。")    \
    X(MeshUseModelMaterial,                                                               \
      "モデルのマテリアル設定（粗さ・金属感など）を使います。\nオフにすると下の値で上書きします。") \
    X(MaterialRoughness,                                                                  \
      "表面の粗さです。0でつるつる（鏡のように反射）、1でざらざらになります。\n粗さテクスチャがある場合は掛け合わされます。") \
    X(MaterialMetallic,                                                                   \
      "金属感です。1に近いほど金属らしく、周りの色を強く反射します。\n金属感テクスチャがある場合は掛け合わされます。") \
    X(EmissiveColor, "自ら光る色です。影の中でも光ります。")                             \
    X(EmissiveIntensity,                                                                  \
      "発光の強さです。大きいほど明るく光ります。\nブルーム有効時はにじんで見えます。")               \
    X(EmissiveTexture, "発光の模様を決める画像です。発光色と掛け合わされます。")         \
    X(EmissiveClearTexture, "発光テクスチャの設定を解除します。")                        \
    X(TextureSlotClear, "テクスチャの設定を解除します。")                                \
    X(MaterialSlot,                                                                       \
      "共有マテリアル（.material.json）です。割り当てると質感を共有できます。\nクリックで選ぶか、Projectパネルからドロップします。") \
    X(MaterialCreate,                                                                     \
      "現在の見た目の設定からマテリアルファイルを作成して割り当てます。\nモデルの部位ごとの質感は写りません。") \
    X(MaterialClear, "マテリアルの割り当てを解除し、個別の設定に戻します。")             \
    X(MaterialPlayReason,                                                                 \
      "Play中はマテリアルアセットを編集できません。\n編集はファイルへ即時保存されるためです。") \
    X(MaterialBaseColor, "マテリアルの基本色です。テクスチャがある場合は掛け合わされます。") \
    X(MaterialBaseColorTexture,                                                           \
      "基本色の画像です。未設定のモデルではモデルの画像が使われます。")                 \
    X(MaterialNormalTexture,                                                              \
      "表面の凹凸を光の反射で表現する画像（法線マップ）です。")                         \
    X(MaterialNormalScale, "法線マップの凹凸の強さです。0で平らになります。")            \
    X(MaterialRoughnessTexture,                                                           \
      "粗さの模様を決める画像です。G成分を使い、粗さの値と掛け合わされます。\nORM画像（R:AO、G:粗さ、B:金属度）も使えます。") \
    X(MaterialMetallicTexture,                                                            \
      "金属感の模様を決める画像です。B成分を使い、金属感の値と掛け合わされます。\nORM画像（R:AO、G:粗さ、B:金属度）も使えます。") \
    X(MaterialAmbientOcclusion,                                                           \
      "AO（環境遮蔽）の強さです。環境光だけを弱め、くぼみを暗くします。")               \
    X(MaterialAoTexture,                                                                  \
      "AOの模様を決める画像です。R成分を使います。\nORM画像（R:AO、G:粗さ、B:金属度）も使えます。") \
    X(MaterialLoadFailed,                                                                 \
      "マテリアルファイルを読み込めませんでした。\n個別の設定で描画されています。")       \
    X(MeshNormalTexture,                                                                  \
      "法線マップの上書きです。未設定ならモデルの法線マップを使います。")               \
    X(MeshRoughnessTexture,                                                               \
      "粗さテクスチャの上書きです（G成分）。未設定ならモデルのものを使います。")       \
    X(MeshMetallicTexture,                                                                \
      "金属感テクスチャの上書きです（B成分）。未設定ならモデルのものを使います。")     \
    X(MeshAoTexture,                                                                      \
      "AOテクスチャの上書きです（R成分）。未設定ならモデルのものを使います。")         \
    X(AssetNewMaterial, "新しいマテリアルファイルを作成します。")                        \
    /* ---- インポート設定 ---- */                                                        \
    X(ImportSettingsHeader,                                                               \
      "選択したアセットの取り込み設定です。\n設定は .meta.json に保存され、変換結果はキャッシュされます。") \
    X(ImportCompression,                                                                  \
      "テクスチャの圧縮方式です。Autoは用途で決まります\n（色とデータはBC7、法線はBC5、2D画像は無圧縮）。\nNoneは従来どおり無圧縮で読み込みます。") \
    X(ImportMaxSize,                                                                      \
      "テクスチャの長辺の上限ピクセル数です。0で無制限です。\n大きな画像を縮小してメモリを節約します。") \
    X(ImportColorSpace,                                                                   \
      "画像の色空間です。色の画像はsRGB、\n法線や粗さ等のデータはLinearが正しくなります。\nAutoは用途で決まります。") \
    X(ImportMipMaps,                                                                      \
      "遠くの表示を滑らかにする縮小画像（ミップ）の生成です。\nAutoは圧縮が有効なときに生成します。") \
    X(ImportApply,                                                                        \
      "設定を保存して再インポートします。\n変換結果はキャッシュされ、次回から高速に読み込まれます。") \
    X(ImportPlayReason,                                                                   \
      "Play中はインポート設定を変更できません。\n設定はファイルへ保存されるためです。") \
    X(ImportLodEnabled,                                                                   \
      "遠くのモデルを軽い形状（LOD）で描くための自動生成です。\n無効にすると常に元の形状で描きます。") \
    X(ImportLodLevels, "生成するLODの段数です（0〜2）。")                                \
    X(ImportLodRatio,                                                                     \
      "LODで残す三角形の割合です。小さいほど軽くなりますが、\n形の崩れも大きくなります。") \
    X(ImportLodDisabledReason, "LOD生成が無効なため変更できません。")                     \
    X(MeshLodBias,                                                                        \
      "LODの切り替え距離の調整です。大きいほど遠くまで細かい形状で描きます。")         \
    X(MeshForcedLod,                                                                      \
      "使うLODを固定します（Autoは距離で自動選択）。\n見た目の確認用です。")             \
    /* ---- Sprite Renderer ---- */                                                        \
    X(SpriteTexture, "表示する2D画像です。")                                              \
    X(SpriteColor, "画像に掛ける色です。透明度（アルファ）も設定できます。")              \
    X(SpriteSize, "表示する大きさ（幅・高さ）です。")                                    \
    X(SpriteFlipX, "画像を左右反転します。")                                              \
    X(SpriteFlipY, "画像を上下反転します。")                                              \
    X(SortingOrder,                                                                       \
      "スプライトと文字の描画の重なり順です。大きいほど手前に描かれます。\nパーティクルとUIは別系統です。")                                 \
    /* ---- Text Renderer ---- */                                                          \
    X(TextContent, "表示する文字です。改行も使えます。")                                  \
    X(TextFont, "文字のフォントです。未設定のときは標準フォントを使います。")             \
    X(TextClearFont, "フォントの設定を解除し、標準フォントに戻します。")                 \
    X(TextSize, "文字の大きさです。")                                                     \
    X(TextColor, "文字の色です。透明度（アルファ）も設定できます。")                      \
    X(TextAlignment, "文字の寄せ方（左・中央・右）です。")                               \
    /* ---- Audio Source ---- */                                                           \
    X(AudioClip, "再生する音声ファイル（WAV/MP3/OGG）です。")                             \
    X(AudioVolume, "音量です。0で無音、1で元の音量になります。")                          \
    X(AudioPitch, "音の高さです。1で元の高さ、上げると高く・速くなります。")              \
    X(AudioLoop, "音声を繰り返し再生します。")                                            \
    X(AudioPlayOnStart, "ゲーム開始時に自動で再生します。")                              \
    X(AudioPreviewPlay, "編集モードで音声を試し聞きします。")                            \
    X(AudioStopAll, "再生中の試し聞きをすべて止めます。")                                \
    /* ---- Particle Emitter ---- */                                                       \
    X(ParticleTexture, "粒子の見た目に使う画像です。")                                    \
    X(ParticleMaxParticles, "同時に存在できる粒子の最大数です。")                        \
    X(ParticleEmissionRate, "1秒あたりに発生する粒子の数です（Loop有効時のみ）。")                         \
    X(ParticleBurstCount, "一斉放出（バースト）で一度に出す粒子の数です。\nPlayOnStart時に発生します。")              \
    X(ParticleLifetimeMin, "粒子の寿命（秒）の最小値です。")                              \
    X(ParticleLifetimeMax, "粒子の寿命（秒）の最大値です。")                              \
    X(ParticleSpeedMin, "粒子の初速の最小値です。")                                       \
    X(ParticleSpeedMax, "粒子の初速の最大値です。")                                       \
    X(ParticleDirection, "粒子を飛ばす向きです。")                                        \
    X(ParticleSpreadAngle,                                                                \
      "飛ばす向きのばらつき（角度）です。大きいほど広がって飛びます。")                   \
    X(ParticleGravity, "粒子にかかる重力です。Yを負にすると下へ落ちます。\nローカル空間ではエンティティの回転に追随します。")               \
    X(ParticleStartSize, "発生直後の粒子の大きさです。")                                  \
    X(ParticleEndSize, "寿命が終わる直前の粒子の大きさです。")                            \
    X(ParticleStartColor, "発生直後の粒子の色です。")                                     \
    X(ParticleEndColor, "寿命が終わる直前の粒子の色です。途中で滑らかに変わります。")     \
    X(ParticleRotationSpeed, "粒子が回る速さ（度/秒）です。\n回る向きは粒子ごとにランダムです。")                             \
    X(ParticleLoop, "粒子の発生を繰り返します。")                                         \
    X(ParticlePlayOnStart, "ゲーム開始時に自動で発生を始めます。")                        \
    X(ParticleWorldSpace,                                                                 \
      "粒子をワールド座標に置きます。\nエンティティが動いても、発生済みの粒子はその場に残ります。") \
    X(ParticleBlendMode,                                                                  \
      "粒子の重なり方です。加算は光る表現、通常は半透明の表現に向いています。")           \
    X(ParticleEmitBurst, "バースト（粒子の一斉放出）を試しに実行します。\nBurst Countが0のときは20個出します。")               \
    /* ---- Animator ---- */                                                               \
    X(AnimatorIdle, "モーションが無いときの呼吸や頭の揺れ（アイドル）を有効にします。")   \
    X(AnimatorBlink, "まばたき（eye_closeブレンドシェイプ）を有効にします。")            \
    X(AnimatorSpeed, "アニメーション全体の再生速度です。1で通常速度です。")               \
    X(AnimatorMotion, "再生するモーションファイル（FBX）です。")                          \
    X(AnimatorClip, "モーション内のクリップ（動きの区間）を選びます。")                   \
    X(AnimatorLoop, "モーションを繰り返し再生します。")                                   \
    X(AnimatorPlayOnStart, "ゲーム開始時に自動で再生を始めます。")                        \
    X(AnimatorIdleWithClip,                                                               \
      "モーション再生中も呼吸などのアイドル揺れを重ねます。")                             \
    X(AnimatorPlay, "モーションを再生します（確認用）。\nPlay中はゲーム側でも再生されます。")                      \
    X(AnimatorStop, "モーションの再生を止めます。")                                       \
    X(AnimatorRootMotion,                                                                 \
      "モーションの移動の扱いです。既定はボーンへ適用し、エンティティは動きません。\nその場再生でも上下動は残ります。") \
    X(AnimatorKeepVerticalMotion,                                                         \
      "モーションの上下移動（跳ねなど）も位置へ反映します。")                             \
    X(AnimatorRestartStateMachine, "ステートマシンを最初の状態からやり直します。")       \
    X(AnimatorAddParameter,                                                               \
      "遷移の条件に使うパラメータ（数値・真偽・トリガー）を追加します。")               \
    X(AnimatorParamName, "パラメータの名前です。スクリプトからこの名前で操作します。")    \
    X(AnimatorParamType,                                                                  \
      "パラメータの種類です。Float: 数値、Bool: 真偽、\nTrigger: 一度きりの合図です。") \
    X(AnimatorParamDefault, "パラメータの初期値です。")                                   \
    X(AnimatorAddState, "ステート（モーションの状態）を追加します。")                     \
    X(AnimatorStateName, "ステートの名前です。")                                           \
    X(AnimatorStateMotion, "このステートで再生するモーションファイルです。\n(Animator Motion)はAnimator側のモーションを使います。")             \
    X(AnimatorStateClip, "このステートで再生するクリップです。")                          \
    X(AnimatorStateSpeed, "このステートの再生速度です。\nAnimator全体の速度と掛け合わされます。")                                 \
    X(AnimatorStateLoop, "このステートのモーションを繰り返します。")                      \
    X(AnimatorStateRootMotion, "このステートのルートモーションの扱いです。")             \
    X(AnimatorDefaultState, "最初に再生されるステートです。")                             \
    X(AnimatorTransitionFrom, "遷移元のステートです。Any Stateはどの状態からでも遷移します。") \
    X(AnimatorTransitionTo, "遷移先のステートです。\n自分自身への遷移は無視されます。")                                     \
    X(AnimatorHasExitTime,                                                                \
      "モーションが終わるまで遷移を待つようにします。\nオフのときは条件が揃った時点で遷移します。") \
    X(AnimatorExitTime, "遷移を始める再生位置（0〜1の割合）です。")                      \
    X(AnimatorTransitionDuration, "ステートが切り替わるまでのブレンド時間（秒）です。")   \
    X(AnimatorCanInterrupt, "遷移の途中で別の遷移へ割り込めるようにします。")            \
    X(AnimatorCondParam, "条件に使うパラメータです。")                                    \
    X(AnimatorCondKind, "条件の比べ方です（より大きい／より小さい／真／偽／トリガー）。\n数値比較は境目ちょうどでは成立しません。")                   \
    X(AnimatorCondThreshold, "条件の境目となる値です。")                                  \
    X(AnimatorAddCondition, "遷移の条件を追加します。条件はすべて揃うと遷移します。")    \
    X(AnimatorAddTransition, "ステート間の遷移を追加します。")                            \
    X(AnimatorSpringEnabled,                                                              \
      "髪や衣装などの揺れ（スプリングボーン）を有効にします。")                           \
    X(AnimatorAutoDetectSpringBones,                                                      \
      "揺らすボーンを自動で見つけてチェーンを作成します。\n既存のチェーンは置き換えられます。")                               \
    X(AnimatorChainEnabled, "この揺れチェーンを有効にします。")                           \
    X(AnimatorChainRoot, "揺れの起点となるボーンです。")                                  \
    X(AnimatorStiffness, "揺れの硬さです。大きいほど元の姿勢へ強く戻ります。")           \
    X(AnimatorDamping, "揺れの減衰です。大きいほど揺れが早く収まります。")               \
    X(AnimatorGravityScale, "揺れにかかる重力の倍率です。")                              \
    X(AnimatorSpringRadius, "揺れるボーンの当たり判定の半径です。")                       \
    X(AnimatorAddSpringChain, "揺れチェーンを追加します。")                               \
    X(AnimatorColliderBone, "当たり判定を付けるボーンです。")                             \
    X(AnimatorColliderRadius, "当たり判定（球）の半径です。")                             \
    X(AnimatorColliderOffset, "ボーンからの当たり判定の位置ずれです。")                   \
    X(AnimatorAddSpringCollider, "揺れ用の当たり判定を追加します。")                      \
    X(AnimatorLookAtEnabled, "視線を対象へ向けるIKを有効にします。")                      \
    X(AnimatorLookAtTarget, "視線を向ける対象のエンティティです。")                       \
    X(AnimatorLookAtWeight, "視線IKの効き具合です。0で無効、1で完全に向きます。\n回転量はMax Angleで制限されます。")        \
    X(AnimatorChestWeight, "胸の回転への視線の配分です。")                                \
    X(AnimatorNeckWeight, "首の回転への視線の配分です。")                                \
    X(AnimatorHeadWeight, "頭の回転への視線の配分です。")                                \
    X(AnimatorMaxAngle, "視線を向けられる最大角度（度）です。")                           \
    X(AnimatorSmoothTime, "視線が対象へ追いつくまでの時間（秒）です。0で即座に向きます。") \
    X(AnimatorFootIkEnabled, "足を地面へ合わせるIKを有効にします。")                      \
    X(AnimatorFootRayLength, "足から地面を探すレイの長さです。")                          \
    X(AnimatorFootHeightOffset, "足の接地面の高さの調整です。0で自動計算します。")        \
    X(AnimatorPelvisAdjust, "足の高さに合わせて腰（骨盤）を下げます（上げる調整はしません）。")           \
    X(AnimatorPlantHeight, "足が接地したとみなす高さです。")                              \
    X(AnimatorPlantSpeed, "足が接地したとみなす速さです。")                               \
    X(AnimatorIkChainEnabled, "このIKチェーンを有効にします。")                           \
    X(AnimatorIkRootBone, "IKの根元（付け根）のボーンです。")                             \
    X(AnimatorIkMidBone, "IKの中間（関節）のボーンです。")                                \
    X(AnimatorIkEndBone, "IKの先端（手先・足先）のボーンです。")                          \
    X(AnimatorIkTarget, "先端を近づける目標のエンティティです。")                         \
    X(AnimatorIkWeight, "IKの効き具合です。0で元のポーズ、1で目標へ合わせます。\n届かない目標では伸び切った位置で止まります。")  \
    X(AnimatorAddIkChain, "IKチェーン（2ボーンIK）を追加します。")                        \
    X(DeleteEntry, "この項目を削除します。")                                              \
    X(RuntimeParamFloat,                                                                  \
      "Play中のパラメータ値です。遷移条件に使われ、保存はされません。")                   \
    X(RuntimeParamBool,                                                                   \
      "Play中のパラメータ値です。遷移条件に使われ、保存はされません。")                   \
    X(RuntimeParamTrigger,                                                                \
      "一度きりの合図を送ります。遷移で使われると消えます。")                             \
    /* ---- アニメーションプレビュー ---- */                                               \
    X(PreviewMotion, "プレビューで再生するモーション（ステート／クリップ）です。")        \
    X(PreviewPlayPause,                                                                   \
      "Playせずにモーションを再生／一時停止します。\nシーンのデータには影響しません。")   \
    X(PreviewStop, "プレビューを止めて元のポーズへ戻します。")                            \
    X(PreviewTime, "再生位置です。ドラッグすると好きな場面のポーズを確認できます。")      \
    X(PreviewLoop, "モーションを繰り返し再生します。")                                    \
    X(PreviewSpeed, "プレビューの再生速度です。")                                         \
    /* ---- Light ---- */                                                                  \
    X(LightColor, "光の色です。")                                                         \
    X(LightIntensity, "光の強さです。大きいほど明るくなります。")                         \
    X(LightAmbientStrength,                                                               \
      "環境光（周りから回り込む光）の強さです。\n影の中の明るさに影響し、IBL有効時はIBLの強さと掛け合わされます。")           \
    X(LightCastShadow, "このライトで影を作ります。\n影の上限は方向性1灯・スポット4灯・ポイント4灯で、超えた場合は理由が表示されます。")                                      \
    X(LightShadowStrength, "影の濃さです。0で影が消え、1で最も濃くなります。")           \
    X(LightShadowDistance, "方向性ライトで、カメラを中心に影を描く範囲（半径）です。\n広いほど遠くまで影が出ますが、影は粗くなります。")      \
    X(LightShadowMapSize,                                                                 \
      "影の解像度です。大きいほど影が細かくなりますが、描画コストが上がります。\nスポット影は最大2048、ポイント影は最大1024で描かれます。")         \
    X(LightType, "ライトの種類です。\nDirectionalは全体を照らす方向性ライト、\nPointは全方向へ放射する点光源、\nSpotは前方へ円錐状に放射する光源です。") \
    X(LightRange, "光が届く距離です。この距離の外側は照らされません。\n選択中は届く範囲が枠で表示されます。") \
    X(LightSpotInnerAngle, "スポットの内側の半角（度）です。この内側は最大の明るさになります。") \
    X(LightSpotOuterAngle, "スポットの外側の半角（度）です。この外側は光らず、内側との間は滑らかに暗くなります。") \
    /* ---- Camera ---- */                                                                 \
    X(CameraOrthographic,                                                                 \
      "平行投影（2D向け）のカメラにします。\n遠近感がなくなり、Ortho Sizeで見える範囲を決めます。") \
    X(CameraOrthoSize, "画面の縦半分の大きさです。大きいほど広い範囲が見えます。")        \
    X(CameraFov, "視野角（度）です。大きいほど広い範囲が見えます。")                      \
    X(CameraMain,                                                                         \
      "メインカメラにします。Gameパネルと実行時の画面はメインカメラで描かれます。")       \
    /* ---- Rotator / Collider / Rigidbody / Script ---- */                                \
    X(RotatorDegreesPerSecond, "1秒あたりの回転量（度）です。")                           \
    X(ColliderShape, "当たり判定の形（箱／球）です。")                                    \
    X(ColliderRadius, "球の半径です。")                                                   \
    X(ColliderSize, "箱の大きさ（幅・高さ・奥行き）です。")                              \
    X(ColliderOffset, "エンティティの位置からの当たり判定のずれです。")                   \
    X(ColliderIsTrigger,                                                                  \
      "すり抜ける当たり判定にします。\n衝突はせず、触れた瞬間だけスクリプトへ通知されます。") \
    X(RigidbodyVelocity, "速度です。編集モードでは開始時の初速、Play中は現在の速度です。")                    \
    X(RigidbodyUseGravity, "重力で落下するようになります。")                              \
    X(RigidbodyBounciness, "跳ね返りの強さです。0で跳ねず、1でよく跳ねます。")           \
    X(ScriptFile, "このエンティティの動きを決めるC#スクリプトです。")                    \
    X(ScriptOpen, "スクリプトファイルをエディタで開きます。")                             \
    X(ScriptClear, "スクリプトの設定を解除します。")                                     \
    X(ScriptCreate, "新しいC#スクリプトファイルを作成して設定し、エディタで開きます。")                   \
    /* ---- UI Element ---- */                                                             \
    X(UiKind, "UIの種類（画像・文字・ボタン）です。")                                     \
    X(UiAnchor,                                                                           \
      "画面のどの位置を基準にするかです。要素側の基準点も兼ねます。\nずれは画面サイズに合わせて拡大縮小されます。") \
    X(UiOffset, "基準位置（アンカー）からのずれです。\n基準解像度でのピクセルで、実画面では拡大縮小されます。")                       \
    X(UiSize, "UIの大きさです（基準解像度でのピクセル）。\n文字では矩形は寄せと当たり判定用で、文字は切り取られません。")                                             \
    X(UiVisible, "UIを表示します。オフにすると見えなくなります。")                        \
    X(UiTexture, "UIに表示する画像です。")                                                \
    X(UiColor, "画像に掛ける色です。透明度（アルファ）も設定できます。")                  \
    X(UiNormalColor, "通常時のボタンの色です。")                                          \
    X(UiHoverColor, "マウスを乗せたときのボタンの色です。")                               \
    X(UiPressedColor, "押したときのボタンの色です。")                                     \
    X(UiInteractable, "ボタンを押せるようにします。オフのときは反応しません。")           \
    X(UiLabel, "ボタンに表示する文字です。")                                              \
    X(UiText, "表示する文字です。改行も使えます。")                                       \
    X(UiFont, "文字のフォントです。未設定のときは標準フォントを使います。")               \
    X(UiFontSize, "文字の大きさです（基準解像度でのピクセル）。\n実画面では拡大縮小されます。")                                       \
    X(UiTextColor, "文字の色です。")                                                      \
    X(UiAlignment, "文字の寄せ方（左・中央・右）です。")                                  \
    X(UiReferenceSize,                                                                    \
      "UI配置の基準となる画面サイズです。\n実際の画面サイズに合わせてUI全体が拡大縮小されます。") \
    /* ---- Scene 欄（空・環境光・ポストプロセス・フォグ） ---- */                         \
    X(SceneSkyHeader, "空の背景（スカイボックス）の設定です。")                           \
    X(SceneIblHeader, "空の色を環境光としてモデルへ反映する設定です。")                   \
    X(ScenePostHeader, "画面全体の仕上げ（明るさの調整と発光のにじみ）の設定です。")       \
    X(SceneFogHeader, "遠くのものが霧に溶ける距離フォグの設定です。")                     \
    X(SkyEnabled, "空の背景を表示します。オフのときはクリア色が背景になります。")         \
    X(SkyMode, "空の作り方です。グラデーションか、パノラマ画像を使います。")              \
    X(SkyPanorama,                                                                        \
      "空に使うパノラマ画像（正距円筒図法）です。\n読み込めない場合はグラデーションになります。") \
    X(SkyZenithColor, "空のてっぺん（真上）の色です。")                                   \
    X(SkyHorizonColor, "地平線あたりの色です。\nフォグ色の追随が有効なときはフォグの色にも使われます。")               \
    X(SkyGroundColor, "地面側（下方向）の色です。")                                       \
    X(SkyGradientExponent,                                                                \
      "色の変化の急さです。\n小さいほど地平線近くで急に天頂の色へ変わります。")                   \
    X(SkySun, "空に太陽の円盤を表示します。向きは方向性ライトに追随します。")             \
    X(SkySunSize, "太陽の円盤の半径（度）です。")                                       \
    X(SkySunIntensity, "太陽の明るさです（ライトの色と強さにも影響されます）。\nブルーム有効時は光って見えます。")          \
    X(IblEnabled,                                                                         \
      "空の色でモデルを照らし、反射させる環境光（IBL）を有効にします。\nオフのときは固定色の環境光を使います。") \
    X(IblIntensity, "環境光の強さです。大きいほど空の色が強く反映されます。\nライトの環境光の強さと掛け合わされます。")             \
    X(PostEnabled,                                                                        \
      "HDR描画と仕上げ処理を有効にします。\nオフのときは従来の表示になります。")          \
    X(PostExposure, "画面全体の明るさ（露出）です。大きいほど明るくなります。")          \
    X(PostToneMapping,                                                                    \
      "明るい部分を滑らかに圧縮するトーンマッピング（ACES）を有効にします。\n白飛びを抑えた自然な階調になります。") \
    X(PostBloom, "明るい部分が光ってにじむブルームを有効にします。")                       \
    X(PostBloomThreshold,                                                                 \
      "光らせる明るさの境目です。下げるほど多くの場所が光ります。")                       \
    X(PostBloomIntensity, "ブルームのにじみの強さです。")                                   \
    X(FogEnabled, "距離フォグを有効にします。遠くのものが霧の色に溶けていきます。")       \
    X(FogMode,                                                                            \
      "霧のかかり方です。Linearは距離で直線的に、\nExponentialは指数的に濃くなります。") \
    X(FogDensity, "霧の濃さです。大きいほど近くから霧がかかります。")                     \
    X(FogStartDistance, "霧がかかり始める距離です（カメラ前方への距離）。\n終了距離より大きい場合は入れ替わります。")                                     \
    X(FogEndDistance, "霧で完全に見えなくなる距離です（カメラ前方への距離）。")                                 \
    X(FogFollowHorizon,                                                                   \
      "霧の色を空の地平色に自動で合わせます。\n空が無効なときはクリア色、パノラマ時は地平線付近の平均色です。")               \
    X(FogColor, "霧の色です。")                                                           \
    /* ---- Scene / Game パネル ---- */                                                    \
    X(SceneView2D,                                                                        \
      "2D表示に切り替えます。XY平面を平行投影で見ます。\nもう一度押すと3D表示に戻ります。") \
    X(GameAspect,                                                                         \
      "Gameパネルの画面比率です。比率を固定すると、余白は黒帯になります。")               \
    /* ---- Console ---- */                                                                \
    X(ConsoleFilterInfo, "通常の情報ログを表示します。")                                  \
    X(ConsoleFilterWarning, "警告ログを表示します。")                                     \
    X(ConsoleFilterError, "エラーログを表示します。")                                     \
    X(ConsoleCollapse, "同じ内容のログを1行にまとめて件数を表示します。")                 \
    X(ConsoleAutoScroll, "新しいログが出たら自動で一番下までスクロールします。\n上へスクロールして読んでいる間は止まります。")          \
    X(ConsoleClear, "ログ表示をすべて消します。")                                         \
    X(ConsoleSearch, "ログを文字で絞り込みます。")                                        \
    X(ConsoleCopy, "選択中のログをクリップボードへコピーします。")                        \
    X(ConsoleOpenSource, "エラーが起きたスクリプトを開きます。\n該当行への移動はVS Codeがある場合のみです。")                  \
    /* ---- Scene Stats / Asset References ---- */                                         \
    X(StatsHeavyEntity, "クリックでこのエンティティを選択します。")                        \
    X(ReferencesRefresh, "参照先を調べ直します。")                                        \
    /* ---- プロジェクト設定 ---- */                                                       \
    X(SettingsProjectName, "プロジェクトの名前です。")                                     \
    X(SettingsWindowWidth, "ゲーム画面の横幅（ピクセル）です。")                          \
    X(SettingsWindowHeight, "ゲーム画面の縦幅（ピクセル）です。")                         \
    X(SettingsMsaa,                                                                       \
      "輪郭のギザギザを滑らかにするアンチエイリアス（MSAA）です。\n大きいほど滑らかになりますが、描画コストが上がります。") \
    X(SettingsStartScene, "ゲーム開始時に最初に開くシーンです。")                         \
    X(SettingsAutosave, "編集中のシーンを定期的に自動保存します（復旧用）。")             \
    X(SettingsAutosaveInterval, "自動保存する間隔（分）です。")                          \
    X(SettingsSave, "設定を保存して閉じます。\n保存に失敗した場合も閉じ、結果が表示されます。")                                           \
    X(SettingsCancel, "変更を破棄して閉じます。")                                         \
    /* ---- ショートカットウィンドウ ---- */                                               \
    X(ShortcutSearch, "コマンド名でショートカットを絞り込みます。")                       \
    X(ShortcutResetAll, "すべてのショートカットを初期設定に戻します。")                   \
    X(ShortcutChange, "このコマンドのキーを変更します。押したキーが割り当てられます。\nEscで取り消し、修飾キー単体は無視されます。")    \
    X(ShortcutClear, "このコマンドのキー割り当てを外します。")                            \
    X(ShortcutReset, "このコマンドのキーを初期設定に戻します。")                          \
    /* ---- カメラブックマーク ---- */                                                     \
    X(BookmarkName, "ブックマークの名前です。新規では空欄で自動名になります。\n名前変更で空欄にすると元の名前のままです。")                              \
    X(BookmarkSaveCurrent, "現在のカメラ位置と向きをブックマークに保存します。")           \
    X(BookmarkRename, "ブックマークの名前を変更します。")                                 \
    X(BookmarkDelete, "ブックマークを削除します。")                                       \
    X(BookmarkSlotSave, "現在の視点をこのスロットへ保存します。")                         \
    X(BookmarkSlotRecall, "保存した視点へカメラを移動します。")                           \
    X(BookmarkSlotClear, "このスロットの視点を消去します。")                              \
    /* ---- ポップアップ ---- */                                                           \
    X(UnsavedSave, "シーンを保存してから続けます。")                                      \
    X(UnsavedDiscard, "保存せずに変更を破棄して続けます。")                               \
    X(UnsavedCancel, "操作を取り消して編集に戻ります。")                                  \
    X(RecoveryRecover, "自動保存された内容を読み込んで復旧します。")                       \
    X(RecoveryRecoverReason,                                                              \
      "復旧するには、先に現在のシーンを保存するか変更を破棄してください。")               \
    X(RecoveryDiscard, "この自動保存データを破棄します。")                                \
    X(RecoveryDiscardAll, "すべての自動保存データを破棄します。")                          \
    X(RecoveryKeepLater, "今は決めず、次回起動時にまた確認します。")                     \
    X(AssetRenameConfirm,                                                                 \
      "名前を変更します。\n参照しているシーン・プレハブ・プロジェクト設定のパスも追随します。") \
    X(AssetDeleteConfirm, "このアセットを削除します。元に戻せません。")                   \
    X(DialogCancel, "操作を取り消します。")                                               \
    X(ConfirmButton, "名前の変更を確定します。")                                         \
    /* ---- 無効化時の理由 ---- */                                                         \
    X(PlayStructureReason,                                                                \
      "Play中は構造の変更（追加・削除・付け替え）ができません。\n値の編集は即座に反映されます。構造を変える場合はStopしてください。") \
    X(PlayFileReason,                                                                     \
      "Play中はファイル操作ができません。\nStopしてから操作してください。")              \
    X(PlayEditReason,                                                                     \
      "Play中は編集操作ができません。\nStopしてから操作してください。")                  \
    X(PlayViewReason, "Play中は軸方向ビューへ切り替えられません。")                       \
    X(View2dReason, "2D表示中は平行投影で表示されます。")                                 \
    X(SceneView2DPlayReason, "Play中は2D表示へ切り替えられません。")                      \
    X(AudioPreviewPlayReason,                                                             \
      "Play中は試し聞きできません。\nStopしてからお試しください。")                       \
    X(SettingsAutosaveIntervalReason, "Autosaveを有効にすると変更できます。")             \
    X(ShortcutResetReason, "すでに初期設定です。")

#define MUDX_TOOLTIP_DEFINE(name, text) inline constexpr const char* kTip##name = text;
MUDX_TOOLTIP_LIST(MUDX_TOOLTIP_DEFINE)
#undef MUDX_TOOLTIP_DEFINE

// 全説明文の一覧（網羅確認テスト用）。
inline constexpr const char* kAllTooltipTexts[] = {
#define MUDX_TOOLTIP_ENTRY(name, text) kTip##name,
    MUDX_TOOLTIP_LIST(MUDX_TOOLTIP_ENTRY)
#undef MUDX_TOOLTIP_ENTRY
};

// 数値欄の説明に添える操作ヒント（フォントのグリフ範囲へも足すため定数化する）。
inline constexpr const char* kNumericTipSuffix =
    "ドラッグで変更、Ctrl+クリックで数値を直接入力できます。";

// 直前の項目にマウスを乗せたら説明を表示する。
// 無効化された項目でも表示され、表示までの遅延はImGui標準の挙動になる。
// ドラッグや直接入力の最中（項目がアクティブ）は操作の邪魔になるため出さない。
inline void ItemTip(const char* text) {
    if (ImGui::IsItemActive()) {
        return;
    }
    ImGui::SetItemTooltip("%s", text);
}

// 数値欄用の説明。操作のヒントを末尾に添える。
inline void NumericItemTip(const char* text) {
    if (ImGui::IsItemActive()) {
        return;
    }
    ImGui::SetItemTooltip("%s\n%s", text, kNumericTipSuffix);
}

// 無効化されている間は理由を、通常時は説明文を表示する。
// 理由表示も ItemTip と同じ遅延・無効化時ホバー判定に揃える。
inline void ItemTipWithReason(bool disabled, const char* text, const char* reason) {
    if (!disabled) {
        ItemTip(text);
        return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", reason);
    }
}

// Play中に無効化される構造変更項目用。Play中は構造変更不可の理由を表示する。
inline void StructuralItemTip(bool playing, const char* text) {
    ItemTipWithReason(playing, text, kTipPlayStructureReason);
}

// Play中に無効化される構造変更の数値欄用。
inline void StructuralNumericItemTip(bool playing, const char* text) {
    if (!playing) {
        NumericItemTip(text);
        return;
    }
    ItemTipWithReason(true, text, kTipPlayStructureReason);
}

} // namespace MuDX::Editor
