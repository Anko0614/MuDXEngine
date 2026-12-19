#pragma once

#include <cctype>
#include <cstddef>
#include <string>
#include <vector>

#include "EditorTooltips.h"
#include "Shortcuts.h"
#include "imgui.h"

namespace MuDX::Editor {

// ヘルプウィンドウ（エディタの機能一覧と説明）。
//
// 説明文は、ツールチップと内容が一致する項目では EditorTooltips.h の
// 定数をそのまま参照し、同じ文言を二重管理しない。複数の説明を
// まとめる必要がある項目だけ、ここに文を書く（数値・既定値・条件は
// 実コードで確認したものだけを書く）。
// ショートカット一覧は ShortcutCommands() と現在の割り当てから
// その場で生成するため、カスタマイズ後の割り当てがそのまま表示される。

// ヘルプ項目1件。shortcutId があれば、現在のキー割り当てを併記する。
struct HelpEntry {
    const char* title;      // 項目名
    const char* howTo;      // 操作方法（メニュー／ボタン／キー）
    const char* body;       // 何ができるかの説明
    const char* shortcutId; // 対応するショートカットコマンドID（無ければ nullptr）
};

// ヘルプのカテゴリ1件。isShortcutList のカテゴリは、項目の代わりに
// 現在のショートカット割り当て一覧を表示する。
struct HelpCategory {
    const char* name;
    const HelpEntry* entries;
    std::size_t entryCount;
    bool isShortcutList;
};

// ウィンドウの固定文言（エディタフォントのグリフ範囲へ足すため定数化する）。
inline constexpr const char* kHelpWindowTexts[] = {
    "エディタの機能と操作の説明です。キーワードで絞り込めます。各項目をクリックすると説明が開きます。",
    "キーワードで絞り込み（例： プレハブ、影、Play）",
    "操作方法：",
    "ショートカット：",
    "（未割り当て）",
    "該当する項目がありません。キーワードを変えてみてください。",
    "キー割り当ては Edit > Shortcuts... で変更できます。変更はこの一覧にもすぐ反映されます。",
    "変更できない操作： Ctrlキーを押している間のギズモスナップ、右ボタン+WASD/QEのカメラ飛行（Shiftで高速）、Ctrl+クリック／Shift+クリックの複数選択、EscでのHierarchyドラッグ取消。",
    "ショートカットを変更...",
    "機能",
    "キー",
    "有効な場面",
    "編集中のみ",
    "Play中のみ",
    "常時",
};

namespace detail {

inline constexpr HelpEntry kHelpGettingStarted[] = {
    {"新しいプロジェクトを作る", "File > New Project...", kTipMenuNewProject, nullptr},
    {"プロジェクトを開く",
     "File > Open Project...（最近使ったものは File > Recent Projects）",
     kTipMenuOpenProject, nullptr},
    {"シーンを作る・開く",
     "File > New Scene / Open Scene...（最近使ったものは File > Recent Scenes）",
     kTipMenuNewScene, nullptr},
    {"シーンを保存する", "File > Save Scene / Save Scene As...", kTipMenuSaveScene,
     "save_scene"},
    {"開始シーンを設定する", "File > Set Current Scene as Start Scene",
     kTipMenuSetStartScene, nullptr},
    {"プロジェクト設定", "File > Project Settings...", kTipMenuProjectSettings, nullptr},
    {"ゲームを書き出す（Build Game）", "File > Build Game...",
     "ゲームを配布できる形（実行ファイルとアセット）に書き出します。C#スクリプトを使うゲームでは、遊ぶ側のPCにも .NET 8 以降のランタイムが必要です。",
     nullptr},
    {"エディタを終了する", "File > Exit", kTipMenuExit, nullptr},
};

inline constexpr HelpEntry kHelpSceneEditing[] = {
    {"エンティティを作る",
     "Hierarchyの空き領域を右クリック > Create Empty / Create Cube など（エンティティを右クリック > Create Child で子として作成）",
     "空のエンティティや、キューブ・球・円柱・平面・スプライト・パーティクル・音声・テキスト・カメラ・ライト・UIなどを作れます。",
     nullptr},
    {"選択する",
     "Sceneビューでクリック（Ctrl+クリック／Shift+クリックで複数選択、ドラッグで範囲選択）。Hierarchyの名前をクリックしても選択できます",
     "選択中のエンティティは輪郭線で表示され、Inspectorで編集できます。複数選択するとまとめて移動・整列できます。",
     nullptr},
    {"ギズモで移動・回転・拡大縮小する",
     "ツールバーの Move / Rotate / Scale ボタンでツールを選び、Sceneビューのギズモをドラッグ",
     "移動・回転・拡大縮小の3つのツールがあります。Localにチェックするとギズモの軸がエンティティ自身の向きに合い、オフのときは世界の軸（X/Y/Z）に合います。",
     "gizmo_move"},
    {"スナップ（刻みで止める）",
     "ツールバーの Snap チェックと Move / Rot / Scale の刻み欄（Ctrlキーを押している間も一時的に有効）",
     "移動・回転・拡大縮小を決まった刻みで止まるようにします。初期値は移動0.25、回転15度、拡縮0.1で、ツールバーの欄で変更できます。",
     nullptr},
    {"選択へカメラを寄せる", "Edit > Frame Selected", kTipMenuFrameSelected,
     "frame_selected"},
    {"複製・削除する", "Edit > Duplicate / Delete（Hierarchyの右クリックメニューからも可）",
     "選択中のエンティティを複製します。削除は Edit > Delete です。どちらもUndoで戻せます。",
     "duplicate"},
    {"親子関係と並び替え",
     "Hierarchyでエンティティをドラッグ（行の前後で並び替え、行の上へ落とすと子になる。Escで取消）。Inspectorの Parent 欄でも付け替えできます",
     kTipInspectorParent, nullptr},
    {"整列・等間隔配置", "複数選択してツールバーの Align ボタン、または Edit > Align / Distribute",
     "選択全体の端や中央に、各エンティティの端や中央を揃えます。等間隔配置は両端を動かさず、間の隙間を等しくします（3個以上選択）。整列は2個以上選択してください。1回のUndoでまとめて戻せます。",
     nullptr},
    {"Undo/Redoと履歴", "Edit > Undo / Redo、履歴の一覧は View > Undo History",
     "直前の編集を取り消したり、やり直したりできます。Undo Historyパネルでは操作名の一覧から、クリックでその時点へまとめて移動できます。履歴は最大100件まで保持されます。",
     "undo"},
    {"Hierarchyの検索と絞り込み", "Hierarchy上部の検索欄と Filters ボタン",
     "名前でエンティティを絞り込みます（部分一致）。一致したエンティティとその親が表示されます。Filtersでは持っているコンポーネントの種類などでも絞り込めます。",
     nullptr},
    {"Inspectorで値を編集する",
     "Inspectorの各欄（数値欄はドラッグで変更、Ctrl+クリックで直接入力）",
     "選択中のエンティティの位置・回転・大きさや、各コンポーネントの設定を編集します。欄の見出しをクリックすると開閉でき、見出し行の Remove でコンポーネントを取り外せます。複数選択時は値の差分をまとめて編集できます。",
     nullptr},
    {"コンポーネントを追加する", "Inspector下部の Add Component ボタン",
     kTipAddComponent, nullptr},
};

inline constexpr HelpEntry kHelpCameraViews[] = {
    {"SceneビューとGameビュー", "View > Scene / Game で表示切替",
     "Sceneは編集用ビューで、ギズモや選択輪郭が表示されます。Gameはメインカメラから見たゲーム画面のプレビューです。Play中はGameに実行中の映像が表示され、Sceneでも選択やカメラ操作ができます。",
     nullptr},
    {"カメラを動かす",
     "Sceneビューで右ボタンを押しながらドラッグ（回転）と WASD/QE（移動、Shiftで高速）。中ボタンドラッグで平行移動、ホイールで前後移動",
     "右ボタンを押している間だけ視点回転と移動が効きます。平行投影中は注視点を中心に回り、WASDは画面平面の移動になります。",
     nullptr},
    {"軸方向ビューと平行投影",
     "View > Front / Back / Right / Left / Top / Bottom、Perspective / Orthographic",
     "この方向からシーンを見ます（平行投影になります）。平行投影は遠近感のない見え方で、寸法の確認や2D的な配置に向いています。Perspectiveで通常の見え方に戻ります。",
     "view_front"},
    {"カメラブックマーク",
     "Sceneパネルの Views ボタン。スロットは Ctrl+1〜9 で保存、1〜9 で呼び出し（初期設定）",
     "現在のカメラ位置と向きを名前付きで保存し、あとでその視点へ戻れます。ブックマークはシーンごとに保存されます。",
     "bookmark_recall_1"},
    {"2D表示", "Sceneパネルの 2D チェック", kTipSceneView2D, nullptr},
    {"Gameパネルの画面比率", "Gameパネルの比率選択（Free / 16:9 / 16:10 / 4:3 / 1:1）",
     kTipGameAspect, nullptr},
    {"マルチビューポート", "View > Multi-Viewport", kTipMenuMultiViewport, nullptr},
};

inline constexpr HelpEntry kHelpAssetsPrefabs[] = {
    {"アセットを取り込む", "Projectパネルの Import Asset... ボタン",
     kTipProjectImportAsset, nullptr},
    {"アセットを配置・適用する",
     "ProjectからSceneビューやInspectorへドラッグ。ダブルクリックでも適用できます",
     kTipAssetTileHint, nullptr},
    {"名前変更・削除・フォルダ移動",
     "Projectでアセットを右クリック（Rename / Delete / New Folder）。ドラッグでフォルダへ移動",
     "名前を変更すると、参照しているシーン・プレハブ・プロジェクト設定のパスも追随します。削除するときは、使われている場所が警告として表示されます。",
     nullptr},
    {"Projectの表示（リスト／グリッド）",
     "Projectパネルの表示切替ボタン。グリッドではフォルダをダブルクリックで中へ入ります",
     kTipProjectViewGrid, nullptr},
    {"プレハブを作る", "Hierarchyでエンティティを右クリック > Create Prefab",
     kTipHierarchyCreatePrefab, nullptr},
    {"プレハブを配置する", "Projectでプレハブをダブルクリック、またはSceneビューへドラッグ",
     kTipAssetInstantiate, nullptr},
    {"プレハブへ書き戻す（Apply / Revert / Unpack）", "Inspectorの Prefab 欄",
     "Applyはこのインスタンスの変更をプレハブ本体へ書き戻し、同じプレハブの他のインスタンスにも反映します。Revertは変更を破棄して本体の内容へ戻し、Unpackはつながりを切って通常のエンティティにします。",
     nullptr},
    {"アセットの参照先を見る",
     "View > Asset References、またはProjectで右クリック > Show References",
     "選択中のアセットが、どのシーン・プレハブ・エンティティで使われているかを表示します。項目をクリックすると、その場所へ移動して選択できます。",
     nullptr},
    {"インポート設定（圧縮・LOD）",
     "Projectでテクスチャ/モデルを選択し、Inspectorの Import Settings 欄",
     "テクスチャの圧縮形式（BC7/BC5等）・最大サイズ・色空間・ミップ生成と、モデルのLOD生成を設定できます。設定はアセット名+.meta.json に保存され、変換結果は .mudx/import/ にキャッシュされます。Apply & Reimport で反映され、Build Gameでは変換済みデータが同梱されます。",
     nullptr},
    {"LOD（距離で形状を軽くする）",
     "モデルの Import Settings で生成。Mesh Renderer 欄の LOD Bias / Forced LOD で調整",
     "遠くのモデルは三角形を減らした形状（LOD1/LOD2）で描かれ、描画負荷を下げます。LOD Biasを上げると遠くまで細かい形状で描きます。影は常に元の形状（LOD0）で描かれます。",
     nullptr},
};

inline constexpr HelpEntry kHelpPlayDebug[] = {
    {"Play / Stop", "ツールバーの Play ボタン、または Edit > Play", kTipMenuPlayStop,
     "play_toggle"},
    {"一時停止・コマ送り・再生速度",
     "Play中にツールバーの Pause / Step ボタンと速度スライダー（0.1〜2.0倍）",
     "実行中のゲームを一時停止／再開できます。Stepは1コマ（1/60秒）だけ進めます。速度スライダーで進行速度を変えられます（1.0xが通常速度）。",
     "toggle_pause"},
    {"Play中に値を編集する", "Play中にInspectorで値を変更。残したい値は Copy to Edit Scene ボタン",
     kTipCopyToEditScene, nullptr},
    {"コンソール", "Consoleパネル（Info / Warning / Error フィルタ、検索、Collapse）",
     "ログを表示します。レベルで絞り込んだり、同じ内容のログを1行にまとめて件数を表示したりできます。スクリプトのエラーログはクリックで該当ファイルを開けます（該当行への移動はVS Codeがある場合のみ）。",
     nullptr},
    {"シーン統計", "View > Scene Stats",
     "エンティティ数、三角形数、ドローコール数、FPSなどの描画コストと、三角形数の多いエンティティの一覧を表示します。一覧の項目をクリックするとそのエンティティを選択できます。",
     nullptr},
    {"C#スクリプト", "Inspectorの Script 欄で Create Script（Open Scriptで編集）",
     "ScriptBehaviourを継承したクラスを書き、クラス名はファイル名と一致させます。Play時に自動でコンパイルされ、エラーはConsoleに表示されます。実行には .NET 8 以降のランタイムが必要です。",
     nullptr},
};

inline constexpr HelpEntry kHelpRendering[] = {
    {"空（スカイボックス）", "Inspectorの Scene 欄 > Sky",
     "空の背景を表示します。グラデーション（天頂・地平・地面の色と太陽）か、パノラマ画像（正距円筒図法）を使えます。パノラマを読み込めない場合はグラデーションになります。",
     nullptr},
    {"環境光（IBL）", "Inspectorの Scene 欄 > IBL", kTipIblEnabled, nullptr},
    {"ポストプロセス（HDR・ブルーム・ACES）", "Inspectorの Scene 欄 > Post Process",
     "HDR描画と仕上げ処理を有効にします。露出で画面全体の明るさを調整し、ACESトーンマッピングで白飛びを抑え、ブルームで明るい部分を光ってにじませます。",
     nullptr},
    {"距離フォグ", "Inspectorの Scene 欄 > Fog",
     "遠くのものが霧の色に溶けていきます。Linearは距離で直線的に（初期値： 開始10m、終了60m）、Exponentialは指数的に濃くなります（初期値： 密度0.02）。霧の色は空の地平色に自動で合わせられます。",
     nullptr},
    {"発光マテリアル", "Mesh Renderer欄の Emissive（色・強さ・テクスチャ）",
     "自ら光る色と強さを設定します。影の中でも光り、ブルーム有効時はにじんで見えます。発光色が黒のときは光りません。",
     nullptr},
    {"ライトの種類とマルチライト", "Light欄の Type / Range / Spot Inner・Outer Angle",
     "ライトは複数置けます。Directionalは全体を照らす方向性ライト、Pointは全方向へ放射する点光源、Spotは前方へ円錐状に放射する光源です。PointとSpotはRangeの距離まで届き、距離とともに暗くなります。局所ライトは最大256灯、方向性ライトは最大8灯まで描画に使われ、超えた分は近い・強いライトが優先されます。選択中のPointとSpotは届く範囲が枠で表示されます。",
     nullptr},
    {"影", "Light欄の Cast Shadow、Shadow Strength / Distance / Map Size",
     "このライトで影を作ります。影は方向性1灯・スポット4灯・ポイント4灯まで描かれ、上限を超えた場合はInspectorに理由が表示されます。Shadow Distanceは方向性ライトでカメラを中心に影を描く範囲です。スポットとポイントの影はRangeの範囲に描かれます。",
     nullptr},
    {"アンチエイリアス（MSAA）",
     "File > Project Settings... の MSAA（Off / 2x / 4x / 8x、初期値4x）",
     kTipSettingsMsaa, nullptr},
    {"マテリアルの粗さ・金属感", "Mesh Renderer欄の Roughness / Metallic",
     "粗さは0でつるつる（鏡のように反射）、1でざらざらになります。金属感は1に近いほど金属らしく、周りの色を強く反射します。モデルのマテリアル設定を使うかどうかも切り替えられます。",
     nullptr},
    {"PBRテクスチャ（法線・粗さ・金属感・AO）",
     "Mesh Renderer欄の Normal / Roughness / Metallic / AO Texture",
     "質感の模様を画像で決められます。チャンネルの割り当ては、AO（環境遮蔽）はR成分、粗さはG成分、金属感はB成分です。グレースケールの単体画像でも、ORM画像（R:AO、G:粗さ、B:金属感）を3つのスロットへ同じ画像で設定しても使えます。AOは環境光だけを弱め、くぼみを暗くします。テクスチャ未設定のスロットはモデルの質感が使われます。FBXモデルのPBRマップは自動で取り込まれます。",
     nullptr},
    {"マテリアルアセット", "Mesh Renderer欄の Material / Create Material",
     "質感を .material.json ファイルとして共有できます。Materialスロットへ割り当てると、同じマテリアルを使う全てのエンティティへ編集が即時反映されます。編集は確定時にファイルへ保存され、Undoで戻せます（作成したファイル自体はUndoで消えません）。Create Materialで現在の見た目から作成できます。Projectパネルでは右クリックの New Material でも作成できます。",
     nullptr},
};

inline constexpr HelpEntry kHelpAnimation[] = {
    {"モーションを再生する", "Animator欄で Motion を設定（Play On Startで開始時に自動再生）",
     "ボーンアニメーションのモーションファイル（FBX）を設定します。モーションが無いときは呼吸や頭の揺れ（アイドル）やまばたきも使えます。",
     nullptr},
    {"プレビューで確認する", "Animator欄のプレビュー（再生／一時停止、再生位置のドラッグ、速度）",
     kTipPreviewPlayPause, nullptr},
    {"ステートマシン", "Animator欄でステートと遷移、パラメータ（Float / Bool / Trigger）を設定",
     "モーションの状態（ステート）と、その切り替わり（遷移）を条件付きでつなげます。パラメータはスクリプトから名前で操作できます。条件はすべて揃うと遷移します。",
     nullptr},
    {"揺れ（スプリングボーン）", "Animator欄の Spring（Auto Detectで自動検出）",
     "髪や衣装などの揺れを有効にします。Auto Detectで揺らすボーンを自動で見つけてチェーンを作成できます（既存のチェーンは置き換えられます）。硬さ・減衰・重力の倍率で揺れ方を調整します。",
     nullptr},
    {"IK（視線・足・2ボーン）", "Animator欄の Look At / Foot IK / IK Chains",
     "視線を対象へ向けるIK、足を地面へ合わせるIK、手先・足先を目標へ近づける2ボーンIKが使えます。効き具合（Weight）で元のポーズとの混ざり具合を調整します。",
     nullptr},
    {"ルートモーション", "Animator欄の Root Motion", kTipAnimatorRootMotion, nullptr},
};

inline constexpr HelpEntry kHelpTroubleshooting[] = {
    {"テクスチャが白く表示される", "（操作は不要です）",
     "テクスチャは読み込み中、白で表示されます。読み込みが終わると自動で切り替わるので、少し待ってください。大きな画像ほど時間がかかります。スカイボックスのパノラマも、読み込み中や読み込めない場合はグラデーション表示になります。",
     nullptr},
    {"影が出ない", "Light欄の Cast Shadow と理由表示を確認",
     "Cast Shadowが有効か、Shadow Strengthが0でないかを確認してください。方向性ライトは対象がShadow Distanceの範囲内か、スポットとポイントはRangeの範囲内かも確認してください。影の上限（方向性1灯・スポット4灯・ポイント4灯）を超えている場合は、Light欄に理由が表示されます。",
     nullptr},
    {"発光させたのに光らない", "Mesh Renderer欄の Emissive Color を確認",
     "発光色が黒（0,0,0）のときは、強さを上げても光りません。FBXの取り込みでも、発光色が黒のマテリアルは発光なしとして扱われます。発光色に色を設定してください。",
     nullptr},
    {"Play中の変更が消えた", "Play中にInspectorの Copy to Edit Scene",
     "Play中の変更はStopで元に戻ります。残したい値は、Play中にInspectorのCopy to Edit Sceneで編集用シーンへコピーしてください。なお、エンティティの追加・削除・付け替えなどの構造変更はPlay中できません。",
     nullptr},
    {"整列・等間隔配置ができない", "エンティティを複数選択する",
     "整列には2個以上、等間隔配置には3個以上のエンティティを選択してください。Play中は使えません。親子を同時に選択した場合は、親側だけが動きます。",
     nullptr},
    {"エディタが落ちた・固まった後の復旧", "次回起動時の復旧ダイアログ",
     "編集中のシーンは自動保存されます（初期値は2分間隔。File > Project Settings... で変更できます）。次回起動時に復旧ダイアログが出たら、Recoverで自動保存の内容を読み込めます。Discardで破棄、Keep for Laterで次回また確認できます。",
     nullptr},
    {"スクリプトのエラーが出る", "Consoleパネルでエラーログをクリック",
     "Play時にコンパイルされ、エラーはConsoleに表示されます。エラーログをクリックすると該当ファイルを開けます（該当行への移動はVS Codeがある場合のみ）。なお、スクリプト内の無限ループ（while (true) など）はエディタごと固まるので、ループには終了条件を書いてください。",
     nullptr},
    {"書き出したゲームが起動しない", "遊ぶ側のPCの環境を確認",
     "C#スクリプトを使うゲームでは、遊ぶ側のPCにも .NET 8 以降のランタイムが必要です。インストールされているか確認してください。",
     nullptr},
};

template <std::size_t N>
constexpr std::size_t HelpEntryCount(const HelpEntry (&)[N]) {
    return N;
}

} // namespace detail

// ヘルプのカテゴリ一覧（表示順）。
inline const std::vector<HelpCategory>& HelpCategories() {
    static const std::vector<HelpCategory> categories = {
        {"はじめに", detail::kHelpGettingStarted,
         detail::HelpEntryCount(detail::kHelpGettingStarted), false},
        {"シーン編集", detail::kHelpSceneEditing,
         detail::HelpEntryCount(detail::kHelpSceneEditing), false},
        {"カメラとビュー", detail::kHelpCameraViews,
         detail::HelpEntryCount(detail::kHelpCameraViews), false},
        {"アセットとプレハブ", detail::kHelpAssetsPrefabs,
         detail::HelpEntryCount(detail::kHelpAssetsPrefabs), false},
        {"Playとデバッグ", detail::kHelpPlayDebug,
         detail::HelpEntryCount(detail::kHelpPlayDebug), false},
        {"描画の設定", detail::kHelpRendering,
         detail::HelpEntryCount(detail::kHelpRendering), false},
        {"アニメーション", detail::kHelpAnimation,
         detail::HelpEntryCount(detail::kHelpAnimation), false},
        {"ショートカット一覧", nullptr, 0, true},
        {"困ったとき", detail::kHelpTroubleshooting,
         detail::HelpEntryCount(detail::kHelpTroubleshooting), false},
    };
    return categories;
}

// ヘルプで表示する全文字列（エディタフォントのグリフ範囲へ足すため）。
inline std::vector<const char*> HelpAllTexts() {
    std::vector<const char*> texts;
    for (const char* text : kHelpWindowTexts) {
        texts.push_back(text);
    }
    for (const HelpCategory& category : HelpCategories()) {
        texts.push_back(category.name);
        for (std::size_t i = 0; i < category.entryCount; ++i) {
            texts.push_back(category.entries[i].title);
            texts.push_back(category.entries[i].howTo);
            texts.push_back(category.entries[i].body);
        }
    }
    return texts;
}

// ASCII英字だけを小文字化する（日本語のバイト列はそのままにする）。
inline std::string HelpLowerAscii(const char* text) {
    std::string lowered;
    if (!text) {
        return lowered;
    }
    for (const char* p = text; *p; ++p) {
        lowered += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
    }
    return lowered;
}

// 小文字化済み検索語が部分一致するか（空の検索語は常に一致）。
inline bool HelpTextContains(const char* text, const std::string& loweredQuery) {
    if (loweredQuery.empty()) {
        return true;
    }
    return HelpLowerAscii(text).find(loweredQuery) != std::string::npos;
}

// ショートカットコマンドが検索語に一致するか
// （コマンド名・ID・現在のキー表記のいずれか）。
inline bool HelpShortcutMatches(const ShortcutCommand& command,
                                const ShortcutManager& shortcuts,
                                const std::string& loweredQuery) {
    if (loweredQuery.empty()) {
        return true;
    }
    const std::string label = shortcuts.BindingLabel(shortcuts.GetBinding(command.id));
    return HelpTextContains(command.name, loweredQuery) ||
           HelpTextContains(command.id, loweredQuery) ||
           HelpTextContains(label.c_str(), loweredQuery);
}

// 項目が検索語に一致するか（項目名・操作方法・説明・対応ショートカット）。
inline bool HelpEntryMatches(const HelpEntry& entry, const ShortcutManager& shortcuts,
                             const std::string& loweredQuery) {
    if (loweredQuery.empty()) {
        return true;
    }
    if (HelpTextContains(entry.title, loweredQuery) ||
        HelpTextContains(entry.howTo, loweredQuery) ||
        HelpTextContains(entry.body, loweredQuery)) {
        return true;
    }
    if (entry.shortcutId) {
        const ShortcutCommand* command = shortcuts.FindCommand(entry.shortcutId);
        if (command && HelpShortcutMatches(*command, shortcuts, loweredQuery)) {
            return true;
        }
    }
    return false;
}

// カテゴリ内に検索語へ一致する項目があるか。
// カテゴリ名自体が一致した場合は全項目を表示する。
inline bool HelpCategoryHasMatch(const HelpCategory& category,
                                 const ShortcutManager& shortcuts,
                                 const std::string& loweredQuery) {
    if (loweredQuery.empty() || HelpTextContains(category.name, loweredQuery)) {
        return true;
    }
    if (category.isShortcutList) {
        for (const ShortcutCommand& command : ShortcutCommands()) {
            if (HelpShortcutMatches(command, shortcuts, loweredQuery)) {
                return true;
            }
        }
        return false;
    }
    for (std::size_t i = 0; i < category.entryCount; ++i) {
        if (HelpEntryMatches(category.entries[i], shortcuts, loweredQuery)) {
            return true;
        }
    }
    return false;
}

// 説明文中の「\n」の文字列表現を改行へ直す
// （ツールチップ定数の一部にエスケープされた改行が含まれるため）。
inline std::string HelpNormalizeBody(const char* text) {
    std::string normalized;
    if (!text) {
        return normalized;
    }
    for (const char* p = text; *p; ++p) {
        if (p[0] == '\\' && p[1] == 'n') {
            normalized += '\n';
            ++p;
        } else {
            normalized += *p;
        }
    }
    return normalized;
}

// ショートカットの有効な場面の表示名。
inline const char* HelpShortcutContextName(ShortcutContext context) {
    switch (context) {
    case ShortcutContext::EditOnly:
        return kHelpWindowTexts[12];
    case ShortcutContext::PlayOnly:
        return kHelpWindowTexts[13];
    case ShortcutContext::Always:
        return kHelpWindowTexts[14];
    }
    return kHelpWindowTexts[14];
}

// ヘルプウィンドウの表示状態。
struct HelpWindowState {
    char searchBuffer[128] = {};
};

// ヘルプウィンドウの描画結果。
struct HelpWindowResult {
    bool openShortcutsRequested = false; // 「ショートカットを変更...」が押された
};

// ヘルプウィンドウの中身を描く（ウィンドウの Begin/End は呼び出し側）。
// visibleEntryTitles には、絞り込み後に表示した項目名を記録する
// （テスト用。通常の描画では使わない）。
inline HelpWindowResult DrawHelpWindowContent(
    const ShortcutManager& shortcuts, HelpWindowState& state,
    std::vector<std::string>* visibleEntryTitles = nullptr,
    std::vector<ImVec2>* categoryHeaderCenters = nullptr, ImVec2* searchCenter = nullptr,
    ImVec2* changeShortcutsCenter = nullptr) {
    HelpWindowResult result;

    ImGui::TextWrapped("%s", kHelpWindowTexts[0]);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##HelpSearch", kHelpWindowTexts[1], state.searchBuffer,
                             sizeof(state.searchBuffer));
    ItemTip(kTipHelpSearch);
    if (searchCenter) {
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        *searchCenter = {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f};
    }

    const std::string loweredQuery = HelpLowerAscii(state.searchBuffer);
    const bool searching = !loweredQuery.empty();
    bool anyVisible = false;

    ImGui::BeginChild("HelpBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    const std::vector<HelpCategory>& categories = HelpCategories();
    for (std::size_t categoryIndex = 0; categoryIndex < categories.size();
         ++categoryIndex) {
        const HelpCategory& category = categories[categoryIndex];
        if (!HelpCategoryHasMatch(category, shortcuts, loweredQuery)) {
            continue;
        }
        anyVisible = true;
        const bool categoryNameMatches =
            searching && HelpTextContains(category.name, loweredQuery);
        if (searching) {
            ImGui::SetNextItemOpen(true);
        }
        const ImGuiTreeNodeFlags headerFlags =
            categoryIndex == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0;
        const bool headerOpen = ImGui::CollapsingHeader(category.name, headerFlags);
        if (categoryHeaderCenters) {
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            categoryHeaderCenters->push_back(
                {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f});
        }
        if (!headerOpen) {
            continue;
        }
        ImGui::PushID(static_cast<int>(categoryIndex));

        if (category.isShortcutList) {
            // 現在の割り当てで一覧表示する（カスタマイズ後も追随する）。
            const ImGuiTableFlags tableFlags =
                ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg;
            if (ImGui::BeginTable("HelpShortcutTable", 3, tableFlags)) {
                ImGui::TableSetupColumn(kHelpWindowTexts[9],
                                        ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(kHelpWindowTexts[10],
                                        ImGuiTableColumnFlags_WidthFixed, 160.0f);
                ImGui::TableSetupColumn(kHelpWindowTexts[11],
                                        ImGuiTableColumnFlags_WidthFixed, 90.0f);
                ImGui::TableHeadersRow();
                for (const ShortcutCommand& command : ShortcutCommands()) {
                    if (!categoryNameMatches &&
                        !HelpShortcutMatches(command, shortcuts, loweredQuery)) {
                        continue;
                    }
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(command.name);
                    ImGui::TableNextColumn();
                    const std::string label =
                        shortcuts.BindingLabel(shortcuts.GetBinding(command.id));
                    ImGui::TextUnformatted(label.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled("%s", HelpShortcutContextName(command.context));
                    if (visibleEntryTitles) {
                        visibleEntryTitles->push_back(command.name);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::TextWrapped("%s", kHelpWindowTexts[6]);
            ImGui::TextWrapped("%s", kHelpWindowTexts[7]);
            if (ImGui::Button(kHelpWindowTexts[8])) {
                result.openShortcutsRequested = true;
            }
            if (changeShortcutsCenter) {
                const ImVec2 min = ImGui::GetItemRectMin();
                const ImVec2 max = ImGui::GetItemRectMax();
                *changeShortcutsCenter = {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f};
            }
            ItemTip(kTipHelpOpenShortcuts);
            ImGui::PopID();
            continue;
        }

        for (std::size_t i = 0; i < category.entryCount; ++i) {
            const HelpEntry& entry = category.entries[i];
            if (!categoryNameMatches &&
                !HelpEntryMatches(entry, shortcuts, loweredQuery)) {
                continue;
            }
            if (visibleEntryTitles) {
                visibleEntryTitles->push_back(entry.title);
            }
            if (searching) {
                ImGui::SetNextItemOpen(true);
            }
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::TreeNode(entry.title)) {
                ImGui::TextWrapped("%s%s", kHelpWindowTexts[2], entry.howTo);
                const std::string body = HelpNormalizeBody(entry.body);
                ImGui::TextWrapped("%s", body.c_str());
                if (entry.shortcutId) {
                    const std::string label = shortcuts.ShortcutLabel(entry.shortcutId);
                    ImGui::TextDisabled("%s%s", kHelpWindowTexts[3],
                                        label.empty() ? kHelpWindowTexts[4]
                                                      : label.c_str());
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    if (!anyVisible) {
        ImGui::TextDisabled("%s", kHelpWindowTexts[5]);
    }
    ImGui::EndChild();
    return result;
}

} // namespace MuDX::Editor
