#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

#include "imgui.h"

#include "../Core/Math.h"
#include "CameraBookmarks.h"

namespace MuDX::Editor {

// 軸方向ビュー基盤。
//
// 正面・背面・右・左・上・下の6方向へエディタカメラの向きを合わせ、
// 平行投影で表示する（Unity の軸方向ビュー相当）。注視点と距離は保ち、
// カメラは注視点のまわりを補間アニメーションで回る。
// このヘッダーは向きの計算・平行投影の換算・軸ギズモ描画を担い、
// カメラへの適用と入力判定は EditorScene が行う。

// 軸方向ビューの種類。None は軸方向に合っていない通常の視点。
enum class AxisView {
    None,
    Front,  // +Z を向く（カメラは -Z 側）
    Back,   // -Z を向く
    Right,  // -X を向く（カメラは +X 側）
    Left,   // +X を向く
    Top,    // 真下を向く（画面上方向は +Z）
    Bottom, // 真上を向く（画面上方向は -Z）
};

// 軸方向ビューの表示名。
inline const char* AxisViewName(AxisView view) {
    switch (view) {
    case AxisView::Front:
        return "Front";
    case AxisView::Back:
        return "Back";
    case AxisView::Right:
        return "Right";
    case AxisView::Left:
        return "Left";
    case AxisView::Top:
        return "Top";
    case AxisView::Bottom:
        return "Bottom";
    case AxisView::None:
        break;
    }
    return "";
}

// 軸方向ビューのカメラ姿勢（ヨー・ピッチと直交基底）。
struct AxisViewOrientation {
    float yaw = 0.0f;
    float pitch = 0.0f;
    Core::Vec3 forward{0.0f, 0.0f, 1.0f};
    Core::Vec3 right{1.0f, 0.0f, 0.0f};
    Core::Vec3 up{0.0f, 1.0f, 0.0f};
};

// 軸方向ビューの姿勢を求める。上/下ビューでは画面上方向が不定にならないよう、
// 上ビューは +Z、下ビューは -Z を画面上方向とする
// （ヨー0でピッチを ±π/2 まで倒した場合の連続な極限と一致する）。
inline AxisViewOrientation AxisViewOrientationFor(AxisView view) {
    constexpr float kPi = 3.14159265f;
    AxisViewOrientation orientation;
    switch (view) {
    case AxisView::Front:
        orientation.yaw = 0.0f;
        orientation.pitch = 0.0f;
        break;
    case AxisView::Back:
        orientation.yaw = kPi;
        orientation.pitch = 0.0f;
        break;
    case AxisView::Right:
        orientation.yaw = -kPi * 0.5f;
        orientation.pitch = 0.0f;
        break;
    case AxisView::Left:
        orientation.yaw = kPi * 0.5f;
        orientation.pitch = 0.0f;
        break;
    case AxisView::Top:
        orientation.yaw = 0.0f;
        orientation.pitch = -kPi * 0.5f;
        break;
    case AxisView::Bottom:
        orientation.yaw = 0.0f;
        orientation.pitch = kPi * 0.5f;
        break;
    case AxisView::None:
        break;
    }
    orientation.forward = Core::ForwardFromYawPitch(orientation.yaw, orientation.pitch);
    orientation.right = Core::RightFromYawPitch(orientation.yaw, orientation.pitch);
    orientation.up = Core::UpFromYawPitch(orientation.yaw, orientation.pitch);
    return orientation;
}

// 距離から平行投影の半分の高さを求める。注視点の距離で透視投影と
// 同じ高さが見える値にすることで、投影切り替えで大きさが跳ばない。
inline float OrthoHalfHeightForDistance(float distance, float fovYRadians) {
    return std::max(distance, 0.01f) * std::tan(fovYRadians * 0.5f);
}

// 平行投影の半分の高さから、同じ大きさに見える透視投影の距離を求める。
inline float DistanceForOrthoHalfHeight(float orthoHalfHeight, float fovYRadians) {
    const float tanHalf = std::tan(fovYRadians * 0.5f);
    return tanHalf > 0.0f ? std::max(orthoHalfHeight, 0.01f) / tanHalf : 0.01f;
}

// 平行投影の表示範囲の上限（半分の高さ）。注視点距離がこれを超えると
// 表示範囲が上限で止まり、注視点と距離の対応が崩れるため、
// 軸方向ビューでは距離をこの範囲に収める。
inline constexpr float kOrtho3DMaxHalfHeight = 500.0f;

// 平行投影の範囲に収まる最大の注視点距離。
inline float MaxOrthoViewDistance(float fovYRadians) {
    return DistanceForOrthoHalfHeight(kOrtho3DMaxHalfHeight, fovYRadians);
}

// 軸方向ビューへ移った後の視点を作る。注視点と距離はそのまま保ち、
// カメラ位置は「注視点 - 軸方向の前方×距離」、投影は平行投影になる。
// 距離が平行投影の範囲を超える場合は範囲上限まで寄せる
// （注視点は中央に保たれ、表示範囲と距離の対応が崩れない）。
// 2D側の状態（中心・ズーム）は現在の視点から引き継ぐ。
inline EditorViewState ComputeAxisViewState(const EditorViewState& current, Core::Vec3 pivot,
                                            float distance, AxisView view,
                                            float fovYRadians) {
    const AxisViewOrientation orientation = AxisViewOrientationFor(view);
    const float clampedDistance =
        std::clamp(distance, 0.01f, MaxOrthoViewDistance(fovYRadians));
    EditorViewState result = current;
    result.is2D = false;
    result.position = pivot - orientation.forward * clampedDistance;
    result.yaw = orientation.yaw;
    result.pitch = orientation.pitch;
    result.ortho3D = true;
    result.ortho3DHalfHeight = OrthoHalfHeightForDistance(clampedDistance, fovYRadians);
    result.viewDistance = clampedDistance;
    return result;
}

// 平行投影のピッキングレイ。原点はカメラ平面上の対応点、方向は前方で一定。
// （通常のピッキングは逆ビュー投影で求めるが、換算の正しさを単体で確かめるため
//  明示式も用意する。nearOffset は原点を前方へ寄せる量。）
struct ViewRay {
    Core::Vec3 origin{};
    Core::Vec3 direction{0.0f, 0.0f, 1.0f};
};

inline ViewRay ComputeOrthoRay(float ndcX, float ndcY, Core::Vec3 cameraPosition,
                               Core::Vec3 right, Core::Vec3 up, Core::Vec3 forward,
                               float orthoHalfHeight, float aspect, float nearOffset = 0.0f) {
    ViewRay ray;
    ray.origin = cameraPosition + right * (ndcX * orthoHalfHeight * aspect) +
                 up * (ndcY * orthoHalfHeight) + forward * nearOffset;
    ray.direction = forward;
    return ray;
}

// 軸ギズモの描画結果（呼び出し側で視点切り替えと投影切り替えを行う）。
struct AxisGizmoResult {
    bool viewClicked = false;       // 軸の端点がクリックされた
    AxisView view = AxisView::None; // クリックされた軸方向
    bool toggleProjection = false;  // 中心がクリックされた（Persp/Ortho 切替）
    AxisView hoveredView = AxisView::None; // ホバー中の軸方向（ツールチップ用）
    bool hoveredCenter = false;            // 中心をホバー中か
};

// テスト用に主要アイテムの矩形を返す（通常は nullptr を渡す）。
// endpoints は +X, -X, +Y, -Y, +Z, -Z の順。
struct AxisGizmoLayout {
    ImVec2 center{};
    std::array<ImVec2, 6> endpoints{};
    float endpointRadius = 0.0f; // 正方向の端点円の半径
    float centerRadius = 0.0f;   // 中心円の半径
};

namespace AxisGizmoDetail {

// 軸1本分の描画情報。
struct GizmoAxis {
    Core::Vec3 direction; // ワールド方向（±X/±Y/±Z）
    AxisView view;        // この端点をクリックしたときの軸方向ビュー
    ImU32 color;
    const char* label; // 正方向だけ文字を出す（負方向は空）
    bool positive;
};

// 6方向の軸定義（+X, -X, +Y, -Y, +Z, -Z）。
inline const std::array<GizmoAxis, 6>& GizmoAxes() {
    static const std::array<GizmoAxis, 6> axes = {{
        {{1.0f, 0.0f, 0.0f}, AxisView::Right, IM_COL32(230, 80, 80, 255), "X", true},
        {{-1.0f, 0.0f, 0.0f}, AxisView::Left, IM_COL32(230, 80, 80, 255), "", false},
        {{0.0f, 1.0f, 0.0f}, AxisView::Top, IM_COL32(110, 200, 90, 255), "Y", true},
        {{0.0f, -1.0f, 0.0f}, AxisView::Bottom, IM_COL32(110, 200, 90, 255), "", false},
        {{0.0f, 0.0f, 1.0f}, AxisView::Front, IM_COL32(90, 140, 255, 255), "Z", true},
        {{0.0f, 0.0f, -1.0f}, AxisView::Back, IM_COL32(90, 140, 255, 255), "", false},
    }};
    return axes;
}

// 色のアルファだけを差し替える。
inline ImU32 WithAlpha(ImU32 color, int alpha) {
    return (color & ~IM_COL32(0, 0, 0, 255)) | (static_cast<ImU32>(alpha) << 24);
}

} // namespace AxisGizmoDetail

// 軸ギズモ（Viewport隅のX/Y/Z向き表示）を描く。
// center はギズモ中心のスクリーン座標、radius は軸の長さ（ピクセル）。
// camRight/camUp/camForward は現在のカメラ基底で、軸はその画面投影で描かれる。
// hovered/clicked は呼び出し側の不可視ボタンの状態を渡す。
// 奥向きの軸（画面奥へ向かうもの）は先に薄く、手前向きは後に濃く描く。
inline AxisGizmoResult DrawAxisGizmo(ImDrawList* drawList, ImVec2 center, float radius,
                                     Core::Vec3 camRight, Core::Vec3 camUp,
                                     Core::Vec3 camForward, AxisView currentView,
                                     bool orthographic, bool hovered, bool clicked,
                                     AxisGizmoLayout* layout = nullptr) {
    AxisGizmoResult result;
    const float endpointRadius = 10.0f;  // 正方向の端点円
    const float negativeRadius = 5.0f;   // 負方向の端点円
    const float centerRadius = 7.0f;     // 中心円（投影切替）
    if (layout) {
        layout->center = center;
        layout->endpointRadius = endpointRadius;
        layout->centerRadius = centerRadius;
    }

    // 各軸の画面位置と奥行きを求める。
    struct Projected {
        std::size_t index = 0;
        ImVec2 end{};
        float depth = 0.0f; // 前方との内積（正: 画面奥向き）
    };
    std::array<Projected, 6> projected{};
    const auto& axes = AxisGizmoDetail::GizmoAxes();
    for (std::size_t i = 0; i < axes.size(); ++i) {
        const Core::Vec3 axis = axes[i].direction;
        const float screenX = Core::Vec3Dot(axis, camRight);
        const float screenY = -Core::Vec3Dot(axis, camUp); // ImGuiはY下向き
        projected[i].index = i;
        projected[i].end = {center.x + screenX * radius, center.y + screenY * radius};
        projected[i].depth = Core::Vec3Dot(axis, camForward);
        if (layout) {
            layout->endpoints[i] = projected[i].end;
        }
    }

    // ホバー判定: 中心を優先し、次に最も近い端点（クリック可能な範囲内）。
    const ImVec2 mouse = ImGui::GetMousePos();
    int hoveredIndex = -1;
    if (hovered) {
        const float centerDistance = std::sqrt((mouse.x - center.x) * (mouse.x - center.x) +
                                               (mouse.y - center.y) * (mouse.y - center.y));
        if (centerDistance <= centerRadius + 3.0f) {
            result.hoveredCenter = true;
        } else {
            float bestDistance = 1e9f;
            for (std::size_t i = 0; i < projected.size(); ++i) {
                const float dx = mouse.x - projected[i].end.x;
                const float dy = mouse.y - projected[i].end.y;
                const float distance = std::sqrt(dx * dx + dy * dy);
                const float hitRadius =
                    (axes[i].positive ? endpointRadius : negativeRadius) + 5.0f;
                if (distance <= hitRadius && distance < bestDistance) {
                    bestDistance = distance;
                    hoveredIndex = static_cast<int>(i);
                }
            }
            if (hoveredIndex >= 0) {
                result.hoveredView = axes[static_cast<std::size_t>(hoveredIndex)].view;
            }
        }
    }
    if (clicked) {
        if (result.hoveredCenter) {
            result.toggleProjection = true;
        } else if (hoveredIndex >= 0) {
            result.viewClicked = true;
            result.view = axes[static_cast<std::size_t>(hoveredIndex)].view;
        }
    }

    // 背景の円（視認性のため半透明）。
    drawList->AddCircleFilled(center, radius + 16.0f, IM_COL32(20, 24, 32, 120), 32);

    // 奥向き（depth が大きい）から先に描く。
    std::array<Projected, 6> drawOrder = projected;
    std::sort(drawOrder.begin(), drawOrder.end(),
              [](const Projected& a, const Projected& b) { return a.depth > b.depth; });
    for (const Projected& item : drawOrder) {
        const AxisGizmoDetail::GizmoAxis& axis = axes[item.index];
        const bool isHovered = static_cast<int>(item.index) == hoveredIndex;
        const bool isCurrent = axis.view == currentView;
        // 奥向きの軸は薄くする（手前向きとの区別）。
        const int alpha = item.depth > 0.5f ? 110 : 255;
        const ImU32 color = AxisGizmoDetail::WithAlpha(axis.color, alpha);
        drawList->AddLine(center, item.end, color, isHovered ? 3.0f : 2.0f);
        if (axis.positive) {
            drawList->AddCircleFilled(item.end, endpointRadius, color, 20);
            if (isCurrent || isHovered) {
                drawList->AddCircle(item.end, endpointRadius + 2.5f,
                                    IM_COL32(255, 255, 255, 255), 20, 1.5f);
            }
            const ImVec2 textSize = ImGui::CalcTextSize(axis.label);
            drawList->AddText({item.end.x - textSize.x * 0.5f, item.end.y - textSize.y * 0.5f},
                              IM_COL32(255, 255, 255, 255), axis.label);
        } else {
            drawList->AddCircle(item.end, negativeRadius, color, 16, 1.5f);
            if (isCurrent || isHovered) {
                drawList->AddCircle(item.end, negativeRadius + 2.5f,
                                    IM_COL32(255, 255, 255, 255), 16, 1.5f);
            }
        }
    }

    // 中心（クリックで Persp/Ortho 切替）。平行投影中は四角く描いて区別する。
    const ImU32 centerColor =
        result.hoveredCenter ? IM_COL32(255, 255, 255, 255) : IM_COL32(200, 210, 225, 255);
    if (orthographic) {
        drawList->AddRectFilled({center.x - centerRadius, center.y - centerRadius},
                                {center.x + centerRadius, center.y + centerRadius}, centerColor,
                                2.0f);
    } else {
        drawList->AddCircleFilled(center, centerRadius, centerColor, 20);
    }
    return result;
}

} // namespace MuDX::Editor
