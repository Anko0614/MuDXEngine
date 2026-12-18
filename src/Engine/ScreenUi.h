#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Scene.h"

namespace MuDX::Engine {

// 画面固定UIの配置計算とボタン判定。描画（SceneRenderer）と入力処理
// （エディタPlay / Player）で共有する。D3Dにもプラットフォーム入力にも
// 依存しないため、単体テストでそのまま検証できる。
//
// 座標系は画面ピクセル（原点は左上、+x右・+y下）。
// 配置はアンカー方式: アンカー点（画面の四隅・中央等）から offset だけ
// ずらした位置に、要素のアンカー側の点が合う（例: BottomRight なら
// 要素の右下角が画面右下 + offset に来る）。offset と size はデザイン
// 解像度基準で、実画面へは縦横の小さい方の倍率でスケールする。

// 画面ピクセル座標の矩形。
struct UiRectF {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    bool Contains(float px, float py) const {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
    float CenterX() const { return x + width * 0.5f; }
    float CenterY() const { return y + height * 0.5f; }
};

// アンカーの画面内位置（0〜1の割合）。
inline Core::Vec2 UiAnchorFraction(UiAnchor anchor) {
    switch (anchor) {
    case UiAnchor::TopLeft: return {0.0f, 0.0f};
    case UiAnchor::TopCenter: return {0.5f, 0.0f};
    case UiAnchor::TopRight: return {1.0f, 0.0f};
    case UiAnchor::MiddleLeft: return {0.0f, 0.5f};
    case UiAnchor::Center: return {0.5f, 0.5f};
    case UiAnchor::MiddleRight: return {1.0f, 0.5f};
    case UiAnchor::BottomLeft: return {0.0f, 1.0f};
    case UiAnchor::BottomCenter: return {0.5f, 1.0f};
    case UiAnchor::BottomRight: return {1.0f, 1.0f};
    }
    return {0.0f, 0.0f};
}

// デザイン解像度から実画面への倍率。縦横の小さい方を使うため、
// 要素が画面からはみ出しにくく、縦横比も保たれる。
// 画面サイズやデザイン解像度が不正な場合は1を返す。
inline float ComputeUiScale(float screenWidth, float screenHeight, float referenceWidth,
                            float referenceHeight) {
    if (!std::isfinite(screenWidth) || !std::isfinite(screenHeight) ||
        !std::isfinite(referenceWidth) || !std::isfinite(referenceHeight) ||
        screenWidth <= 0.0f || screenHeight <= 0.0f || referenceWidth <= 0.0f ||
        referenceHeight <= 0.0f) {
        return 1.0f;
    }
    return std::min(screenWidth / referenceWidth, screenHeight / referenceHeight);
}

// 要素1件の画面ピクセル矩形を求める。
// 非有限の画面サイズ・offset・size は安全な値へ丸め、矩形が有限になる
// ようにする（壊れた値で描画行列や判定が NaN になるのを防ぐ）。
inline UiRectF ComputeUiRect(const UiElementComponent& element, float screenWidth,
                             float screenHeight, float referenceWidth,
                             float referenceHeight) {
    const float scale = ComputeUiScale(screenWidth, screenHeight, referenceWidth,
                                       referenceHeight);
    const float safeScreenWidth = std::isfinite(screenWidth) ? screenWidth : 0.0f;
    const float safeScreenHeight = std::isfinite(screenHeight) ? screenHeight : 0.0f;
    const float offsetX = std::isfinite(element.offset.x)
                              ? std::clamp(element.offset.x, -1000000.0f, 1000000.0f)
                              : 0.0f;
    const float offsetY = std::isfinite(element.offset.y)
                              ? std::clamp(element.offset.y, -1000000.0f, 1000000.0f)
                              : 0.0f;
    const float sizeX = std::isfinite(element.size.x)
                            ? std::clamp(element.size.x, 0.0f, 1000000.0f)
                            : 0.0f;
    const float sizeY = std::isfinite(element.size.y)
                            ? std::clamp(element.size.y, 0.0f, 1000000.0f)
                            : 0.0f;
    const Core::Vec2 fraction = UiAnchorFraction(element.anchor);
    const float anchorX = fraction.x * safeScreenWidth + offsetX * scale;
    const float anchorY = fraction.y * safeScreenHeight + offsetY * scale;
    UiRectF rect;
    rect.width = sizeX * scale;
    rect.height = sizeY * scale;
    rect.x = anchorX - fraction.x * rect.width;
    rect.y = anchorY - fraction.y * rect.height;
    return rect;
}

// 描画対象1件（描画順に並べたもの）。
struct UiDrawItem {
    const Entity* entity = nullptr;
    UiRectF rect;
};

// 表示対象のUI要素を描画順（sortingOrder の小さい順、同順位は
// シーン内の並び順）に集める。visible が false の要素は含めない。
inline std::vector<UiDrawItem> CollectUiDrawItems(const Scene& scene, float screenWidth,
                                                  float screenHeight) {
    std::vector<UiDrawItem> items;
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.uiElement || !entity.uiElement->visible) {
            continue;
        }
        UiDrawItem item;
        item.entity = &entity;
        item.rect = ComputeUiRect(*entity.uiElement, screenWidth, screenHeight,
                                  scene.uiReferenceWidth, scene.uiReferenceHeight);
        items.push_back(item);
    }
    std::stable_sort(items.begin(), items.end(), [](const UiDrawItem& a, const UiDrawItem& b) {
        return a.entity->uiElement->sortingOrder < b.entity->uiElement->sortingOrder;
    });
    return items;
}

// 指定点にある最前面のUI要素を返す（エディタの選択用。種類は問わない）。
// 描画順の最後（最も手前）にあるものが勝つ。無ければ0。
inline std::uint32_t HitTestUiElement(const Scene& scene, float screenWidth,
                                      float screenHeight, float px, float py) {
    const std::vector<UiDrawItem> items = CollectUiDrawItems(scene, screenWidth, screenHeight);
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        if (it->rect.Contains(px, py)) {
            return it->entity->id;
        }
    }
    return 0;
}

// ボタンの見た目状態。
enum class UiButtonVisualState {
    Normal = 0,
    Hover = 1,
    Pressed = 2,
};

// 画面固定UIの実行時状態（ボタンのホバー・押下・クリックと入力消費）。
// Play / Player 中に毎フレーム Update を呼ぶ。エディタの編集モードでは
// 使わない（描画は通常色になる）。
//
// クリックは「ボタンの上で押し、同じボタンの上で離した」ときに発生する
// （一般的なボタンと同じ）。押したまま外へ出ると押下表示は戻り、
// 外で離してもクリックにはならない。
//
// 入力消費: ポインタが操作可能なボタンの上にある間、または押下が
// 続いている間は ConsumedMouse が true になる。呼び出し側はこれを
// ゲーム入力へ伝え、マウスボタンと移動量がゲーム側へ渡らないようにする。
// 画像・テキストは消費しない（HUD表示がカメラ操作を邪魔しないため）。
// ただし押下がUI外で始まったドラッグは、ボタン上へ入っても消費しない
// （ゲーム側のドラッグ途中で押下が途切れたように見えるのを防ぐ）。
class ScreenUiSystem {
public:
    // 1フレーム分のボタン判定を進める。
    // mouseX/mouseY は画面ピクセル座標、mouseInside はポインタが画面内か。
    // leftPressed/leftReleased は今フレームの押下・離上エッジ。
    void Update(const Scene& scene, float screenWidth, float screenHeight, float mouseX,
                float mouseY, bool mouseInside, bool leftDown, bool leftPressed,
                bool leftReleased) {
        m_pressStarted = false;
        m_hoveredId = 0;
        if (mouseInside) {
            m_hoveredId = HitTestButton(scene, screenWidth, screenHeight, mouseX, mouseY);
        }

        // 押下中のボタンが消えた・無効になった場合は押下を打ち切る。
        if (m_pressedId != 0 && !IsButtonActive(scene, m_pressedId)) {
            m_pressedId = 0;
        }
        if (leftPressed && m_hoveredId != 0) {
            m_pressedId = m_hoveredId;
            m_pressStarted = true;
        } else if (leftPressed) {
            // 押下がUI外で始まった。このドラッグが終わるまでは、ボタン上へ
            // 入っても消費しない（ゲーム側のドラッグを途中で奪わない）。
            m_dragFromOutside = true;
        }
        if (leftReleased) {
            if (m_pressedId != 0 && m_pressedId == m_hoveredId) {
                m_clicks.push_back(m_pressedId);
            }
            m_pressedId = 0;
        }
        if (!leftDown) {
            // 離上エッジを取りこぼしても押下が残らないようにする。
            m_pressedId = 0;
            m_dragFromOutside = false;
        }
        m_consumed = (m_hoveredId != 0 || m_pressedId != 0) && !m_dragFromOutside;
    }

    // 状態を初期化する（シーン切替・Play開始/終了時）。
    void Reset() {
        m_hoveredId = 0;
        m_pressedId = 0;
        m_pressStarted = false;
        m_dragFromOutside = false;
        m_consumed = false;
        m_clicks.clear();
    }

    // ポインタがボタンの上にあるエンティティID（無ければ0）。
    std::uint32_t HoveredButtonId() const { return m_hoveredId; }
    // 押下中のボタンID（無ければ0）。
    std::uint32_t PressedButtonId() const { return m_pressedId; }
    // 今フレームにボタン押下が始まったか（入力抑止の開始判定用）。
    bool PressStartedThisFrame() const { return m_pressStarted; }
    // マウス入力をUIが消費しているか。
    bool ConsumedMouse() const { return m_consumed; }

    // ボタンの見た目状態。押下中でもポインタが外に出たら通常色に戻る。
    UiButtonVisualState GetButtonVisualState(std::uint32_t entityId) const {
        if (entityId == 0) {
            return UiButtonVisualState::Normal;
        }
        if (m_pressedId == entityId && m_hoveredId == entityId) {
            return UiButtonVisualState::Pressed;
        }
        if (m_hoveredId == entityId && m_pressedId == 0) {
            return UiButtonVisualState::Hover;
        }
        return UiButtonVisualState::Normal;
    }

    // 発生したクリック（ボタンIDの列）を取り出す。
    std::vector<std::uint32_t> ConsumeClicks() {
        std::vector<std::uint32_t> clicks = std::move(m_clicks);
        m_clicks.clear();
        return clicks;
    }

private:
    // 指定点にある最前面の操作可能ボタン（無ければ0）。
    // 最前面のボタンが無効な場合は、その下のボタンへ透過させず0を返す
    // （無効ボタンの見た目で覆われた領域がクリックできてしまうのを防ぐ）。
    // 画像・テキストは判定を遮らない（ボタン上のアイコン等を想定する）。
    static std::uint32_t HitTestButton(const Scene& scene, float screenWidth,
                                       float screenHeight, float px, float py) {
        const std::vector<UiDrawItem> items =
            CollectUiDrawItems(scene, screenWidth, screenHeight);
        for (auto it = items.rbegin(); it != items.rend(); ++it) {
            const UiElementComponent& element = *it->entity->uiElement;
            if (element.kind != UiElementKind::Button || !it->rect.Contains(px, py)) {
                continue;
            }
            return element.interactable ? it->entity->id : 0;
        }
        return 0;
    }

    static bool IsButtonActive(const Scene& scene, std::uint32_t entityId) {
        const Entity* entity = scene.FindEntity(entityId);
        return entity && entity->uiElement && entity->uiElement->visible &&
               entity->uiElement->kind == UiElementKind::Button &&
               entity->uiElement->interactable;
    }

    std::uint32_t m_hoveredId = 0;
    std::uint32_t m_pressedId = 0;
    bool m_pressStarted = false;
    bool m_dragFromOutside = false; // UI外で始まった押下が続いているか
    bool m_consumed = false;
    std::vector<std::uint32_t> m_clicks;
};

// ---- 既定値（エディタの作成メニューとテストで共用） ----

inline UiElementComponent MakeDefaultUiImage() {
    UiElementComponent element;
    element.kind = UiElementKind::Image;
    element.anchor = UiAnchor::TopLeft;
    element.offset = {16.0f, 16.0f};
    element.size = {100.0f, 100.0f};
    return element;
}

inline UiElementComponent MakeDefaultUiText() {
    UiElementComponent element;
    element.kind = UiElementKind::Text;
    element.anchor = UiAnchor::TopLeft;
    element.offset = {16.0f, 16.0f};
    element.size = {300.0f, 36.0f};
    element.text = "Text";
    element.fontSize = 28.0f;
    element.alignment = TextAlignment::Left;
    return element;
}

inline UiElementComponent MakeDefaultUiButton() {
    UiElementComponent element;
    element.kind = UiElementKind::Button;
    element.anchor = UiAnchor::Center;
    element.offset = {0.0f, 0.0f};
    element.size = {200.0f, 52.0f};
    element.color = {0.25f, 0.35f, 0.55f, 1.0f};
    element.hoverColor = {0.35f, 0.5f, 0.75f, 1.0f};
    element.pressedColor = {0.18f, 0.25f, 0.42f, 1.0f};
    element.text = "Button";
    element.fontSize = 24.0f;
    element.alignment = TextAlignment::Center;
    return element;
}

} // namespace MuDX::Engine
