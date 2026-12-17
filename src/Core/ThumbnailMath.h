#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Math.h"

namespace MuDX::Core {

// サムネイル表示・生成で使う、描画APIに依存しない計算。
// 画像の縮小寸法、表示枠へのフィット、グリッド列数、
// モデルを画角に収めるカメラ計算をここに集約する。

struct ThumbnailSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 元画像の縦横比を保ち、長辺が maxDimension 以下になる寸法を求める。
// 既に収まっている場合は元の寸法を返す（拡大はしない）。
inline ThumbnailSize ComputeThumbnailDimensions(std::uint32_t sourceWidth,
                                                std::uint32_t sourceHeight,
                                                std::uint32_t maxDimension) {
    if (sourceWidth == 0 || sourceHeight == 0 || maxDimension == 0) {
        return {};
    }
    const std::uint32_t longest = std::max(sourceWidth, sourceHeight);
    if (longest <= maxDimension) {
        return {sourceWidth, sourceHeight};
    }
    const double scale = static_cast<double>(maxDimension) / static_cast<double>(longest);
    const auto scaled = [scale](std::uint32_t value) {
        const double result = std::round(static_cast<double>(value) * scale);
        return static_cast<std::uint32_t>(std::max(1.0, result));
    };
    return {scaled(sourceWidth), scaled(sourceHeight)};
}

struct ThumbnailFitRect {
    float width = 0.0f;
    float height = 0.0f;
    float offsetX = 0.0f; // 枠の左上からのずれ（中央配置）
    float offsetY = 0.0f;
};

// 画像を表示枠へ縦横比を保って収める矩形（中央配置）を求める。
inline ThumbnailFitRect FitThumbnailRect(float sourceWidth, float sourceHeight, float boxWidth,
                                         float boxHeight) {
    ThumbnailFitRect result;
    if (sourceWidth <= 0.0f || sourceHeight <= 0.0f || boxWidth <= 0.0f || boxHeight <= 0.0f) {
        return result;
    }
    const float scale = std::min(boxWidth / sourceWidth, boxHeight / sourceHeight);
    result.width = sourceWidth * scale;
    result.height = sourceHeight * scale;
    result.offsetX = (boxWidth - result.width) * 0.5f;
    result.offsetY = (boxHeight - result.height) * 0.5f;
    return result;
}

// グリッド表示で1行に並べられるタイル数を求める（最低1列）。
inline int ComputeThumbnailGridColumns(float availableWidth, float tileWidth, float spacing) {
    if (availableWidth <= 0.0f || tileWidth <= 0.0f) {
        return 1;
    }
    const float step = tileWidth + std::max(0.0f, spacing);
    const int columns = static_cast<int>((availableWidth + std::max(0.0f, spacing)) / step);
    return std::max(1, columns);
}

// モデルのバウンディング球（モデル空間）。
struct ModelBounds {
    Vec3 center{};
    float radius = 0.5f;
    bool valid = false;
};

// 頂点位置一覧からバウンディング球を求める。
// 中心はAABBの中心、半径は中心から最も遠い頂点までの距離。
inline ModelBounds ComputeModelBounds(const std::vector<Vec3>& positions) {
    ModelBounds result;
    if (positions.empty()) {
        return result;
    }
    Vec3 minPosition = positions.front();
    Vec3 maxPosition = positions.front();
    for (const Vec3& position : positions) {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            continue;
        }
        minPosition.x = std::min(minPosition.x, position.x);
        minPosition.y = std::min(minPosition.y, position.y);
        minPosition.z = std::min(minPosition.z, position.z);
        maxPosition.x = std::max(maxPosition.x, position.x);
        maxPosition.y = std::max(maxPosition.y, position.y);
        maxPosition.z = std::max(maxPosition.z, position.z);
    }
    result.center = {(minPosition.x + maxPosition.x) * 0.5f,
                     (minPosition.y + maxPosition.y) * 0.5f,
                     (minPosition.z + maxPosition.z) * 0.5f};
    float radius = 0.0f;
    for (const Vec3& position : positions) {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            continue;
        }
        radius = std::max(radius, (position - result.center).Length());
    }
    result.radius = radius > 0.0f ? radius : 0.5f;
    result.valid = true;
    return result;
}

// モデルサムネイル用の固定カメラ。
struct ModelThumbnailCamera {
    Vec3 eye{};
    Vec3 target{};
    Vec3 up{0.0f, 1.0f, 0.0f};
    float distance = 1.0f;
    float nearZ = 0.01f;
    float farZ = 100.0f;
    float fovY = 0.61f; // 約35度
};

// バウンディング球全体が画角に収まるカメラ位置を求める。
// カメラはモデルの正面やや右上から見る固定方向に置く。
// margin は球の見かけの大きさに対する余白（1より大きいほど小さく写る）。
inline ModelThumbnailCamera ComputeModelThumbnailCamera(const ModelBounds& bounds, float aspect,
                                                        float fovY = 0.61f, float margin = 1.12f) {
    ModelThumbnailCamera result;
    result.target = bounds.center;
    result.fovY = fovY > 0.01f ? fovY : 0.61f;
    const float safeAspect = aspect > 0.01f ? aspect : 1.0f;
    const float safeMargin = margin > 1.0f ? margin : 1.0f;
    const float radius = bounds.radius > 0.0f ? bounds.radius : 0.5f;

    const float verticalHalf = result.fovY * 0.5f;
    const float horizontalHalf = std::atan(std::tan(verticalHalf) * safeAspect);
    const float limitingHalf = std::min(verticalHalf, horizontalHalf);
    result.distance = radius * safeMargin / std::sin(limitingHalf);

    const Vec3 direction = Vec3{0.65f, 0.45f, -1.0f}.Normalized();
    result.eye = result.target + direction * result.distance;
    result.up = {0.0f, 1.0f, 0.0f};
    result.nearZ = std::max(0.01f, (result.distance - radius) * 0.5f);
    result.farZ = result.distance + radius * 2.5f;
    if (result.farZ <= result.nearZ) {
        result.farZ = result.nearZ + radius * 2.0f + 1.0f;
    }
    return result;
}

} // namespace MuDX::Core
