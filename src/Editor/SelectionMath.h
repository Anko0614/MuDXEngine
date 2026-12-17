#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Editor {

// フォーカス・スナップ・複数選択で使う計算（描画から切り出した判定・変換用）。
// 行列はエンジン全体と同じ行優先・行ベクトル方式（点 p の変換は p * M）。

// 値を刻みの倍数へ丸める（最も近い倍数。ちょうど中間は0から遠い方へ）。
// 刻みが0以下なら値をそのまま返す。負の値でも対称に丸める。
inline float SnapValue(float value, float step) {
    if (step <= 0.0f || !std::isfinite(value)) {
        return value;
    }
    return std::round(value / step) * step;
}

// ベクトルの各成分を刻みの倍数へ丸める。
inline Core::Vec3 SnapVec3(Core::Vec3 value, float step) {
    return {SnapValue(value.x, step), SnapValue(value.y, step), SnapValue(value.z, step)};
}

// スケール用の丸め。丸めた結果が0になると潰れてしまうため、
// 0になった場合は符号を保ったまま1刻み分にする。
inline float SnapScaleValue(float value, float step) {
    if (step <= 0.0f || !std::isfinite(value)) {
        return value;
    }
    const float snapped = SnapValue(value, step);
    if (snapped == 0.0f) {
        return value < 0.0f ? -step : step;
    }
    return snapped;
}

// 軸まわりの回転行列（行ベクトル方式）。軸は正規化して使う。
// Mat4RotationX/Y/Z と同じ向きの回転になる。エンジンのY回転は左手系のため
// 右手系のRodrigues回転とはY軸成分の符号が逆になる（軸のY成分を反転して合わせる）。
inline Core::Mat4 Mat4RotationAxisAngle(Core::Vec3 axis, float radians) {
    const float length = axis.Length();
    if (length <= 0.0f) {
        return Core::Mat4Identity();
    }
    const Core::Vec3 a{axis.x / length, -axis.y / length, axis.z / length};
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float t = 1.0f - c;
    Core::Mat4 result = Core::Mat4Identity();
    // 列ベクトル方式のRodrigues回転を転置したもの（行ベクトル方式）。
    result.m[0][0] = t * a.x * a.x + c;
    result.m[0][1] = t * a.x * a.y + s * a.z;
    result.m[0][2] = t * a.x * a.z - s * a.y;
    result.m[1][0] = t * a.x * a.y - s * a.z;
    result.m[1][1] = t * a.y * a.y + c;
    result.m[1][2] = t * a.y * a.z + s * a.x;
    result.m[2][0] = t * a.x * a.z + s * a.y;
    result.m[2][1] = t * a.y * a.z - s * a.x;
    result.m[2][2] = t * a.z * a.z + c;
    return result;
}

// 回転行列同士の差分（開始→現在）の回転角と軸を求める。
// 戻り値は回転角（ラジアン、0〜π）。軸は outAxis へ入れる（角がほぼ0なら未設定）。
inline float RotationDeltaAngleAxis(const Core::Mat4& startRotation,
                                    const Core::Mat4& currentRotation, Core::Vec3& outAxis) {
    // 行ベクトル方式では current = start * delta なので delta = start^-1 * current。
    const Core::Mat4 delta =
        Core::Mat4Multiply(Core::Mat4Inverse(startRotation), currentRotation);
    const float trace = delta.m[0][0] + delta.m[1][1] + delta.m[2][2];
    const float cosAngle = std::clamp((trace - 1.0f) * 0.5f, -1.0f, 1.0f);
    const float angle = std::acos(cosAngle);
    if (angle < 1e-5f) {
        outAxis = {0.0f, 1.0f, 0.0f};
        return 0.0f;
    }
    if (angle > 3.14159f - 1e-3f) {
        // π付近では反対称成分が消えるため、対角成分から軸を求める。
        Core::Vec3 axis{std::sqrt(std::max(0.0f, (delta.m[0][0] + 1.0f) * 0.5f)),
                        std::sqrt(std::max(0.0f, (delta.m[1][1] + 1.0f) * 0.5f)),
                        std::sqrt(std::max(0.0f, (delta.m[2][2] + 1.0f) * 0.5f))};
        // 符号は非対角成分の符号に合わせる（行ベクトル方式では m[i][j] と m[j][i] の和）。
        if (delta.m[0][1] + delta.m[1][0] < 0.0f) axis.y = -axis.y;
        if (delta.m[0][2] + delta.m[2][0] < 0.0f) axis.z = -axis.z;
        if (delta.m[1][2] + delta.m[2][1] < 0.0f) axis.z = -axis.z;
        outAxis = axis.Normalized();
        if (outAxis.Length() <= 0.0f) {
            outAxis = {0.0f, 1.0f, 0.0f};
        }
        // Mat4RotationAxisAngle の軸の向き（エンジン規約）に合わせる。
        outAxis.y = -outAxis.y;
        return angle;
    }
    // 行ベクトル方式の回転行列では、軸は (m[1][2]-m[2][1], m[2][0]-m[0][2], m[0][1]-m[1][0])
    // に比例する（列ベクトル方式の転置のため符号が逆になる）。
    const Core::Vec3 axis{delta.m[1][2] - delta.m[2][1], delta.m[2][0] - delta.m[0][2],
                          delta.m[0][1] - delta.m[1][0]};
    outAxis = axis.Normalized();
    // Mat4RotationAxisAngle の軸の向き（エンジン規約）に合わせる。
    outAxis.y = -outAxis.y;
    return angle;
}

// 現在の回転を、開始回転からの差分角が刻みの倍数になるよう丸める。
// 開始回転自体は変えない（ドラッグ開始時の向きを基準にする）。
inline Core::Mat4 SnapRotation(const Core::Mat4& startRotation, const Core::Mat4& currentRotation,
                               float stepDegrees) {
    if (stepDegrees <= 0.0f) {
        return currentRotation;
    }
    Core::Vec3 axis{};
    const float angle = RotationDeltaAngleAxis(startRotation, currentRotation, axis);
    if (angle < 1e-5f) {
        return currentRotation;
    }
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    const float snappedAngle = SnapValue(angle, stepDegrees * kDegToRad);
    return Core::Mat4Multiply(startRotation, Mat4RotationAxisAngle(axis, snappedAngle));
}

// ギズモ操作の種類（EditorScene の m_gizmoOperation と対応）。
enum class GizmoSnapOperation {
    Translate = 0,
    Rotate = 1,
    Scale = 2,
};

// ピボット行列へスナップを適用する。操作中の種類に対応する成分だけを丸める
// （移動中に既存のスケールが丸められて変わる、といった副作用を防ぐ）。
inline Core::Mat4 SnapPivotMatrix(const Core::Mat4& startPivot, const Core::Mat4& currentPivot,
                                  GizmoSnapOperation operation, float snapMove,
                                  float snapRotateDegrees, float snapScale) {
    Core::Vec3 startPos{};
    Core::Vec3 startRot{};
    Core::Vec3 startScale{};
    Core::Mat4DecomposeTRS(startPivot, startPos, startRot, startScale);
    Core::Vec3 pos{};
    Core::Vec3 rot{};
    Core::Vec3 scale{};
    Core::Mat4DecomposeTRS(currentPivot, pos, rot, scale);

    if (operation == GizmoSnapOperation::Translate) {
        pos = SnapVec3(pos, snapMove);
    } else if (operation == GizmoSnapOperation::Rotate) {
        const Core::Mat4 startRotation = Core::Mat4ComposeTRS({0.0f, 0.0f, 0.0f}, startRot,
                                                              {1.0f, 1.0f, 1.0f});
        const Core::Mat4 currentRotation =
            Core::Mat4ComposeTRS({0.0f, 0.0f, 0.0f}, rot, {1.0f, 1.0f, 1.0f});
        const Core::Mat4 snapped = SnapRotation(startRotation, currentRotation, snapRotateDegrees);
        Core::Vec3 snappedPos{};
        Core::Vec3 snappedScale{};
        Core::Mat4DecomposeTRS(snapped, snappedPos, rot, snappedScale);
    } else {
        scale = {SnapScaleValue(scale.x, snapScale), SnapScaleValue(scale.y, snapScale),
                 SnapScaleValue(scale.z, snapScale)};
    }
    return Core::Mat4ComposeTRS(pos, rot, scale);
}

// バウンディング球（フォーカス計算用）。
struct SphereBounds {
    Core::Vec3 center{};
    float radius = 0.0f;
    bool valid = false;
};

// 2つのバウンディング球を両方含む球にまとめる。
inline SphereBounds MergeSphereBounds(const SphereBounds& a, const SphereBounds& b) {
    if (!a.valid) {
        return b;
    }
    if (!b.valid) {
        return a;
    }
    const Core::Vec3 delta = b.center - a.center;
    const float distance = delta.Length();
    if (distance + b.radius <= a.radius) {
        return a;
    }
    if (distance + a.radius <= b.radius) {
        return b;
    }
    const float radius = (distance + a.radius + b.radius) * 0.5f;
    const float t = distance > 0.0f ? (radius - a.radius) / distance : 0.0f;
    return SphereBounds{a.center + delta * t, radius, true};
}

// バウンディング球が画角に収まるカメラ距離（中心までの距離）。
// 縦横どちらの画角でも収まるよう、小さい方の半画角で計算する。
inline float ComputeFocusDistance(float radius, float fovYRadians, float aspect) {
    const float safeRadius = std::max(radius, 0.05f);
    const float halfY = std::clamp(fovYRadians * 0.5f, 0.05f, 1.5f);
    const float safeAspect = aspect > 0.0f ? aspect : 1.0f;
    const float halfX = std::atan(std::tan(halfY) * safeAspect);
    const float halfMin = std::min(halfY, halfX);
    return safeRadius / std::sin(halfMin);
}

// 2D表示でバウンディング球が収まる平行投影の半分の高さ。
inline float ComputeOrthoHalfHeight(float radius, float aspect) {
    const float safeRadius = std::max(radius, 0.05f);
    const float safeAspect = aspect > 0.0f ? aspect : 1.0f;
    return std::max(safeRadius, safeRadius / safeAspect);
}

// 選択のうち、祖先に他の選択を含まないもの（変換を直接適用する対象）を返す。
// 親子を両方選択した場合、子は親の変換で一緒に動くため直接適用しない（二重変換防止）。
// 循環した親子関係でも、辿ったIDを覚えて止まる。選択の並び順は保つ。
inline std::vector<std::uint32_t> ComputeSelectionRoots(
    const std::vector<std::uint32_t>& selectedIds,
    const std::unordered_map<std::uint32_t, std::uint32_t>& parentById) {
    const std::unordered_set<std::uint32_t> selected(selectedIds.begin(), selectedIds.end());
    std::vector<std::uint32_t> roots;
    for (std::uint32_t id : selectedIds) {
        bool hasSelectedAncestor = false;
        std::unordered_set<std::uint32_t> visited{id};
        std::uint32_t cursor = id;
        while (true) {
            const auto it = parentById.find(cursor);
            if (it == parentById.end() || it->second == 0) {
                break;
            }
            const std::uint32_t parent = it->second;
            if (!visited.insert(parent).second) {
                break; // 循環（自分自身へ戻る場合も祖先とはみなさない）
            }
            if (selected.find(parent) != selected.end()) {
                hasSelectedAncestor = true;
                break;
            }
            cursor = parent;
        }
        if (!hasSelectedAncestor) {
            roots.push_back(id);
        }
    }
    return roots;
}

// 表示順の中で、アンカーから対象までの範囲（両端含む）を返す。
// アンカーが表示順に無い場合は対象だけを返す。
inline std::vector<std::uint32_t> ComputeRangeSelection(
    const std::vector<std::uint32_t>& displayOrder, std::uint32_t anchorId,
    std::uint32_t targetId) {
    std::size_t anchorIndex = displayOrder.size();
    std::size_t targetIndex = displayOrder.size();
    for (std::size_t i = 0; i < displayOrder.size(); ++i) {
        if (displayOrder[i] == anchorId) {
            anchorIndex = i;
        }
        if (displayOrder[i] == targetId) {
            targetIndex = i;
        }
    }
    if (anchorIndex >= displayOrder.size() || targetIndex >= displayOrder.size()) {
        return {targetId};
    }
    const std::size_t begin = std::min(anchorIndex, targetIndex);
    const std::size_t end = std::max(anchorIndex, targetIndex);
    return std::vector<std::uint32_t>(displayOrder.begin() + static_cast<std::ptrdiff_t>(begin),
                                      displayOrder.begin() + static_cast<std::ptrdiff_t>(end) + 1);
}

// 位置の平均（グループピボットの中心）。
inline Core::Vec3 ComputePivotCenter(const std::vector<Core::Vec3>& positions) {
    if (positions.empty()) {
        return {};
    }
    Core::Vec3 sum{};
    for (const Core::Vec3& position : positions) {
        sum = sum + position;
    }
    return sum * (1.0f / static_cast<float>(positions.size()));
}

// ピボットの開始→現在の変化を、ワールド空間で後から適用する変換として求める。
// 行ベクトル方式では delta = start^-1 * current で、点は p * delta と変換される。
inline Core::Mat4 ComputeGroupDelta(const Core::Mat4& pivotStart, const Core::Mat4& pivotCurrent) {
    return Core::Mat4Multiply(Core::Mat4Inverse(pivotStart), pivotCurrent);
}

// ドラッグ開始時のワールド行列へグループ変換を適用する。
inline Core::Mat4 ApplyGroupDelta(const Core::Mat4& worldStart, const Core::Mat4& delta) {
    return Core::Mat4Multiply(worldStart, delta);
}

} // namespace MuDX::Editor
