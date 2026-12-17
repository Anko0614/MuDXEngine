# MuDXEngine

[![Build](https://github.com/Anko0614/MuDXEngine/actions/workflows/build.yml/badge.svg)](https://github.com/Anko0614/MuDXEngine/actions/workflows/build.yml)

C++20 + DirectX 11 のゲームエンジンと、そのエディタです。
UnityやUnrealのように、エディタでシーンを作り、ゲームとしてビルドできます。

## 構成

ソリューション `MuDXEngine.slnx` には3つのプロジェクトがあります。

| プロジェクト | 役割 |
|---|---|
| MuDXEngine | エンジン本体（静的ライブラリ）。描画、入力、シーン、シリアライズ |
| MuDXEditor | エディタソフト。シーンの編集・保存・再生・ビルド |
| MuDXPlayer | ゲーム実行用プレイヤー。ビルド出力の実体 |

## ビルドと起動

1. Visual Studio で `MuDXEngine.slnx` を開く
2. 構成を `Debug / x64`（または `Release / x64`）にしてソリューションをビルドする
3. `MuDXEditor.exe` を起動する（スタートアッププロジェクトを MuDXEditor に設定）

## エディタの使い方

- **Hierarchy**: エンティティの階層ツリー。クリックで選択、Deleteキーで削除。シーン名もここで変更。検索ボックスで名前の部分一致検索ができ、一致したエンティティとその親階層だけを表示。Ctrl+クリックで複数選択の追加/解除、Shift+クリックで範囲選択（Viewportのクリックでも複数選択可）。行をドラッグすると並び替えと親子付け替えができる（行の上端・下端へ落とすとその前後へ並び替え、中央へ落とすとその子になる、空き領域へ落とすとルートの末尾へ移動）。付け替え時は見た目の位置・回転・拡大が保たれる（親の拡大が軸ごとに違う等でせん断が生じる場合は位置と回転を優先）。複数選択中は選択全体がまとめて動く。自分の子孫の下へは入れられず、プレハブインスタンスの内部と外側の間の移動もできない（最上位のインスタンスルート自体の移動・並び替えは可能。ネストしたインスタンスのルートは抜き取れない）。検索中とPlay中は並び替えできない。並び順はスクリプトの実行順にも影響する（エンティティの並び順に `OnStart` / `OnUpdate` が呼ばれる）が、ライトとメインカメラの選択は作成順（ID順）で決まるため並び替えでは変わらない。せん断が極端に大きい（条件の悪い）親への付け替えは、変換が壊れるのを防ぐため失敗する場合がある
- **Inspector**: 選択中エンティティの名前・親・位置/回転/拡大・メッシュ・スプライト・色・ライト・カメラ・Rotator・Collider・Rigidbody・Scriptを編集。コンポーネントの追加・削除もここ。コンポーネント欄は折りたためる（開閉は種別ごとに保持、Expand All / Collapse All あり）。複数選択時はTransformの変化分を全選択へまとめて適用できる（値が食い違う成分は「-」と表示）。カメラは平行投影（2D用）にも切り替え可能
- **数値欄の操作**: Inspectorの数値欄はドラッグで増減できる（Shiftで10倍速く、Altで細かく。Ctrl+クリックで直接入力）。範囲が自然に決まる値（音量・ピッチ、ライトの強さ、重み・割合系、角度など）はスライダーで調整できる。スライダーやドラッグの範囲は操作時にだけ効き、直接入力では範囲外の値も入れられる。ドラッグやスライダー操作は1回でUndo 1件にまとまる（元の値に戻した場合は履歴に残らない）
- **物理**: Collider（Box/Sphere、トリガー可）と Rigidbody（重力・速度・反発）を付けると、Play中に落下・衝突・押し戻しが働く。選択中のコライダ形状は緑（トリガーは水色）の枠で表示。初期シーンの Ball が落下して跳ねる
- **スクリプト**: C#スクリプトでゲームロジックを書ける（.NET 8以降のランタイムが必要）。`ScriptBehaviour` を継承したクラスを書き、クラス名はファイル名と一致させる。Inspectorの Script から「Create Script」で雛形を作成し「Open Script」で編集。`OnStart` / `OnUpdate(deltaTime)` / `OnCollision(other)` / `OnTrigger(other)`、`Entity.Move()` `Entity.Velocity`、`Input.GetKey(KeyCode.W)`、`Debug.Log()` などが使える。Play時に自動でコンパイルされ、エラーはConsoleに表示される。サンプル: `samples/PlayerMove.cs`（WASD移動＋ジャンプ）、`samples/SpinCollect.cs`（回転コイン）
- **Viewport**: 中央のシーンビュー（レンダーターゲット表示）。左クリックで選択、Ctrl+クリックで複数選択、Fキーで選択全体へフォーカス、W/E/Rキーでギズモ（移動・回転・拡大）を切り替えてドラッグ編集（複数選択時はグループとして操作）、右マウスを押しながらWASD/QEで飛行（Shiftで高速）、中マウスドラッグで平行移動、ホイールで前後移動。メニューバーの Snap で移動・回転・拡縮の刻みスナップを切り替え（Ctrl押下中も一時的に有効）。左上の「2D」チェックで2D表示（平行投影の正面ビュー、ドラッグでパン、ホイールでズーム）に切り替え
- **カメラブックマーク**: Viewport上部の「Views」ボタンで、現在のエディタカメラ視点を名前付きで保存・呼び出しできる（名前変更・削除も可能、同名は自動で番号付け）。呼び出し時は短い補間アニメーションで滑らかに移動し、補間中にマウスやキーで操作するとその場で止まる。Ctrl+1〜9でスロットへ保存、1〜9で呼び出しもできる（割り当てはショートカット一覧で変更可能）。ブックマークはシーンごとに保持され、プロジェクトフォルダの `.mudx/editor_views.json` に保存される（シーンファイル自体は汚さない）。Play中は使えない
- **軸方向ビュー**: Viewport右上の軸ギズモ（X/Y/Zの向き表示）の軸の端をクリックするか、Viewメニュー、テンキー（1=正面、3=右、7=上、Ctrl併用で反対方向、5=投影切替）で、正面・背面・右・左・上・下の軸方向へ視点を切り替えられる。注視点（選択があればその中心）と距離は保たれたまま注視点のまわりを回って移動し、平行投影になる（見た目の大きさは切り替え前と揃う）。上ビューでは画面上方向が +Z、下ビューでは -Z になる。軸ギズモ中心のクリック、Viewport上部の「Persp/Ortho」ボタン、Viewメニューで透視投影へ戻せる。平行投影中は右マウスドラッグで注視点まわりのオービット（投影は平行のまま）、WASDは画面平面の移動、ホイールは表示範囲のズームになる。2D表示中とPlay中は使えない。割り当てはショートカット一覧で変更可能
- **スプライト**: GameObject > Create Sprite、または画像アセットをHierarchyへドロップして配置。Inspectorでテクスチャ・色（透明度含む）・大きさ・反転・重なり順（Sorting Order）を編集
- **Project**: プロジェクト（またはシーンフォルダ）の `assets/` にあるアセットを表示（種類ごとに色付きラベル、検索ボックスで絞り込み可）。リスト表示（フォルダツリー）とグリッド表示（サムネイルタイル）を切り替えられ、画像・モデル・フォントにはサムネイルが表示される（サイズ調整可）。ドラッグ＆ドロップで配置・適用、ダブルクリックでも適用、右クリックで「Create Entity」も選べる。プロジェクトを開いている場合は `scenes/` のシーン一覧も上部に表示され、ダブルクリックで開ける
- **プレハブ**: よく使うオブジェクト構成をテンプレートとして再利用できる。Hierarchyでエンティティを右クリックして「Create Prefab」で `.prefab.json` として保存（複数選択時は選択ルートごとに保存）。ProjectパネルからHierarchyやViewportへドラッグ＆ドロップ、または右クリック「Instantiate」で配置。インスタンスを選択するとInspectorにプレハブ欄が出て、Apply（プレハブへ上書きし全インスタンスへ反映）・Revert（プレハブの内容へ戻す）・Unpack（リンク解除）ができる。個別の上書きは保持されない方式のため、Applyすると全インスタンスが同じ内容に揃う（ルートの位置・回転・拡大は保持）。プレハブ内のプレハブ（ネスト）も配置時に展開される。サンプル: 探索ゲームのクリスタル（`samples/ExplorationGame/assets/Crystal.prefab.json`）
- **Console**: エンジンのログとFPS。レベル（Info/Warning/Error）フィルタと検索、重複ログの折りたたみ、自動スクロールに対応。C#スクリプトのコンパイルエラーや実行時例外は発生源（ファイル・行）付きで表示され、ダブルクリック（または詳細の「Open」）で該当行を開ける（VS Codeがあれば行ジャンプ）
- **Play / Stop**: メニューバーのボタンでゲーム再生。メインカメラ視点で動き、Stopで編集状態に戻る。Play中のシーン遷移（`Scene.Load`）もここで確認できる
- **一時停止・コマ送り・速度変更**: Play中は Pause ボタン（Ctrl+Shift+P）でシミュレーションを止め、Step ボタンで固定ステップ1回分（1/60秒）ずつ進められる（押し続けで連続）。Speed スライダーで再生速度を0.1〜2.0倍に変えられる。一時停止中は音声も止まり、再開すると続きから鳴る（コマ送りでは音は進まない）。一時停止中の値編集は次のコマ送り/再開から反映される。一時停止・コマ送り・再開の操作自体のマウス入力はスクリプトへ渡らない
- **Play中の値編集**: Play中もInspectorの値（Transform、速度・重力、ライト、アニメーション速度、パーティクル等）とギズモで実行中の値を試せる。変更は次フレームから効き、Stopで破棄される。残したい値はInspectorの「Copy to Edit Scene」で編集シーンへ書き戻せる（Stop後にUndo可能。値が変わっていないコピーではUndo履歴は増えない）。コピーでメインカメラが0件になる場合はPlay側のメインカメラに対応するカメラがメインになり、編集シーンに存在しないエンティティを指すIK対象名は警告付きで外される。最後のメインカメラはInspectorでチェックを外せない。コンポーネントの追加・削除やエンティティ作成などの構造変更はPlay中はできない。スクリプトが毎ステップ書き換える値（速度など）は、Inspectorで変えてもスクリプトに上書きされて見える場合がある
- **File > New Project... / Open Project...**: プロジェクト（`project.json` + `scenes/` + `assets/`）を作成・開く。ゲームの名前・開始シーン・ウィンドウサイズ・アンチエイリアス（MSAA倍率）は「File > Project Settings...」で編集できる。未保存の変更がある状態でシーンやプロジェクトを開こうとすると、保存するか確認される
- **File > Save Scene**: シーンをJSONファイルに保存（Ctrl+Sでも保存できる）
- **Edit**: Undo（Ctrl+Z）/ Redo（Ctrl+Y、Ctrl+Shift+Z）で編集を戻す・やり直す。ドラッグ操作は離した時点で1回分として記録される。Duplicate（Ctrl+D）で選択エンティティを子孫ごと複製、Deleteキーで削除
- **ショートカット**: Edit > Shortcuts... でキー割り当ての一覧を開ける。「Change」を押してキーを押すと割り当てを変更でき（Escでキャンセル）、Clearで未割り当て、Resetで既定に戻せる。同じ割り当てが複数コマンドに付くと競合として赤く表示され、一覧で先にあるコマンドが優先される。割り当ては `%LOCALAPPDATA%\MuDXEditor\shortcuts.json` に保存され、メニューやボタンの表記にも反映される。既定では Ctrl+P でPlay/Stop、Ctrl+Alt+P でコマ送りもできる。Ctrl押下中のスナップやWASD飛行などの「押している間」系の操作は変更対象外（一覧の下部に注記あり）
- **File > Build Game...**: 出力フォルダを選ぶと、ゲーム実行ファイルとシーン・アセットが出力される。プロジェクトを開いている場合は `project.json` と全シーンが同梱され、開始シーンから起動する

プロジェクトのフォルダ構成:

```
MyGame/
  project.json   … プロジェクト名・開始シーン・ウィンドウサイズ・MSAA倍率
  scenes/        … シーンJSON（複数可）
  assets/        … テクスチャ・OBJ/FBXモデル・C#スクリプト
```

スクリプトから `Scene.Load("scenes/game.json")` でシーン遷移、`Scene.Reload()` で現在のシーンの再読み込み（リスタート）ができます。
サンプルプロジェクト `samples/SampleProject/`（タイトル→ゲーム→クリアの3シーン構成）を「Open Project...」で開いて試せます。

注意: スクリプト内の無限ループ（`while (true) {}` など）はエディタごと固まります。ループには終了条件を書いてください（Unityでも同様の挙動です）。

パネルはドラッグで配置を変更できます（レイアウトは `imgui.ini` に保存）。

## ゲームのビルドと配布

「Build Game...」で出力されたフォルダには次のものが入ります。

- `<プロジェクト名>.exe`（プレイヤー）
- `project.json` と `scenes/`（プロジェクト形式の場合。単一シーンの場合は `scene.json`）
- `assets/`（各シーンが参照するテクスチャ・OBJ/FBXモデル。使っている場合のみ）
- `GameScripts.dll` と `MuDX.Scripting.*` などのスクリプト実行ファイル（C#スクリプトを使う場合のみ）

フォルダ一式をそのまま配布すれば、受け取った人はexeを起動するだけで遊べます。
C#スクリプトを使うゲームでは、遊ぶ側のPCにも .NET 8 以降のランタイムが必要です。
シーンや `assets/` はexeと同じフォルダ構成のままにしてください
（離すとテクスチャやスクリプトが読み込めません）。
Escキーでゲームを終了します。

## シーンとコンポーネント

シーンはエンティティの集合で、各エンティティはTransform（位置・回転・拡大）と
任意のコンポーネントを持ちます。親子関係でワールド行列が合成されます。

| コンポーネント | 内容 |
|---|---|
| MeshRenderer | プリミティブ（Cube / Plane / Cylinder / Sphere）またはOBJ/FBXモデル、色、テクスチャ画像、市松テクスチャ、UV繰り返し |
| SpriteRenderer | 2Dスプライト（テクスチャ、色、大きさ、反転、重なり順） |
| Light | 平行光源（色、強さ。向きはエンティティの回転） |
| Camera | 視野角、メインカメラ指定、平行投影（2D用） |
| Rotator | ゲーム実行中に回転し続ける（度/秒） |
| Collider | 当たり判定の形（Box / Sphere、オフセット、トリガー） |
| Rigidbody | 簡易物理（重力、速度、反発係数） |
| Script | C#スクリプト（クラス名=ファイル名。Play時にコンパイルされる） |
| Animator | ボーンアニメーション（手続き的アイドル: 呼吸・頭の揺れ・瞬き、外部モーションFBXの再生とリターゲット、ステートマシンによる状態遷移、スプリングボーン、IK（視線追従・足の接地・2ボーンIK）、C#からの表情・パラメータ操作） |

シーンはJSON形式（バージョン4。旧バージョンも読み込み可能）で保存されます。人間が読める形式なので、直接編集も可能です。

## ソース構成

```text
src/
  Core/       数学（Vec2/Vec3/Mat4/Color）、ログ
  Platform/   Win32ウィンドウ、入力
  Graphics/   DirectX 11 デバイス、シェーダ、バッファ、テクスチャ、スプライト、文字描画
  Engine/     ゲームループ（固定タイムステップ60Hz）、カメラ、Scene、SceneRenderer
  Editor/     エディタ本体（Dear ImGui）
  Player/     ゲームプレイヤー
MuDX.Scripting/  C#スクリプト基盤（ScriptBehaviour、Roslynコンパイル、.NETホスティング先）
third_party/
  imgui/      Dear ImGui（dockingブランチ）＋ Win32 / DX11 バックエンド
  nlohmann/   json.hpp（シーンの保存・読み込み）
```

層の依存は一方向で、DirectX固有の型は Graphics 層に閉じ込めています。
2Dと3Dは同じ描画パイプラインを使い、カメラ投影の切り替えで表現します。

## 開発の歩み

- M0〜M5: ウィンドウ表示から2D/3Dサンプルゲーム、効果音までを実装（完了）
- E0a: エディタ基盤（Dear ImGui、シーンモデル、Hierarchy/Inspector/Console）
- E1: エディタ専用化。サンプルゲームと音楽を削除し、保存・再生・ビルド機能と
  Editor / Player の実行ファイル分割を実施
- E2: ギズモ（ImGuizmo）、テクスチャ / OBJモデル読み込み、Projectパネルと
  ドラッグ＆ドロップ、ビルド出力へのアセット同梱
- E3: レンダーターゲットViewport、2D表示モード、スプライトコンポーネント、
  カメラの平行投影（シーンJSON形式 v3）
- E4: 当たり判定・簡易物理（Collider / Rigidbody）、C#スクリプト
  （.NETホスティング + Roslynコンパイル、シーンJSON形式 v4）
- E5: プロジェクト形式（project.json + scenes/ + assets/）、C#からのシーン遷移
  （Scene.Load / Reload）、Undo/Redo、複製、プロジェクト設定、未保存変更の確認

サンプルアセット（`samples/`）: cube.obj、pyramid.obj、PlayerMove.cs、SpinCollect.cs、
SampleProject/（3シーン構成のサンプルプロジェクト）。
テクスチャは `python samples/make_sample_textures.py` で checker_red.png / gradient.png / sprite_circle.png を生成できます。
モーションは `python samples/download_sample_motion.py` でサンプル（Samba Dancing）を取得できます。MixamoからダウンロードしたモーションFBXも Animator の Motion に指定して再生できます（ボーン名で自動対応付け）。
Animator の State Machine でステート（クリップ）と遷移（Float/Bool/Trigger条件、終了時刻）を組むと、条件で自動的にクリップを切り替えられます。C#からは `Entity.SetAnimatorFloat` / `SetAnimatorTrigger` / `PlayAnimationState` などで操作できます（サンプル: `samples/AnimatorStateMachine.cs`）。
Animator の IK では、視線追従（対象エンティティへ胸・首・頭を向ける）、足IK（段差や斜面へ足を接地し骨盤を調整。歩行中は接地した足を地面へ固定するフットロックで滑りを抑えます）、汎用2ボーンIK（腕で物を持つ等）が使えます。C#からは `Entity.SetLookAtTarget` / `Entity.LookAtWeight` / `Entity.FootIkEnabled` / `Entity.SetIkChainWeight` で操作できます（サンプル: `samples/IkLookAt.cs`）。
Animator の Root Motion では、モーションの腰の移動の扱いを選べます。In Place はその場再生（前に進むモーションでもその場で再生、上下動は残せます）、Apply To Entity は移動をエンティティへ適用してモーションに合わせて進みます。ステートごとに上書きもできます。C#からは `Entity.RootMotionMode` で切り替えられます（サンプル: `samples/RootMotion.cs`）。
Projectパネルの「Import Asset...」から取り込んで試せます。

## 今後の候補

- テキスト描画（UI用フォント表示）
- アニメーション
- パーティクル
- スクリプトのデバッグ支援（ブレークポイント等）
