#pragma once

#include "imgui.h"

namespace MuDX::Editor {

// エディタのツールチップ説明文の一覧。
//
// 説明文は日本語で書く（エディタのフォントは日本語グリフを読み込むため
// そのまま表示できる。日本語フォントが無い環境では標準フォントへ
// フォールバックし、説明文は表示されない文字になるが操作自体は壊れない）。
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
    X(MenuNewScene, "空のシーンを新規作成します。現在のシーンは保存確認のあと閉じます。") \
    X(MenuOpenScene, "シーンファイルを選んで開きます。")                                 \
    X(MenuSaveScene, "現在のシーンを上書き保存します。")                                  \
    X(MenuSaveSceneAs, "現在のシーンを別のファイル名で保存します。")                      \
    X(MenuSetStartScene,                                                                  \
      "現在のシーンを、ゲーム開始時に最初に開くシーン（開始シーン）に設定します。")       \
    X(MenuBuildGame,                                                                      \
      "ゲームを配布できる形（実行ファイルとアセット）に書き出します。")                   \
    X(MenuExit, "エディタを終了します。未保存の変更がある場合は確認が出ます。")           \
    /* ---- メニュー: Edit ---- */                                                        \
    X(MenuUndo, "直前の編集を取り消します。")                                             \
    X(MenuRedo, "取り消した編集をやり直します。")                                         \
    X(MenuDuplicate, "選択中のエンティティを複製します。")                               \
    X(MenuDelete, "選択中のエンティティを削除します。")                                   \
    X(MenuFrameSelected, "選択中のエンティティが画面中央に来るようカメラを移動します。") \
    X(MenuPlayStop,                                                                       \
      "ゲームを実行します。実行中にもう一度押すと止まります。\nPlay中の変更はStopで元に戻ります。") \
    X(MenuPauseResume, "実行中のゲームを一時停止／再開します。")                         \
    X(MenuStepFrame,                                                                      \
      "一時停止中にゲームを1コマ（1/60秒）だけ進めます。\n押し続けると連続で進みます。") \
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
    X(MenuMultiViewport,                                                                  \
      "パネルをメインウィンドウの外へドラッグできるようにします。\n変更はエディタの再起動後に反映されます。") \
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
    X(FilterComponent, "このコンポーネントを持つエンティティだけを表示します。")         \
    X(FilterPrefabOnly, "プレハブのインスタンスだけを表示します。")                      \
    X(FilterRootsOnly, "親を持たないエンティティ（ルート）だけを表示します。")           \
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
    X(CreateLight, "光源（ライト）のエンティティを作ります。")                           \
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
    X(ProjectNewFolder, "assetsフォルダを作成します。")                                  \
    X(SceneEntryOpen, "このシーンを開きます。")                                           \
    X(AssetShowReferences, "このアセットが使われている場所を表示します。")               \
    X(AssetRename,                                                                        \
      "名前を変更します。参照しているシーンやプレハブのパスも自動で追随します。")       \
    X(AssetDelete,                                                                        \
      "削除します。使われている場合は参照先が警告として表示されます。")                   \
    X(AssetNewFolder, "この場所に新しいフォルダを作ります。")                            \
    X(AssetApply, "選択中のエンティティへこのアセットを適用します。")                    \
    X(AssetCreateEntity, "このアセットから新しいエンティティを作ります。")               \
    X(AssetInstantiate, "このプレハブのインスタンスをシーンへ配置します。")             \
    X(BreadcrumbFolder,                                                                   \
      "クリックでこのフォルダへ移動します。\nアセットをドロップするとこのフォルダへ移動できます。") \
    X(AssetTileHint,                                                                      \
      "ダブルクリックで適用、ドラッグでシーンやInspectorへ配置できます。")                \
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
    X(SectionLight, "光源（ライト）の欄です。シーンの明るさと影を決めます。")           \
    X(SectionCamera, "カメラの欄です。Gameパネルと実行時の見え方を決めます。")           \
    X(SectionRotator, "エンティティを自動で回し続けるための欄です。")                    \
    X(SectionCollider, "当たり判定の形を決める欄です。")                                 \
    X(SectionRigidbody, "重力や衝突で動く物理挙動の欄です。")                            \
    X(SectionScript, "C#スクリプトで動きを付けるための欄です。")                         \
    X(SectionUiElement, "画面に固定表示するUI（画像・文字・ボタン）の欄です。")           \
    /* ---- Mesh Renderer ---- */                                                          \
    X(MeshKind, "表示する図形の種類です。Custom (OBJ)でモデルファイルを使います。")      \
    X(MeshModel, "表示するモデルファイルです。クリックで選ぶか、ドロップで設定します。")  \
    X(MeshColor, "モデルの色です。テクスチャがある場合は色が掛け合わされます。")          \
    X(MeshCheckerTexture, "市松模様のテクスチャを表示します（UVの確認用）。")            \
    X(MeshTexture, "表面に貼る画像（テクスチャ）です。")                                 \
    X(MeshClearTexture, "テクスチャの設定を解除します。")                                \
    X(MeshUvRepeat, "テクスチャの繰り返し回数です。大きいほど模様が細かくなります。")    \
    X(MeshUseModelMaterial,                                                               \
      "モデルのマテリアル設定（粗さ・金属感など）を使います。\nオフにすると下の値で上書きします。") \
    X(MaterialRoughness,                                                                  \
      "表面の粗さです。0でつるつる（鏡のように反射）、1でざらざらになります。")          \
    X(MaterialMetallic,                                                                   \
      "金属感です。1に近いほど金属らしく、周りの色を強く反射します。")                   \
    X(EmissiveColor, "自ら光る色です。影の中でも光ります。")                             \
    X(EmissiveIntensity,                                                                  \
      "発光の強さです。大きいほど明るく光り、ブルームで滲んで見えます。")               \
    X(EmissiveTexture, "発光の模様を決める画像です。発光色と掛け合わされます。")         \
    X(EmissiveClearTexture, "発光テクスチャの設定を解除します。")                        \
    /* ---- Sprite Renderer ---- */                                                        \
    X(SpriteTexture, "表示する2D画像です。")                                              \
    X(SpriteColor, "画像に掛ける色です。透明度（アルファ）も設定できます。")              \
    X(SpriteSize, "表示する大きさ（幅・高さ）です。")                                    \
    X(SpriteFlipX, "画像を左右反転します。")                                              \
    X(SpriteFlipY, "画像を上下反転します。")                                              \
    X(SortingOrder,                                                                       \
      "描画の重なり順です。大きいほど手前に描かれます。")                                 \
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
    X(ParticleEmissionRate, "1秒あたりに発生する粒子の数です。")                         \
    X(ParticleBurstCount, "一斉放出（バースト）で一度に出す粒子の数です。")              \
    X(ParticleLifetimeMin, "粒子の寿命（秒）の最小値です。")                              \
    X(ParticleLifetimeMax, "粒子の寿命（秒）の最大値です。")                              \
    X(ParticleSpeedMin, "粒子の初速の最小値です。")                                       \
    X(ParticleSpeedMax, "粒子の初速の最大値です。")                                       \
    X(ParticleDirection, "粒子を飛ばす向きです。")                                        \
    X(ParticleSpreadAngle,                                                                \
      "飛ばす向きのばらつき（角度）です。大きいほど広がって飛びます。")                   \
    X(ParticleGravity, "粒子にかかる重力です。Yを負にすると下へ落ちます。")               \
    X(ParticleStartSize, "発生直後の粒子の大きさです。")                                  \
    X(ParticleEndSize, "寿命が終わる直前の粒子の大きさです。")                            \
    X(ParticleStartColor, "発生直後の粒子の色です。")                                     \
    X(ParticleEndColor, "寿命が終わる直前の粒子の色です。途中で滑らかに変わります。")     \
    X(ParticleRotationSpeed, "粒子が回る速さ（度/秒）です。")                             \
    X(ParticleLoop, "粒子の発生を繰り返します。")                                         \
    X(ParticlePlayOnStart, "ゲーム開始時に自動で発生を始めます。")                        \
    X(ParticleWorldSpace,                                                                 \
      "粒子をワールド座標に置きます。\nエンティティが動いても、発生済みの粒子はその場に残ります。") \
    X(ParticleBlendMode,                                                                  \
      "粒子の重なり方です。加算は光る表現、通常は半透明の表現に向いています。")           \
    X(ParticleEmitBurst, "バースト（粒子の一斉放出）を試しに実行します。")               \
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
    X(AnimatorPlay, "編集モードでモーションを再生します（確認用）。")                      \
    X(AnimatorStop, "モーションの再生を止めます。")                                       \
    X(AnimatorRootMotion,                                                                 \
      "モーションの移動をエンティティの移動へ反映するか決めます。\nその場再生では位置が動きません。") \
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
    X(AnimatorStateMotion, "このステートで再生するモーションファイルです。")             \
    X(AnimatorStateClip, "このステートで再生するクリップです。")                          \
    X(AnimatorStateSpeed, "このステートの再生速度です。")                                 \
    X(AnimatorStateLoop, "このステートのモーションを繰り返します。")                      \
    X(AnimatorStateRootMotion, "このステートのルートモーションの扱いです。")             \
    X(AnimatorDefaultState, "最初に再生されるステートです。")                             \
    X(AnimatorTransitionFrom, "遷移元のステートです。Any Stateはどの状態からでも遷移します。") \
    X(AnimatorTransitionTo, "遷移先のステートです。")                                     \
    X(AnimatorHasExitTime,                                                                \
      "モーションが終わるまで遷移を待つようにします。\nオフのときは条件が揃った時点で遷移します。") \
    X(AnimatorExitTime, "遷移を始める再生位置（0〜1の割合）です。")                      \
    X(AnimatorTransitionDuration, "ステートが切り替わるまでのブレンド時間（秒）です。")   \
    X(AnimatorCanInterrupt, "遷移の途中で別の遷移へ割り込めるようにします。")            \
    X(AnimatorCondParam, "条件に使うパラメータです。")                                    \
    X(AnimatorCondKind, "条件の比べ方（より大きい・等しいなど）です。")                   \
    X(AnimatorCondThreshold, "条件の境目となる値です。")                                  \
    X(AnimatorAddCondition, "遷移の条件を追加します。条件はすべて揃うと遷移します。")    \
    X(AnimatorAddTransition, "ステート間の遷移を追加します。")                            \
    X(AnimatorSpringEnabled,                                                              \
      "髪や衣装などの揺れ（スプリングボーン）を有効にします。")                           \
    X(AnimatorAutoDetectSpringBones,                                                      \
      "揺らすボーンを自動で見つけてチェーンを作成します。")                               \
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
    X(AnimatorLookAtWeight, "視線IKの効き具合です。0で無効、1で完全に向きます。")        \
    X(AnimatorChestWeight, "胸の回転への視線の配分です。")                                \
    X(AnimatorNeckWeight, "首の回転への視線の配分です。")                                \
    X(AnimatorHeadWeight, "頭の回転への視線の配分です。")                                \
    X(AnimatorMaxAngle, "視線を向けられる最大角度（度）です。")                           \
    X(AnimatorSmoothTime, "視線が対象へ追いつくまでの時間（秒）です。0で即座に向きます。") \
    X(AnimatorFootIkEnabled, "足を地面へ合わせるIKを有効にします。")                      \
    X(AnimatorFootRayLength, "足から地面を探すレイの長さです。")                          \
    X(AnimatorFootHeightOffset, "足の接地面の高さの調整です。0で自動計算します。")        \
    X(AnimatorPelvisAdjust, "足の高さに合わせて腰（骨盤）の高さも調整します。")           \
    X(AnimatorPlantHeight, "足が接地したとみなす高さです。")                              \
    X(AnimatorPlantSpeed, "足が接地したとみなす速さです。")                               \
    X(AnimatorIkChainEnabled, "このIKチェーンを有効にします。")                           \
    X(AnimatorIkRootBone, "IKの根元（付け根）のボーンです。")                             \
    X(AnimatorIkMidBone, "IKの中間（関節）のボーンです。")                                \
    X(AnimatorIkEndBone, "IKの先端（手先・足先）のボーンです。")                          \
    X(AnimatorIkTarget, "先端を近づける目標のエンティティです。")                         \
    X(AnimatorIkWeight, "IKの効き具合です。0で元のポーズ、1で目標へ完全に合わせます。")  \
    X(AnimatorAddIkChain, "IKチェーン（2ボーンIK）を追加します。")                        \
    X(DeleteEntry, "この項目を削除します。")                                              \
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
      "環境光（周りから回り込む光）の強さです。\n影の中の明るさに影響します。")           \
    X(LightCastShadow, "このライトで影を作ります。")                                      \
    X(LightShadowStrength, "影の濃さです。0で影が消え、1で最も濃くなります。")           \
    X(LightShadowDistance, "影を描く範囲（距離）です。広いほど遠くまで影が出ます。")      \
    X(LightShadowMapSize,                                                                 \
      "影の解像度です。大きいほど影が細かくなりますが、描画コストが上がります。")         \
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
      "すり抜ける当たり判定にします。\n衝突はしませんが、スクリプトで出入りを検出できます。") \
    X(RigidbodyVelocity, "現在の速度です。Play中に物理で変化します。")                    \
    X(RigidbodyUseGravity, "重力で落下するようになります。")                              \
    X(RigidbodyBounciness, "跳ね返りの強さです。0で跳ねず、1でよく跳ねます。")           \
    X(ScriptFile, "このエンティティの動きを決めるC#スクリプトです。")                    \
    X(ScriptOpen, "スクリプトファイルをエディタで開きます。")                             \
    X(ScriptClear, "スクリプトの設定を解除します。")                                     \
    X(ScriptCreate, "新しいC#スクリプトファイルを作成して設定します。")                   \
    /* ---- UI Element ---- */                                                             \
    X(UiKind, "UIの種類（画像・文字・ボタン）です。")                                     \
    X(UiAnchor,                                                                           \
      "画面のどの位置を基準にするかです。\n画面サイズが変わっても基準位置からの距離が保たれます。") \
    X(UiOffset, "基準位置（アンカー）からのずれ（ピクセル）です。")                       \
    X(UiSize, "UIの大きさ（ピクセル）です。")                                             \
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
    X(UiFontSize, "文字の大きさ（ピクセル）です。")                                       \
    X(UiTextColor, "文字の色です。")                                                      \
    X(UiAlignment, "文字の寄せ方（左・中央・右）です。")                                  \
    X(UiReferenceSize,                                                                    \
      "UI配置の基準となる画面サイズです。\n実際の画面サイズに合わせてUI全体が拡大縮小されます。") \
    /* ---- Scene 欄（空・環境光・ポストプロセス・フォグ） ---- */                         \
    X(SceneSkyHeader, "空の背景（スカイボックス）の設定です。")                           \
    X(SceneIblHeader, "空の色を環境光としてモデルへ反映する設定です。")                   \
    X(ScenePostHeader, "画面全体の仕上げ（明るさの調整と発光の滲み）の設定です。")       \
    X(SceneFogHeader, "遠くのものが霧に溶ける距離フォグの設定です。")                     \
    X(SkyEnabled, "空の背景を表示します。オフのときはクリア色が背景になります。")         \
    X(SkyMode, "空の作り方です。グラデーションか、パノラマ画像を使います。")              \
    X(SkyPanorama,                                                                        \
      "空に使うパノラマ画像（正距円筒図法）です。\n読み込めない場合はグラデーションになります。") \
    X(SkyZenithColor, "空のてっぺん（真上）の色です。")                                   \
    X(SkyHorizonColor, "地平線あたりの色です。フォグの色にも使われます。")               \
    X(SkyGroundColor, "地面側（下方向）の色です。")                                       \
    X(SkyGradientExponent,                                                                \
      "色の変化の急さです。大きいほど地平線近くで急に色が変わります。")                   \
    X(SkySun, "空に太陽の円盤を表示します。向きは方向性ライトに追随します。")             \
    X(SkySunSize, "太陽の円盤の大きさ（度）です。")                                       \
    X(SkySunIntensity, "太陽の明るさです。大きいほどブルームで光って見えます。")          \
    X(IblEnabled,                                                                         \
      "空の色でモデルを照らし、反射させる環境光（IBL）を有効にします。\nオフのときは固定色の環境光を使います。") \
    X(IblIntensity, "環境光の強さです。大きいほど空の色が強く反映されます。")             \
    X(PostEnabled,                                                                        \
      "HDR描画と仕上げ処理を有効にします。\nオフのときは従来の表示になります。")          \
    X(PostExposure, "画面全体の明るさ（露出）です。大きいほど明るくなります。")          \
    X(PostToneMapping,                                                                    \
      "明るい部分を滑らかに圧縮するトーンマッピング（ACES）を有効にします。\n白飛びを抑えた自然な階調になります。") \
    X(PostBloom, "明るい部分が光って滲むブルームを有効にします。")                       \
    X(PostBloomThreshold,                                                                 \
      "光らせる明るさの境目です。下げるほど多くの場所が光ります。")                       \
    X(PostBloomIntensity, "ブルームの滲みの強さです。")                                   \
    X(FogEnabled, "距離フォグを有効にします。遠くのものが霧の色に溶けていきます。")       \
    X(FogMode,                                                                            \
      "霧のかかり方です。Linearは距離で直線的に、\nExponentialは指数的に濃くなります。") \
    X(FogDensity, "霧の濃さです。大きいほど近くから霧がかかります。")                     \
    X(FogStartDistance, "霧がかかり始める距離です。")                                     \
    X(FogEndDistance, "霧で完全に見えなくなる距離です。")                                 \
    X(FogFollowHorizon,                                                                   \
      "霧の色を空の地平色に自動で合わせます。\n遠景が空へ自然に溶けます。")               \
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
    X(ConsoleAutoScroll, "新しいログが出たら自動で一番下までスクロールします。")          \
    X(ConsoleClear, "ログ表示をすべて消します。")                                         \
    X(ConsoleSearch, "ログを文字で絞り込みます。")                                        \
    X(ConsoleCopy, "選択中のログをクリップボードへコピーします。")                        \
    X(ConsoleOpenSource, "エラーが起きたスクリプトの該当行を開きます。")                  \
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
    X(SettingsSave, "設定を保存して閉じます。")                                           \
    X(SettingsCancel, "変更を破棄して閉じます。")                                         \
    /* ---- ショートカットウィンドウ ---- */                                               \
    X(ShortcutSearch, "コマンド名でショートカットを絞り込みます。")                       \
    X(ShortcutResetAll, "すべてのショートカットを初期設定に戻します。")                   \
    X(ShortcutChange, "このコマンドのキーを変更します。押したキーが割り当てられます。")    \
    X(ShortcutClear, "このコマンドのキー割り当てを外します。")                            \
    X(ShortcutReset, "このコマンドのキーを初期設定に戻します。")                          \
    /* ---- カメラブックマーク ---- */                                                     \
    X(BookmarkName, "ブックマークの名前です。省略できます。")                              \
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
    X(RecoveryDiscard, "この自動保存データを破棄します。")                                \
    X(RecoveryDiscardAll, "すべての自動保存データを破棄します。")                          \
    X(RecoveryKeepLater, "今は決めず、次回起動時にまた確認します。")                     \
    X(AssetRenameConfirm,                                                                 \
      "名前を変更します。参照しているシーンやプレハブのパスも自動で追随します。")       \
    X(AssetDeleteConfirm, "このアセットを削除します。元に戻せません。")                   \
    X(DialogCancel, "操作を取り消します。")                                               \
    X(ConfirmButton, "名前の変更を確定します。")

#define MUDX_TOOLTIP_DEFINE(name, text) inline constexpr const char* kTip##name = text;
MUDX_TOOLTIP_LIST(MUDX_TOOLTIP_DEFINE)
#undef MUDX_TOOLTIP_DEFINE

// 全説明文の一覧（網羅確認テスト用）。
inline constexpr const char* kAllTooltipTexts[] = {
#define MUDX_TOOLTIP_ENTRY(name, text) kTip##name,
    MUDX_TOOLTIP_LIST(MUDX_TOOLTIP_ENTRY)
#undef MUDX_TOOLTIP_ENTRY
};

// 直前の項目にマウスを乗せたら説明を表示する。
// 無効化された項目でも表示され、表示までの遅延はImGui標準の挙動になる。
inline void ItemTip(const char* text) {
    ImGui::SetItemTooltip("%s", text);
}

// 数値欄用の説明。操作のヒントを末尾に添える。
inline void NumericItemTip(const char* text) {
    ImGui::SetItemTooltip("%s\nドラッグで変更、Ctrl+クリックで数値を直接入力できます。",
                          text);
}

} // namespace MuDX::Editor
