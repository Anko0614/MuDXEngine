#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "ViewportMath.h"

namespace MuDX::Editor {

// Gameパネルの表示アスペクト比モード。
// Free はパネルサイズに追随し、それ以外は固定アスペクトで
// レターボックス（余白付き）表示する。画面固定UIの見え方は
// アスペクト比で変わるため、実機比率での確認用に用意する。
enum class GameAspectMode {
    Free = 0,
    Ratio16x9,
    Ratio16x10,
    Ratio4x3,
    Ratio1x1,
};

// アスペクトモードの表示名（UI表示用）。
inline const char* GameAspectModeName(GameAspectMode mode) {
    switch (mode) {
    case GameAspectMode::Free: return "Free Aspect";
    case GameAspectMode::Ratio16x9: return "16:9";
    case GameAspectMode::Ratio16x10: return "16:10";
    case GameAspectMode::Ratio4x3: return "4:3";
    case GameAspectMode::Ratio1x1: return "1:1";
    }
    return "Free Aspect";
}

// アスペクトモードの幅/高さ比。Free の場合は 0 を返す。
inline float GameAspectRatio(GameAspectMode mode) {
    switch (mode) {
    case GameAspectMode::Ratio16x9: return 16.0f / 9.0f;
    case GameAspectMode::Ratio16x10: return 16.0f / 10.0f;
    case GameAspectMode::Ratio4x3: return 4.0f / 3.0f;
    case GameAspectMode::Ratio1x1: return 1.0f;
    case GameAspectMode::Free: break;
    }
    return 0.0f;
}

// パネル内の利用可能領域（左上原点）から、ゲーム画像を表示する矩形を求める。
// 固定アスペクトでは領域内に収まる最大の矩形を中央に置く（レターボックス）。
// 領域が不正（非有限・0以下）の場合は大きさ0の矩形を返す。
inline ViewportRect ComputeGameImageRect(float availX, float availY, float availWidth,
                                         float availHeight, GameAspectMode mode) {
    if (!std::isfinite(availX) || !std::isfinite(availY) ||
        !std::isfinite(availWidth) || !std::isfinite(availHeight) ||
        availWidth <= 0.0f || availHeight <= 0.0f) {
        return {availX, availY, 0.0f, 0.0f};
    }
    const float ratio = GameAspectRatio(mode);
    if (ratio <= 0.0f) {
        return {availX, availY, availWidth, availHeight};
    }
    float width = availWidth;
    float height = width / ratio;
    if (height > availHeight) {
        height = availHeight;
        width = height * ratio;
    }
    return {availX + (availWidth - width) * 0.5f, availY + (availHeight - height) * 0.5f,
            width, height};
}

// レンダーターゲットの寸法（ピクセル）。
struct RenderTargetSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool valid = false; // 描画に使える大きさか
};

// 表示矩形（ピクセル）からレンダーターゲット寸法を求める。
// 小さすぎる場合は無効（描画を省略する）。大きすぎる場合は
// アスペクトを保ったまま上限まで縮める（メモリ確保の暴走防止）。
inline RenderTargetSize ComputeRenderTargetSize(float rectWidth, float rectHeight,
                                                float minSize = 16.0f,
                                                float maxSize = 4096.0f) {
    if (!std::isfinite(rectWidth) || !std::isfinite(rectHeight) || rectWidth < minSize ||
        rectHeight < minSize) {
        return {};
    }
    float width = rectWidth;
    float height = rectHeight;
    const float largest = std::max(width, height);
    if (largest > maxSize) {
        const float scale = maxSize / largest;
        width *= scale;
        height *= scale;
    }
    RenderTargetSize size;
    size.width = static_cast<std::uint32_t>(width);
    size.height = static_cast<std::uint32_t>(height);
    size.valid = size.width > 0 && size.height > 0;
    return size;
}

// Gameパネルへの入力振り分け判定の入力。
struct GameInputRoutingInput {
    bool playing = false;       // Play中か
    bool gameViewVisible = false; // Gameパネルが表示されているか
    bool gameHovered = false;   // マウスがゲーム画像上にあるか
    bool gameFocused = false;   // Gameパネルにフォーカスがあるか
    bool sceneHovered = false;  // Scene側を操作中か（画像上ホバー・ドラッグ継続・ギズモ使用）
    bool wantTextInput = false; // 文字入力中か（テキスト欄編集中）
    bool dragCaptured = false;  // ゲーム側で始まったドラッグが継続中か
    bool anyMouseButtonHeld = false; // いずれかのマウスボタンが押されているか
};

// ゲーム入力を受け付けるべきか。
// マウスがゲーム画像上にあるとき、またはGameパネルにフォーカスがあり
// Scene側を操作中でないときに受け付ける。Scene側の操作（選択・ギズモ・
// エディタカメラ）がゲームへ漏れないよう、Scene側操作中
// （sceneHovered: Scene画像上ホバー、Scene側ドラッグ継続中、ギズモ
// 使用中）は、Gameフォーカスがあっても、マウスがGame画像上へ越境して
// いても受け付けない。ゲーム側で始まったドラッグはボタンが離れるまで
// 継続する（パネル外へドラッグしてもカメラ操作が途切れないように）。
// 文字入力中とPlay以外では受け付けない。
inline bool ComputeGameInputActive(const GameInputRoutingInput& input) {
    if (!input.playing || !input.gameViewVisible || input.wantTextInput) {
        return false;
    }
    if (input.dragCaptured && input.anyMouseButtonHeld) {
        return true;
    }
    if (input.sceneHovered) {
        return false;
    }
    if (input.gameHovered) {
        return true;
    }
    return input.gameFocused;
}

// ドラッグキャプチャ状態の更新。ゲーム入力が有効な状態でマウスボタンが
// 押されたらキャプチャ開始、全ボタンが離れたら解除する。
// pressedThisFrame は今フレームのいずれかのボタン押下エッジ。
inline bool UpdateGameDragCapture(bool dragCaptured, bool gameInputActive,
                                  bool pressedThisFrame, bool anyMouseButtonHeld) {
    if (!anyMouseButtonHeld) {
        return false;
    }
    if (gameInputActive && pressedThisFrame) {
        return true;
    }
    return dragCaptured;
}

} // namespace MuDX::Editor
