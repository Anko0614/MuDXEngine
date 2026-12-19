#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include "../Core/Math.h"
#include "Scene.h"
#include "ShadowMapMath.h"

namespace MuDX::Engine {

// マルチライト（Forward+）の基盤計算。
// 画面をタイル×深度スライスのクラスタへ分け、各クラスタに影響する
// 局所ライト（ポイント／スポット）の一覧をCPUで作る。シェーダは
// 自分のクラスタの一覧だけを評価するため、ライト総数が増えても
// 1ピクセルあたりの評価数はクラスタ内の数に抑えられる。
// 方向性ライトは全体光としてクラスタ対象外で評価する。

// 局所ライトの総数上限。超過分は優先順位（近い・強い順）の低いものから落とす。
inline constexpr std::uint32_t kMaxLocalLights = 256;
// 方向性ライトの総数上限（主方向性ライトを含む）。
inline constexpr std::uint32_t kMaxDirectionalLights = 8;
// クラスタのタイル一辺（ピクセル）と深度スライス数。
inline constexpr std::uint32_t kClusterTileSize = 16;
inline constexpr std::uint32_t kClusterDepthSlices = 24;
// 1クラスタへ割り当てるライト数の上限。超過分は優先順位の低いものから落とす。
inline constexpr std::uint32_t kMaxLightsPerCluster = 64;
// クラスタ割り当ての総数上限（GPUバッファの容量上限）。
inline constexpr std::uint32_t kMaxClusterAssignments = 2097152;
// 影を描く局所ライトの上限（種類ごと）。
inline constexpr std::uint32_t kMaxSpotShadows = 4;
inline constexpr std::uint32_t kMaxPointShadows = 4;
// 局所ライト影の解像度上限（配列テクスチャのメモリを抑えるため）。
inline constexpr std::uint32_t kMaxSpotShadowMapSize = 2048;
inline constexpr std::uint32_t kMaxPointShadowMapSize = 1024;

inline float FiniteOr(float value, float fallback) {
    return std::isfinite(value) ? value : fallback;
}

// ライト設定を有効範囲へ丸める。読み込み・保存・描画の全経路で同じ
// 丸めを使うため、壊れた値でも描画や保存が壊れない。
inline LightComponent SanitizeLightComponent(LightComponent light) {
    light.color.r = std::clamp(FiniteOr(light.color.r, 1.0f), 0.0f, 1.0f);
    light.color.g = std::clamp(FiniteOr(light.color.g, 1.0f), 0.0f, 1.0f);
    light.color.b = std::clamp(FiniteOr(light.color.b, 1.0f), 0.0f, 1.0f);
    light.color.a = std::clamp(FiniteOr(light.color.a, 1.0f), 0.0f, 1.0f);
    light.intensity = std::clamp(FiniteOr(light.intensity, 1.0f), 0.0f, 100.0f);
    light.range = std::clamp(FiniteOr(light.range, 10.0f), 0.1f, 1000.0f);
    light.spotOuterAngle = std::clamp(FiniteOr(light.spotOuterAngle, 40.0f), 1.0f, 179.0f);
    light.spotInnerAngle =
        std::clamp(FiniteOr(light.spotInnerAngle, 25.0f), 0.0f, light.spotOuterAngle);
    light.shadowStrength = std::clamp(FiniteOr(light.shadowStrength, 1.0f), 0.0f, 1.0f);
    light.shadowDistance = std::clamp(FiniteOr(light.shadowDistance, 40.0f), 1.0f, 500.0f);
    light.shadowMapSize =
        static_cast<int>(NormalizeShadowMapSize(light.shadowMapSize));
    light.ambientStrength = std::clamp(FiniteOr(light.ambientStrength, 1.0f), 0.0f, 3.0f);
    return light;
}

// ライトの種類を変更する。方向性から局所ライト（ポイント／スポット）へ
// 変えた場合は、影の描画コストを避けるため影を既定で無効にする。
inline void ApplyLightTypeChange(LightComponent& light, LightType newType) {
    if (light.type == LightType::Directional && newType != LightType::Directional) {
        light.castShadow = false;
    }
    light.type = newType;
}

// ライト色の明るさ（優先順位の計算用）。
inline float LightColorLuminance(Core::Color color) {
    return 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
}

// ライトの重要度（強さ×色の明るさ）。影の選択など、カメラ位置に
// 依存しない優先順位に使う。
inline float LightImportance(const LightComponent& light) {
    return std::max(light.intensity, 0.0f) * LightColorLuminance(light.color);
}

// 局所ライトの優先順位。強いもの・カメラに近いものを優先する。
// 距離はライトの届く距離（range）で割って正規化し、遠くても範囲の
// 大きなライトが不当に落ちないようにする。
inline float LocalLightPriority(const LightComponent& light, float distanceToCamera) {
    const float range = std::max(light.range, 0.1f);
    const float distance = std::max(FiniteOr(distanceToCamera, 0.0f), 0.0f);
    return LightImportance(light) / (1.0f + distance / range);
}

// クラスタ割り当ての入力（局所ライト1灯分）。
struct ClusterLightInput {
    std::uint32_t entityId = 0;
    LightType type = LightType::Point;
    Core::Vec3 worldPosition{};
    Core::Vec3 worldDirection{0.0f, 0.0f, 1.0f}; // スポットの進行方向
    float range = 10.0f;
    float priority = 0.0f; // 大きいほど優先（LocalLightPriority の値）
};

// 局所ライトの選択結果。
struct LocalLightSelection {
    std::vector<std::uint32_t> selectedIndices; // 優先順位の高い順（入力配列の添字）
    std::uint32_t droppedCount = 0;             // 上限で落とした数
};

// 局所ライトを上限まで選ぶ。優先順位の高い順（同点はIDの小さい順）に
// 並べ、上限を超えた分を落とす。
inline LocalLightSelection SelectLocalLights(const std::vector<ClusterLightInput>& lights,
                                             std::uint32_t cap = kMaxLocalLights) {
    LocalLightSelection selection;
    std::vector<std::uint32_t> order(lights.size());
    for (std::uint32_t i = 0; i < lights.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&lights](std::uint32_t a, std::uint32_t b) {
        if (lights[a].priority != lights[b].priority) {
            return lights[a].priority > lights[b].priority;
        }
        return lights[a].entityId < lights[b].entityId;
    });
    const std::uint32_t take = std::min<std::uint32_t>(cap, static_cast<std::uint32_t>(order.size()));
    selection.selectedIndices.assign(order.begin(), order.begin() + take);
    selection.droppedCount = static_cast<std::uint32_t>(order.size()) - take;
    return selection;
}

// 投影行列から深度範囲を取り出す。
struct ProjectionDepthRange {
    float nearZ = 0.1f;
    float farZ = 100.0f;
    bool orthographic = false;
    bool valid = false;
};

inline ProjectionDepthRange ComputeProjectionDepthRange(const Core::Mat4& projection) {
    ProjectionDepthRange range;
    const float m22 = projection.m[2][2];
    const float m32 = projection.m[3][2];
    const float m23 = projection.m[2][3];
    const float m33 = projection.m[3][3];
    if (!std::isfinite(m22) || !std::isfinite(m32) || m22 == 0.0f) {
        return range;
    }
    if (std::abs(m23) > 0.5f && std::abs(m33) < 0.5f) {
        // 透視投影: m22 = far/(far-near), m32 = -near*far/(far-near)
        range.orthographic = false;
        range.nearZ = -m32 / m22;
        const float denom = m22 - 1.0f;
        if (denom == 0.0f) {
            return range;
        }
        range.farZ = -m32 / denom;
    } else {
        // 平行投影: m22 = 1/(far-near), m32 = -near/(far-near)
        range.orthographic = true;
        range.nearZ = -m32 / m22;
        range.farZ = range.nearZ + 1.0f / m22;
    }
    if (!std::isfinite(range.nearZ) || !std::isfinite(range.farZ) ||
        range.farZ <= range.nearZ) {
        return ProjectionDepthRange{};
    }
    if (!range.orthographic && range.nearZ <= 0.0f) {
        return ProjectionDepthRange{};
    }
    range.valid = true;
    return range;
}

// ビュー空間Zから深度スライス番号を求める。
// 透視投影は対数分割（手前を細かく）、平行投影は線形分割にする。
// シェーダ側（SceneRendererのHLSL）と同じ式。
inline std::uint32_t DepthSliceForViewZ(float viewZ, float nearZ, float farZ,
                                        std::uint32_t slices, bool orthographic) {
    if (slices == 0) {
        return 0;
    }
    float sliceF = 0.0f;
    if (orthographic) {
        sliceF = (viewZ - nearZ) / std::max(farZ - nearZ, 1e-4f) *
                 static_cast<float>(slices);
    } else {
        const float scale = static_cast<float>(slices) / std::log(farZ / nearZ);
        const float bias = -std::log(nearZ) * scale;
        sliceF = std::log(std::max(viewZ, nearZ)) * scale + bias;
    }
    if (!std::isfinite(sliceF)) {
        sliceF = 0.0f;
    }
    const float clamped =
        std::clamp(sliceF, 0.0f, static_cast<float>(slices) - 1.0f);
    return static_cast<std::uint32_t>(clamped);
}

// 深度スライスの境界（ビュー空間Zの下限と上限）を求める。
inline void DepthSliceBounds(std::uint32_t slice, float nearZ, float farZ,
                             std::uint32_t slices, bool orthographic, float& outNear,
                             float& outFar) {
    const float s = static_cast<float>(slice);
    const float n = static_cast<float>(std::max(slices, 1u));
    if (orthographic) {
        outNear = nearZ + (farZ - nearZ) * (s / n);
        outFar = nearZ + (farZ - nearZ) * ((s + 1.0f) / n);
    } else {
        const float ratio = farZ / nearZ;
        outNear = nearZ * std::pow(ratio, s / n);
        outFar = nearZ * std::pow(ratio, (s + 1.0f) / n);
    }
}

// クラスタ番号（スライス×タイルY×タイルXの順に並べる）。
inline std::uint32_t ClusterIndex(std::uint32_t tilesX, std::uint32_t tilesY,
                                  std::uint32_t tileX, std::uint32_t tileY,
                                  std::uint32_t slice) {
    return (slice * tilesY + tileY) * tilesX + tileX;
}

// ピクセル位置とビュー空間Zからクラスタ番号を求める（シェーダと同じ式）。
inline std::uint32_t ClusterIndexForPixel(float pixelX, float pixelY, float viewZ,
                                          std::uint32_t tilesX, std::uint32_t tilesY,
                                          std::uint32_t slices, float nearZ, float farZ,
                                          bool orthographic) {
    if (tilesX == 0 || tilesY == 0 || slices == 0) {
        return 0;
    }
    const auto tileOf = [](float pixel, std::uint32_t tiles) {
        const float t = std::floor(std::max(pixel, 0.0f) /
                                   static_cast<float>(kClusterTileSize));
        return static_cast<std::uint32_t>(
            std::clamp(t, 0.0f, static_cast<float>(tiles) - 1.0f));
    };
    const std::uint32_t tileX = tileOf(pixelX, tilesX);
    const std::uint32_t tileY = tileOf(pixelY, tilesY);
    const std::uint32_t slice = DepthSliceForViewZ(viewZ, nearZ, farZ, slices, orthographic);
    return ClusterIndex(tilesX, tilesY, tileX, tileY, slice);
}

// 球と軸平行ボックスの交差判定。
inline bool SphereIntersectsAabb(Core::Vec3 center, float radius, Core::Vec3 boxMin,
                                 Core::Vec3 boxMax) {
    const float dx = center.x < boxMin.x ? boxMin.x - center.x
                     : center.x > boxMax.x ? center.x - boxMax.x
                                           : 0.0f;
    const float dy = center.y < boxMin.y ? boxMin.y - center.y
                     : center.y > boxMax.y ? center.y - boxMax.y
                                           : 0.0f;
    const float dz = center.z < boxMin.z ? boxMin.z - center.z
                     : center.z > boxMax.z ? center.z - boxMax.z
                                           : 0.0f;
    return dx * dx + dy * dy + dz * dz <= radius * radius;
}

// 同次座標付きの点変換（wで割る）。変換できない場合は false。
inline bool TransformPointWithW(const Core::Mat4& m, Core::Vec3 v, Core::Vec3& out) {
    const float x = v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] + m.m[3][0];
    const float y = v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] + m.m[3][1];
    const float z = v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] + m.m[3][2];
    const float w = v.x * m.m[0][3] + v.y * m.m[1][3] + v.z * m.m[2][3] + m.m[3][3];
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !std::isfinite(w) || w == 0.0f) {
        return false;
    }
    out = {x / w, y / w, z / w};
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

// クラスタのビュー空間AABBを求める。NDCの8隅を逆投影して囲む。
// 求められない場合は空のAABB（min > max）を返す。
inline void ClusterViewAabb(const Core::Mat4& inverseProjection,
                            const Core::Mat4& projection, std::uint32_t tilesX,
                            std::uint32_t tilesY, std::uint32_t tileX, std::uint32_t tileY,
                            float sliceNearZ, float sliceFarZ, Core::Vec3& outMin,
                            Core::Vec3& outMax) {
    outMin = {1e30f, 1e30f, 1e30f};
    outMax = {-1e30f, -1e30f, -1e30f};
    if (tilesX == 0 || tilesY == 0) {
        return;
    }
    const float ndcX0 = static_cast<float>(tileX) * 2.0f / static_cast<float>(tilesX) - 1.0f;
    const float ndcX1 =
        static_cast<float>(tileX + 1) * 2.0f / static_cast<float>(tilesX) - 1.0f;
    // タイルYは画面上端が0。NDCのYは上が正のため反転する。
    const float ndcY1 = 1.0f - static_cast<float>(tileY) * 2.0f / static_cast<float>(tilesY);
    const float ndcY0 =
        1.0f - static_cast<float>(tileY + 1) * 2.0f / static_cast<float>(tilesY);
    // スライス境界のビュー空間ZをNDC深度へ変換する。
    Core::Vec3 depthNearNdc{};
    Core::Vec3 depthFarNdc{};
    if (!TransformPointWithW(projection, {0.0f, 0.0f, sliceNearZ}, depthNearNdc) ||
        !TransformPointWithW(projection, {0.0f, 0.0f, sliceFarZ}, depthFarNdc)) {
        return;
    }
    const float ndcXs[2] = {ndcX0, ndcX1};
    const float ndcYs[2] = {ndcY0, ndcY1};
    const float ndcZs[2] = {depthNearNdc.z, depthFarNdc.z};
    for (float ndcX : ndcXs) {
        for (float ndcY : ndcYs) {
            for (float ndcZ : ndcZs) {
                Core::Vec3 viewPoint{};
                if (!TransformPointWithW(inverseProjection, {ndcX, ndcY, ndcZ}, viewPoint)) {
                    continue;
                }
                outMin.x = std::min(outMin.x, viewPoint.x);
                outMin.y = std::min(outMin.y, viewPoint.y);
                outMin.z = std::min(outMin.z, viewPoint.z);
                outMax.x = std::max(outMax.x, viewPoint.x);
                outMax.y = std::max(outMax.y, viewPoint.y);
                outMax.z = std::max(outMax.z, viewPoint.z);
            }
        }
    }
}

// クラスタ1件分のライト一覧の範囲（GPUバッファ用）。
struct ClusterRange {
    std::uint32_t offset = 0;
    std::uint32_t count = 0;
};

// クラスタ構築の統計。
struct ClusterStats {
    std::uint32_t clusterCount = 0;
    std::uint32_t activeClusters = 0;        // ライトが1つ以上あるクラスタ数
    std::uint32_t maxLightsPerCluster = 0;   // 1クラスタの最大ライト数
    std::uint32_t totalAssignments = 0;      // 割り当て総数
    std::uint32_t truncatedAssignments = 0;  // 上限で落とした割り当て数
};

// クラスタ構築の結果。
struct ClusterBuildResult {
    std::uint32_t tilesX = 0;
    std::uint32_t tilesY = 0;
    std::uint32_t slices = 0;
    bool orthographic = false;
    float nearZ = 0.1f;
    float farZ = 100.0f;
    std::vector<ClusterRange> ranges;       // クラスタごとの範囲
    std::vector<std::uint32_t> lightIndices; // 選択済みライト配列への添字
    ClusterStats stats;
};

// 選択済み局所ライト（優先順位の高い順）からクラスタ割り当てを作る。
// lights の添字がそのまま lightIndices の値になる。
// ビューポートや投影が不正な場合は、全体を1クラスタとして扱う
// （ライトが消えるより、全ピクセルで評価する方が安全なため）。
inline ClusterBuildResult BuildClusters(const std::vector<ClusterLightInput>& lights,
                                        const Core::Mat4& view,
                                        const Core::Mat4& projection,
                                        std::uint32_t viewportWidth,
                                        std::uint32_t viewportHeight,
                                        std::uint32_t maxLightsPerCluster =
                                            kMaxLightsPerCluster,
                                        std::uint32_t maxAssignments =
                                            kMaxClusterAssignments) {
    ClusterBuildResult result;
    const ProjectionDepthRange depthRange = ComputeProjectionDepthRange(projection);
    const bool viewportValid = viewportWidth > 0 && viewportHeight > 0;
    if (!depthRange.valid || !viewportValid) {
        result.tilesX = 1;
        result.tilesY = 1;
        result.slices = 1;
        result.orthographic = depthRange.orthographic;
        result.nearZ = depthRange.valid ? depthRange.nearZ : 0.1f;
        result.farZ = depthRange.valid ? depthRange.farZ : 100.0f;
        result.ranges.assign(1, ClusterRange{});
        const std::uint32_t take = std::min<std::uint32_t>(
            {maxLightsPerCluster, maxAssignments,
             static_cast<std::uint32_t>(lights.size())});
        for (std::uint32_t i = 0; i < take; ++i) {
            result.lightIndices.push_back(i);
        }
        result.ranges[0].count = take;
        result.stats.clusterCount = 1;
        result.stats.activeClusters = take > 0 ? 1u : 0u;
        result.stats.maxLightsPerCluster = take;
        result.stats.totalAssignments = take;
        result.stats.truncatedAssignments =
            static_cast<std::uint32_t>(lights.size()) - take;
        return result;
    }

    result.tilesX = (viewportWidth + kClusterTileSize - 1) / kClusterTileSize;
    result.tilesY = (viewportHeight + kClusterTileSize - 1) / kClusterTileSize;
    result.slices = kClusterDepthSlices;
    result.orthographic = depthRange.orthographic;
    result.nearZ = depthRange.nearZ;
    result.farZ = depthRange.farZ;
    const std::uint32_t clusterCount = result.tilesX * result.tilesY * result.slices;
    result.stats.clusterCount = clusterCount;

    const Core::Mat4 inverseProjection = Core::Mat4Inverse(projection);

    // クラスタごとのAABBを先に作る（ライト数×クラスタ数の判定を軽くする）。
    std::vector<Core::Vec3> clusterMins(clusterCount);
    std::vector<Core::Vec3> clusterMaxs(clusterCount);
    for (std::uint32_t slice = 0; slice < result.slices; ++slice) {
        float sliceNear = 0.0f;
        float sliceFar = 0.0f;
        DepthSliceBounds(slice, result.nearZ, result.farZ, result.slices,
                         result.orthographic, sliceNear, sliceFar);
        for (std::uint32_t ty = 0; ty < result.tilesY; ++ty) {
            for (std::uint32_t tx = 0; tx < result.tilesX; ++tx) {
                const std::uint32_t index =
                    ClusterIndex(result.tilesX, result.tilesY, tx, ty, slice);
                ClusterViewAabb(inverseProjection, projection, result.tilesX,
                                result.tilesY, tx, ty, sliceNear, sliceFar,
                                clusterMins[index], clusterMaxs[index]);
            }
        }
    }

    // ライトごとに候補クラスタ範囲を絞り、球とAABBの交差で割り当てる。
    // 優先順位の高い順に処理するため、上限で落ちるのは優先順位の低い方になる。
    std::vector<std::uint32_t> counts(clusterCount, 0);
    std::vector<std::vector<std::uint32_t>> perLightClusters(lights.size());
    std::uint32_t truncated = 0;
    for (std::uint32_t lightIndex = 0; lightIndex < lights.size(); ++lightIndex) {
        const ClusterLightInput& light = lights[lightIndex];
        const Core::Vec3 viewPos = Core::Mat4TransformPoint(view, light.worldPosition);
        const float radius = std::max(FiniteOr(light.range, 0.0f), 0.0f);
        if (!std::isfinite(viewPos.x) || !std::isfinite(viewPos.y) ||
            !std::isfinite(viewPos.z) || radius <= 0.0f) {
            continue;
        }
        const std::uint32_t sliceMin = DepthSliceForViewZ(
            viewPos.z - radius, result.nearZ, result.farZ, result.slices,
            result.orthographic);
        const std::uint32_t sliceMax = DepthSliceForViewZ(
            viewPos.z + radius, result.nearZ, result.farZ, result.slices,
            result.orthographic);
        // 球のAABBの8隅を投影してタイル範囲を求める。投影できない隅
        // （カメラより後ろ等）がある場合は全タイルを候補にする。
        std::uint32_t tileXMin = 0;
        std::uint32_t tileXMax = result.tilesX - 1;
        std::uint32_t tileYMin = 0;
        std::uint32_t tileYMax = result.tilesY - 1;
        {
            float ndcMinX = 1e30f;
            float ndcMaxX = -1e30f;
            float ndcMinY = 1e30f;
            float ndcMaxY = -1e30f;
            bool projectable = true;
            for (int corner = 0; corner < 8; ++corner) {
                const Core::Vec3 cornerPos{
                    viewPos.x + ((corner & 1) ? radius : -radius),
                    viewPos.y + ((corner & 2) ? radius : -radius),
                    viewPos.z + ((corner & 4) ? radius : -radius)};
                Core::Vec3 ndc{};
                if (!TransformPointWithW(projection, cornerPos, ndc)) {
                    projectable = false;
                    break;
                }
                // 透視投影ではカメラ後方の隅が反転して写るため候補を広げる。
                if (!result.orthographic && cornerPos.z <= 0.0f) {
                    projectable = false;
                    break;
                }
                ndcMinX = std::min(ndcMinX, ndc.x);
                ndcMaxX = std::max(ndcMaxX, ndc.x);
                ndcMinY = std::min(ndcMinY, ndc.y);
                ndcMaxY = std::max(ndcMaxY, ndc.y);
            }
            if (projectable) {
                const auto tileXOf = [&result](float ndcX) {
                    const float t = std::floor((ndcX + 1.0f) * 0.5f *
                                               static_cast<float>(result.tilesX));
                    return static_cast<std::uint32_t>(std::clamp(
                        t, 0.0f, static_cast<float>(result.tilesX) - 1.0f));
                };
                const auto tileYOf = [&result](float ndcY) {
                    const float t = std::floor((1.0f - ndcY) * 0.5f *
                                               static_cast<float>(result.tilesY));
                    return static_cast<std::uint32_t>(std::clamp(
                        t, 0.0f, static_cast<float>(result.tilesY) - 1.0f));
                };
                tileXMin = tileXOf(ndcMinX);
                tileXMax = tileXOf(ndcMaxX);
                tileYMin = tileYOf(ndcMaxY);
                tileYMax = tileYOf(ndcMinY);
            }
        }
        for (std::uint32_t slice = sliceMin; slice <= sliceMax; ++slice) {
            for (std::uint32_t ty = tileYMin; ty <= tileYMax; ++ty) {
                for (std::uint32_t tx = tileXMin; tx <= tileXMax; ++tx) {
                    const std::uint32_t index =
                        ClusterIndex(result.tilesX, result.tilesY, tx, ty, slice);
                    if (!SphereIntersectsAabb(viewPos, radius, clusterMins[index],
                                              clusterMaxs[index])) {
                        continue;
                    }
                    if (counts[index] >= maxLightsPerCluster) {
                        ++truncated;
                        continue;
                    }
                    ++counts[index];
                    perLightClusters[lightIndex].push_back(index);
                }
            }
        }
    }

    // 前方和でオフセットを作り、ライト順に詰める。
    result.ranges.resize(clusterCount);
    std::uint32_t running = 0;
    for (std::uint32_t i = 0; i < clusterCount; ++i) {
        result.ranges[i].offset = running;
        result.ranges[i].count = counts[i];
        running += counts[i];
        if (counts[i] > 0) {
            ++result.stats.activeClusters;
        }
        result.stats.maxLightsPerCluster =
            std::max(result.stats.maxLightsPerCluster, counts[i]);
    }
    if (running > maxAssignments) {
        // 総数上限を超える場合は、優先順位の低いライトの割り当てから落とす。
        // perLightClusters は優先順位順のため、後ろから削る。
        std::uint32_t excess = running - maxAssignments;
        for (std::size_t li = perLightClusters.size(); li-- > 0 && excess > 0;) {
            auto& clusters = perLightClusters[li];
            while (!clusters.empty() && excess > 0) {
                const std::uint32_t index = clusters.back();
                clusters.pop_back();
                --counts[index];
                --excess;
                ++truncated;
            }
        }
        running = 0;
        result.stats.activeClusters = 0;
        result.stats.maxLightsPerCluster = 0;
        for (std::uint32_t i = 0; i < clusterCount; ++i) {
            result.ranges[i].offset = running;
            result.ranges[i].count = counts[i];
            running += counts[i];
            if (counts[i] > 0) {
                ++result.stats.activeClusters;
            }
            result.stats.maxLightsPerCluster =
                std::max(result.stats.maxLightsPerCluster, counts[i]);
        }
    }
    result.lightIndices.assign(running, 0);
    std::vector<std::uint32_t> cursors(clusterCount);
    for (std::uint32_t i = 0; i < clusterCount; ++i) {
        cursors[i] = result.ranges[i].offset;
    }
    for (std::uint32_t lightIndex = 0; lightIndex < lights.size(); ++lightIndex) {
        for (std::uint32_t index : perLightClusters[lightIndex]) {
            result.lightIndices[cursors[index]++] = lightIndex;
        }
    }
    result.stats.totalAssignments = running;
    result.stats.truncatedAssignments = truncated;
    return result;
}

// 影の選択状態（Inspectorの理由表示用）。
enum class ShadowLightStatus {
    Disabled,       // Cast Shadow が無効
    StrengthZero,   // Shadow Strength が0
    Active,         // 影を描く
    OverCap,        // 上限超過で描かない
    ResourceFailed, // 影テクスチャの作成に失敗した
};

// 影選択の入力（ライト1灯分）。
struct ShadowCandidate {
    std::uint32_t entityId = 0;
    LightType type = LightType::Directional;
    bool castShadow = false;
    float shadowStrength = 0.0f;
    float importance = 0.0f; // LightImportance の値
};

// 影選択の結果。
struct ShadowSelection {
    bool hasDirectional = false;
    std::uint32_t directionalEntityId = 0;
    std::map<std::uint32_t, std::uint32_t> spotIndexByEntity;  // 影テクスチャ配列の添字
    std::map<std::uint32_t, std::uint32_t> pointIndexByEntity; // キューブ配列の添字
    std::map<std::uint32_t, ShadowLightStatus> statusByEntity;
    std::uint32_t droppedCount = 0; // 上限で落とした数
};

// 影を描くライトを選ぶ。方向性ライトは最小IDの1灯、スポット／ポイントは
// 重要度の高い順（同点はIDの小さい順）に種類ごとの上限まで選ぶ。
inline ShadowSelection SelectShadowLights(const std::vector<ShadowCandidate>& candidates) {
    ShadowSelection selection;
    std::vector<const ShadowCandidate*> spots;
    std::vector<const ShadowCandidate*> points;
    for (const ShadowCandidate& candidate : candidates) {
        if (!candidate.castShadow) {
            selection.statusByEntity[candidate.entityId] = ShadowLightStatus::Disabled;
            continue;
        }
        if (candidate.shadowStrength <= 0.0f) {
            selection.statusByEntity[candidate.entityId] =
                ShadowLightStatus::StrengthZero;
            continue;
        }
        switch (candidate.type) {
        case LightType::Directional:
            if (!selection.hasDirectional ||
                candidate.entityId < selection.directionalEntityId) {
                if (selection.hasDirectional) {
                    selection.statusByEntity[selection.directionalEntityId] =
                        ShadowLightStatus::OverCap;
                    ++selection.droppedCount;
                }
                selection.hasDirectional = true;
                selection.directionalEntityId = candidate.entityId;
                selection.statusByEntity[candidate.entityId] = ShadowLightStatus::Active;
            } else {
                selection.statusByEntity[candidate.entityId] =
                    ShadowLightStatus::OverCap;
                ++selection.droppedCount;
            }
            break;
        case LightType::Spot:
            spots.push_back(&candidate);
            break;
        case LightType::Point:
            points.push_back(&candidate);
            break;
        }
    }
    const auto selectLocal = [&selection](std::vector<const ShadowCandidate*>& list,
                                          std::uint32_t cap,
                                          std::map<std::uint32_t, std::uint32_t>& out) {
        std::sort(list.begin(), list.end(),
                  [](const ShadowCandidate* a, const ShadowCandidate* b) {
                      if (a->importance != b->importance) {
                          return a->importance > b->importance;
                      }
                      return a->entityId < b->entityId;
                  });
        for (std::uint32_t i = 0; i < list.size(); ++i) {
            if (i < cap) {
                out[list[i]->entityId] = i;
                selection.statusByEntity[list[i]->entityId] = ShadowLightStatus::Active;
            } else {
                selection.statusByEntity[list[i]->entityId] =
                    ShadowLightStatus::OverCap;
                ++selection.droppedCount;
            }
        }
    };
    selectLocal(spots, kMaxSpotShadows, selection.spotIndexByEntity);
    selectLocal(points, kMaxPointShadows, selection.pointIndexByEntity);
    return selection;
}

// 影の状態をInspectorへ出す理由文（Active / Disabled は空文字）。
inline const char* ShadowStatusMessage(ShadowLightStatus status, LightType type) {
    switch (status) {
    case ShadowLightStatus::StrengthZero:
        return "Shadow Strengthが0のため影は描かれません。";
    case ShadowLightStatus::OverCap:
        if (type == LightType::Directional) {
            return "方向性ライトの影は1灯だけ描かれます（最小IDのライトが優先）。";
        }
        if (type == LightType::Spot) {
            return "スポットライトの影の上限（4灯）を超えているため描かれません。";
        }
        return "ポイントライトの影の上限（4灯）を超えているため描かれません。";
    case ShadowLightStatus::ResourceFailed:
        return "影テクスチャの作成に失敗したため影は描かれません。";
    case ShadowLightStatus::Disabled:
    case ShadowLightStatus::Active:
        return "";
    }
    return "";
}

// スポット影カメラの計算結果。
struct SpotShadowCamera {
    Core::Mat4 view = Core::Mat4Identity();
    Core::Mat4 projection = Core::Mat4Identity();
    Core::Mat4 viewProjection = Core::Mat4Identity();
    Core::Vec3 position{};
    Core::Vec3 direction{0.0f, 0.0f, 1.0f}; // 光の進行方向
    float nearZ = 0.1f;
    float farZ = 10.0f;
    float texelWorldSize = 0.0f; // 遠平面での1テクセルのワールド長（法線バイアス用）
    std::uint32_t mapSize = 1024;
};

// スポットライトの影カメラ（透視投影）を作る。
inline SpotShadowCamera ComputeSpotShadowCamera(Core::Vec3 position, Core::Vec3 direction,
                                                float outerAngleDegrees, float range,
                                                std::uint32_t mapSize) {
    SpotShadowCamera camera;
    camera.position = position;
    Core::Vec3 dir = direction.Normalized();
    if (dir.Length() <= 0.0f) {
        dir = {0.0f, 0.0f, 1.0f};
    }
    camera.direction = dir;
    const float outerDeg = std::clamp(FiniteOr(outerAngleDegrees, 40.0f), 1.0f, 89.0f);
    const float farZ = std::clamp(FiniteOr(range, 10.0f), 0.2f, 1000.0f);
    camera.farZ = farZ;
    camera.nearZ = std::clamp(farZ * 0.01f, 0.05f, 1.0f);
    if (camera.nearZ >= camera.farZ) {
        camera.nearZ = camera.farZ * 0.5f;
    }
    camera.mapSize = std::max(mapSize, 1u);
    const Core::Vec3 upCandidate = std::abs(dir.y) > 0.95f ? Core::Vec3{1.0f, 0.0f, 0.0f}
                                                           : Core::Vec3{0.0f, 1.0f, 0.0f};
    camera.view = Core::Mat4LookAtLH(position, position + dir, upCandidate);
    const float fovY = outerDeg * 2.0f * 3.14159265f / 180.0f;
    camera.projection = Core::Mat4PerspectiveFovLH(fovY, 1.0f, camera.nearZ, camera.farZ);
    camera.viewProjection = Core::Mat4Multiply(camera.view, camera.projection);
    camera.texelWorldSize =
        2.0f * camera.farZ * std::tan(outerDeg * 3.14159265f / 180.0f) /
        static_cast<float>(camera.mapSize);
    return camera;
}

// ポイントライト影のキューブ面（0..5 = +X,-X,+Y,-Y,+Z,-Z）の向きと上方向。
// DirectXのキューブマップの面割り当てと一致させる。
inline Core::Vec3 PointShadowFaceDirection(std::uint32_t face) {
    switch (face % 6) {
    case 0: return {1.0f, 0.0f, 0.0f};
    case 1: return {-1.0f, 0.0f, 0.0f};
    case 2: return {0.0f, 1.0f, 0.0f};
    case 3: return {0.0f, -1.0f, 0.0f};
    case 4: return {0.0f, 0.0f, 1.0f};
    default: return {0.0f, 0.0f, -1.0f};
    }
}

inline Core::Vec3 PointShadowFaceUp(std::uint32_t face) {
    switch (face % 6) {
    case 2: return {0.0f, 0.0f, -1.0f};
    case 3: return {0.0f, 0.0f, 1.0f};
    default: return {0.0f, 1.0f, 0.0f};
    }
}

// ポイントライト影の1面分のカメラを作る（90度の透視投影）。
// 深度は距離÷rangeの線形値で書くため、投影の深度精度は使わない。
inline SpotShadowCamera ComputePointShadowFaceCamera(Core::Vec3 position,
                                                     std::uint32_t face, float range,
                                                     std::uint32_t mapSize) {
    SpotShadowCamera camera;
    camera.position = position;
    camera.direction = PointShadowFaceDirection(face);
    const float farZ = std::clamp(FiniteOr(range, 10.0f), 0.2f, 1000.0f);
    camera.farZ = farZ;
    camera.nearZ = std::clamp(farZ * 0.01f, 0.05f, 1.0f);
    if (camera.nearZ >= camera.farZ) {
        camera.nearZ = camera.farZ * 0.5f;
    }
    camera.mapSize = std::max(mapSize, 1u);
    camera.view = Core::Mat4LookAtLH(position, position + camera.direction,
                                     PointShadowFaceUp(face));
    camera.projection = Core::Mat4PerspectiveFovLH(3.14159265f * 0.5f, 1.0f,
                                                   camera.nearZ, camera.farZ);
    camera.viewProjection = Core::Mat4Multiply(camera.view, camera.projection);
    camera.texelWorldSize = 2.0f * camera.farZ / static_cast<float>(camera.mapSize);
    return camera;
}

// ポイントライト影の参照深度（距離÷range）。深度パスで書く値と同じ式。
inline float PointShadowReferenceDepth(float distance, float range) {
    return std::clamp(distance / std::max(range, 1e-4f), 0.0f, 1.0f);
}

} // namespace MuDX::Engine
