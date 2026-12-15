# MuDXEngine

2Dゲームと3Dゲームの両方が作れる、C++20 + DirectX 11 のゲームエンジンです。
3D描画を土台に、2Dはその特殊形（平行投影カメラ＋スプライト描画）として扱う統一設計を目指します。

## 現在の状態

- **M0（完了）**: ウィンドウ表示と画面クリア、固定タイムステップのゲームループ、リサイズ対応
- **M1（完了）**: 回転する三角形の描画（頂点バッファ、HLSLシェーダ、変換行列）
- **M2（完了）**: スプライト表示とキーボード入力（矢印キー / WASD で移動、Q/E で回転）
- **M3（実装中）**: 回転する立方体と3Dカメラ（WASD で移動、矢印キー / マウスドラッグで視点回転）
- 次は M4（2Dと3Dの小さなゲーム）へ進みます

## 開発環境

- Visual Studio（PlatformToolset v145）
- C++20
- Windows 10 SDK
- DirectX 11

## ビルド方法

1. `MuDXEngine.slnx` を Visual Studio で開く
2. 構成（Debug / Release、x64 など）を選ぶ
3. ビルドして実行する（Escキーで終了）

## 構成

```text
src/
  Core/       数学（Vec2/Vec3/Mat4/Color）、ログ
  Platform/   Win32ウィンドウ、メッセージ処理、入力
  Graphics/   DirectX 11 デバイス、スワップチェーン、シェーダ、バッファ、テクスチャ、スプライト
  Engine/     ゲームループ（固定タイムステップ）
  App/        エントリポイントとサンプルシーン（M3: 回転する立方体）
```

## 設計方針

- 層構成（Core → Platform → Graphics → Engine → App）で、依存は一方向
- DirectX固有の型は Graphics 層の外に出さない
- RAII（ComPtr）でリソースを管理し、生ポインタの所有を避ける
- 1マイルストーンごとにブランチ＋PRで進め、動く状態を main に保つ
