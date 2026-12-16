#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../Core/Math.h"

namespace MuDX::Engine {

// シャドウマップ用カメラの計算結果。
// カメラ位置を中心とする球を平行投影で囲み、影カメラの平行移動を
// テクセル単位へ丸めることで、カメラ移動時の影のちらつきを抑える。
struct ShadowCamera {
    Core::Mat4 view = Core::Mat4Identity();
    Core::Mat4 projection = Core::Mat4Identity();
    Core::Mat4 viewProjection = Core::Mat4Identity();
    Core::Vec3 eye{};
    Core::Vec3 right{1.0f, 0.0f, 0.0f};
    Core::Vec3 up{0.0f, 1.0f, 0.0f};
    Core::Vec3 forward{0.0f, -1.0f, 0.0f}; // 光の進行方向
    Core::Vec2 snappedCenter{};            // スナップ後の中心（ライト空間XY）
    float radius = 40.0f;                  // 影を描く球の半径（ワールド単位）
    float texelWorldSize = 0.0f;           // 1テクセルのワールド長
    float nearZ = 0.1f;
    float farZ = 160.0f;
    std::uint32_t mapSize = 2048;
};

// シャドウマップ解像度を対応サイズへ丸める。
inline std::uint32_t NormalizeShadowMapSize(int requestedSize) {
    if (requestedSize <= 1024) {
        return 1024;
    }
    if (requestedSize <= 2048) {
        return 2048;
    }
    return 4096;
}

// 中心位置と「光源への方向」からシャドウカメラを作る。
// 深度範囲は中心球の前後にも余裕を持たせ、球の外側（光源側）にある
// 遮蔽物が球内へ落とす影も拾えるようにする。
inline ShadowCamera ComputeShadowCamera(Core::Vec3 center, Core::Vec3 directionToLight,
                                        float radius, std::uint32_t mapSize) {
    ShadowCamera camera;
    camera.radius = std::clamp(std::isfinite(radius) ? radius : 40.0f, 1.0f, 500.0f);
    camera.mapSize = NormalizeShadowMapSize(static_cast<int>(mapSize));
    camera.texelWorldSize = camera.radius * 2.0f / static_cast<float>(camera.mapSize);

    Core::Vec3 toLight = directionToLight.Normalized();
    if (toLight.Length() <= 0.0f) {
        toLight = {0.4f, 0.8f, -0.3f};
        toLight = toLight.Normalized();
    }
    camera.forward = toLight * -1.0f;
    const Core::Vec3 upCandidate = std::abs(camera.forward.y) > 0.95f
                                       ? Core::Vec3{1.0f, 0.0f, 0.0f}
                                       : Core::Vec3{0.0f, 1.0f, 0.0f};
    camera.right = Core::Vec3Cross(upCandidate, camera.forward).Normalized();
    camera.up = Core::Vec3Cross(camera.forward, camera.right).Normalized();

    // 中心をライト空間の原点基準座標へ変換し、XYをテクセル境界へ丸める。
    // カメラ位置がテクセル未満しか動かなければ丸めた中心は変わらず、
    // 影の投影位置が安定する（ちらつき防止）。
    const float centerLightX = Core::Vec3Dot(camera.right, center);
    const float centerLightY = Core::Vec3Dot(camera.up, center);
    const float centerLightZ = Core::Vec3Dot(camera.forward, center);
    camera.snappedCenter = {
        std::floor(centerLightX / camera.texelWorldSize) * camera.texelWorldSize,
        std::floor(centerLightY / camera.texelWorldSize) * camera.texelWorldSize};
    const Core::Vec3 snappedCenterWorld = camera.right * camera.snappedCenter.x +
                                          camera.up * camera.snappedCenter.y +
                                          camera.forward * centerLightZ;

    const float eyeDistance = camera.radius * 2.0f;
    camera.eye = snappedCenterWorld - camera.forward * eyeDistance;
    camera.view = Core::Mat4LookAtLH(camera.eye, snappedCenterWorld, upCandidate);

    camera.nearZ = 0.1f;
    camera.farZ = camera.radius * 4.0f;
    camera.projection = Core::Mat4OrthographicLH(camera.radius * 2.0f, camera.radius * 2.0f,
                                                 camera.nearZ, camera.farZ);
    camera.viewProjection = Core::Mat4Multiply(camera.view, camera.projection);
    return camera;
}

// ワールド座標をシャドウマップUVと深度へ変換する。
// 戻り値は (u, v, depth)。変換できない場合は (-1, -1, -1)。
inline Core::Vec3 WorldToShadowUv(Core::Vec3 worldPosition, const Core::Mat4& viewProjection) {
    const float clipX = worldPosition.x * viewProjection.m[0][0] +
                        worldPosition.y * viewProjection.m[1][0] +
                        worldPosition.z * viewProjection.m[2][0] + viewProjection.m[3][0];
    const float clipY = worldPosition.x * viewProjection.m[0][1] +
                        worldPosition.y * viewProjection.m[1][1] +
                        worldPosition.z * viewProjection.m[2][1] + viewProjection.m[3][1];
    const float clipZ = worldPosition.x * viewProjection.m[0][2] +
                        worldPosition.y * viewProjection.m[1][2] +
                        worldPosition.z * viewProjection.m[2][2] + viewProjection.m[3][2];
    const float clipW = worldPosition.x * viewProjection.m[0][3] +
                        worldPosition.y * viewProjection.m[1][3] +
                        worldPosition.z * viewProjection.m[2][3] + viewProjection.m[3][3];
    if (!std::isfinite(clipX) || !std::isfinite(clipY) || !std::isfinite(clipZ) ||
        !std::isfinite(clipW) || clipW <= 0.0f) {
        return {-1.0f, -1.0f, -1.0f};
    }
    const float invW = 1.0f / clipW;
    return {clipX * invW * 0.5f + 0.5f, 0.5f - clipY * invW * 0.5f, clipZ * invW};
}

// シャドウマップの範囲内かどうか。
inline bool IsInsideShadowMap(Core::Vec3 shadowUv) {
    return shadowUv.x >= 0.0f && shadowUv.x <= 1.0f && shadowUv.y >= 0.0f &&
           shadowUv.y <= 1.0f && shadowUv.z >= 0.0f && shadowUv.z <= 1.0f;
}

} // namespace MuDX::Engine
