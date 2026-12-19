#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Editor {

// エンティティの整列・等間隔配置で使う計算（描画から切り出した判定・変換用）。
// 行列はエンジン全体と同じ行優先・行ベクトル方式（点 p の変換は p * M）。
// 整列はワールド座標の軸平行境界（AABB）を基準にし、移動量は
// ワールド空間の平行移動として求める。ローカル座標への変換は
// ComputeNewLocalPosition が条件チェック付きで行う。

// ワールド空間の軸平行境界（見た目の端を表す）。
struct AlignBounds {
    Core::Vec3 min{};
    Core::Vec3 max{};
    bool valid = false;
};

// 2つの境界を両方含む境界にまとめる。無効・非有限の境界は無視する。
inline AlignBounds MergeAlignBounds(const AlignBounds& a, const AlignBounds& b) {
    const auto isUsable = [](const AlignBounds& bounds) {
        return bounds.valid && std::isfinite(bounds.min.x) && std::isfinite(bounds.min.y) &&
               std::isfinite(bounds.min.z) && std::isfinite(bounds.max.x) &&
               std::isfinite(bounds.max.y) && std::isfinite(bounds.max.z);
    };
    if (!isUsable(a)) {
        return isUsable(b) ? b : AlignBounds{};
    }
    if (!isUsable(b)) {
        return a;
    }
    AlignBounds result;
    result.min = {std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y),
                  std::min(a.min.z, b.min.z)};
    result.max = {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y),
                  std::max(a.max.z, b.max.z)};
    result.valid = true;
    return result;
}

// ローカル空間の箱（min〜max）をワールド行列で変換し、
// 8頂点を含むワールド空間の軸平行境界を求める。
// 回転したエンティティでも、見た目の端を軸ごとに正しく拾える。
inline AlignBounds WorldAabbFromLocalBox(const Core::Mat4& world, Core::Vec3 localMin,
                                         Core::Vec3 localMax) {
    AlignBounds result;
    for (int corner = 0; corner < 8; ++corner) {
        const Core::Vec3 local{(corner & 1) != 0 ? localMax.x : localMin.x,
                               (corner & 2) != 0 ? localMax.y : localMin.y,
                               (corner & 4) != 0 ? localMax.z : localMin.z};
        const Core::Vec3 point = Core::Mat4TransformPoint(world, local);
        if (!result.valid) {
            result.min = point;
            result.max = point;
            result.valid = true;
        } else {
            result.min = {std::min(result.min.x, point.x), std::min(result.min.y, point.y),
                          std::min(result.min.z, point.z)};
            result.max = {std::max(result.max.x, point.x), std::max(result.max.y, point.y),
                          std::max(result.max.z, point.z)};
        }
    }
    return result;
}

// Undo履歴パネルへ出す整列・配置ラベルの固定文言。
// 日本語フォントのグリフ範囲へ明示的に足すために一覧化する。
inline constexpr const char* kAlignLabelTexts[] = {
    "整列", "等間隔配置", "最小端揃え", "中央揃え", "最大端揃え", "軸",
};

// 整列・配置の対象軸。
enum class AlignAxis {
    X = 0,
    Y = 1,
    Z = 2,
};

// 整列の揃え方（境界のどの位置を合わせるか）。
enum class AlignMode {
    Min = 0,    // 最小端（-側の端）
    Center = 1, // 中央
    Max = 2,    // 最大端（+側の端）
};

// 整列・配置の対象1件。bounds はワールド境界で、
// 境界が取れない場合はピボット位置の点境界（min == max == worldPosition）にする。
struct AlignItem {
    std::uint32_t id = 0;
    Core::Vec3 worldPosition{};
    AlignBounds bounds;
};

inline float AlignAxisComponent(Core::Vec3 value, AlignAxis axis) {
    return axis == AlignAxis::X ? value.x : (axis == AlignAxis::Y ? value.y : value.z);
}

// 境界の軸成分（最小端・中央・最大端）。
inline float AlignBoundsMin(const AlignBounds& bounds, AlignAxis axis) {
    return AlignAxisComponent(bounds.min, axis);
}
inline float AlignBoundsMax(const AlignBounds& bounds, AlignAxis axis) {
    return AlignAxisComponent(bounds.max, axis);
}
inline float AlignBoundsCenter(const AlignBounds& bounds, AlignAxis axis) {
    return (AlignBoundsMin(bounds, axis) + AlignBoundsMax(bounds, axis)) * 0.5f;
}

// 整列の移動量（軸方向の成分のみ）を対象ごとに求める。
// 基準は選択全体の境界: 最小端揃えは全体の最小端、最大端揃えは全体の最大端、
// 中央揃えは全体の中央に、各対象の対応位置を合わせる。
// 対象が2個未満・非有限の境界が混ざる場合は空を返す（何もしない）。
inline std::vector<float> ComputeAlignDeltas(const std::vector<AlignItem>& items,
                                             AlignAxis axis, AlignMode mode) {
    if (items.size() < 2) {
        return {};
    }
    float overallMin = AlignBoundsMin(items[0].bounds, axis);
    float overallMax = AlignBoundsMax(items[0].bounds, axis);
    for (const AlignItem& item : items) {
        if (!item.bounds.valid) {
            return {};
        }
        overallMin = std::min(overallMin, AlignBoundsMin(item.bounds, axis));
        overallMax = std::max(overallMax, AlignBoundsMax(item.bounds, axis));
    }
    if (!std::isfinite(overallMin) || !std::isfinite(overallMax)) {
        return {};
    }
    const float target = mode == AlignMode::Min
                             ? overallMin
                             : (mode == AlignMode::Max
                                    ? overallMax
                                    : (overallMin + overallMax) * 0.5f);
    std::vector<float> deltas;
    deltas.reserve(items.size());
    for (const AlignItem& item : items) {
        const float reference = mode == AlignMode::Min
                                    ? AlignBoundsMin(item.bounds, axis)
                                    : (mode == AlignMode::Max
                                           ? AlignBoundsMax(item.bounds, axis)
                                           : AlignBoundsCenter(item.bounds, axis));
        deltas.push_back(target - reference);
    }
    return deltas;
}

// 等間隔配置の移動量（軸方向の成分のみ）を対象ごとに求める。
// 境界の中央の順に並べ、両端の対象は動かさず、
// 隣り合う境界同士の隙間が等しくなるよう中間を配置する。
// 大きさの違う対象が混ざっても見た目の隙間が揃う。
// 対象が3個未満・非有限の境界が混ざる場合は空を返す。
inline std::vector<float> ComputeDistributeDeltas(const std::vector<AlignItem>& items,
                                                  AlignAxis axis) {
    if (items.size() < 3) {
        return {};
    }
    for (const AlignItem& item : items) {
        if (!item.bounds.valid || !std::isfinite(AlignBoundsMin(item.bounds, axis)) ||
            !std::isfinite(AlignBoundsMax(item.bounds, axis))) {
            return {};
        }
    }
    // 中央の昇順に並べる。同点はID順にして結果を安定させる。
    std::vector<std::size_t> order(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&items, axis](std::size_t a, std::size_t b) {
        const float centerA = AlignBoundsCenter(items[a].bounds, axis);
        const float centerB = AlignBoundsCenter(items[b].bounds, axis);
        if (centerA != centerB) {
            return centerA < centerB;
        }
        return items[a].id < items[b].id;
    });

    // 両端（中央順の最初と最後）は固定し、その内側の空きを
    // 中間の対象の大きさと等しい隙間で埋める。
    const AlignItem& first = items[order.front()];
    const AlignItem& last = items[order.back()];
    float middleSize = 0.0f;
    for (std::size_t i = 1; i + 1 < order.size(); ++i) {
        const AlignItem& item = items[order[i]];
        middleSize += AlignBoundsMax(item.bounds, axis) - AlignBoundsMin(item.bounds, axis);
    }
    const float innerSpan = AlignBoundsMin(last.bounds, axis) - AlignBoundsMax(first.bounds, axis);
    const float gap = (innerSpan - middleSize) / static_cast<float>(items.size() - 1);

    std::vector<float> deltas(items.size(), 0.0f);
    float cursor = AlignBoundsMax(first.bounds, axis) + gap;
    for (std::size_t i = 1; i + 1 < order.size(); ++i) {
        const AlignItem& item = items[order[i]];
        const float size = AlignBoundsMax(item.bounds, axis) - AlignBoundsMin(item.bounds, axis);
        deltas[order[i]] = cursor - AlignBoundsMin(item.bounds, axis);
        cursor += size + gap;
    }
    return deltas;
}

// ワールド座標の目標位置から、親のワールド行列を踏まえたローカル位置を求める。
// 親が無い場合は目標位置そのまま。親がある場合は逆行列で変換し、
// 往復変換（ローカル→ワールド）が目標と一致することを確認する。
// 親の変換が潰れている（スケール0等）場合は往復が合わず false を返す
// （呼び出し側はシーンを変更せずに中止できる）。
inline bool ComputeNewLocalPosition(const Core::Mat4& parentWorld, bool hasParent,
                                    Core::Vec3 targetWorldPosition,
                                    Core::Vec3& outLocalPosition) {
    if (!std::isfinite(targetWorldPosition.x) || !std::isfinite(targetWorldPosition.y) ||
        !std::isfinite(targetWorldPosition.z)) {
        return false;
    }
    if (!hasParent) {
        outLocalPosition = targetWorldPosition;
        return true;
    }
    const Core::Vec3 local =
        Core::Mat4TransformPoint(Core::Mat4Inverse(parentWorld), targetWorldPosition);
    if (!std::isfinite(local.x) || !std::isfinite(local.y) || !std::isfinite(local.z)) {
        return false;
    }
    // 逆行列が存在しない場合は Mat4Inverse が単位行列を返すため、
    // 往復変換で目標へ戻るかを確認して潰れた親を検出する。
    const Core::Vec3 roundTrip = Core::Mat4TransformPoint(parentWorld, local);
    const Core::Vec3 error = roundTrip - targetWorldPosition;
    const float scale = std::max({1.0f, std::abs(targetWorldPosition.x),
                                  std::abs(targetWorldPosition.y),
                                  std::abs(targetWorldPosition.z)});
    if (error.Length() > 1e-3f * scale) {
        return false;
    }
    outLocalPosition = local;
    return true;
}

} // namespace MuDX::Editor
