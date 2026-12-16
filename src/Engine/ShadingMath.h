#pragma once

#include <algorithm>
#include <cmath>

#include "../Core/Math.h"

namespace MuDX::Engine {

// シェーダのライティング計算と対応するCPU側の数式。
// SceneRendererのHLSL（GGX・色空間変換）と同じ式を保ち、単体テストで検証する。
// HLSL側を変更した場合はこちらも合わせること。

// sRGB（表示用）からリニアへ変換する。
inline float SrgbToLinear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// リニアからsRGB（表示用）へ変換する。
inline float LinearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline Core::Vec3 SrgbToLinearVec3(Core::Vec3 c) {
    return {SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z)};
}

inline Core::Vec3 LinearToSrgbVec3(Core::Vec3 c) {
    return {LinearToSrgb(c.x), LinearToSrgb(c.y), LinearToSrgb(c.z)};
}

// GGX鏡面反射の係数（入射光の強さを掛ける前）。
// normal/lightDir/viewDir は正規化済み、lightDir は光源への方向。
// 戻り値は光源色×強さ×影係数を掛ける前の鏡面反射率。
inline Core::Vec3 GgxSpecular(Core::Vec3 normal, Core::Vec3 lightDir, Core::Vec3 viewDir,
                              float roughness, float metallic, Core::Vec3 albedo) {
    const Core::Vec3 halfVec = (lightDir + viewDir).Normalized();
    const float ndv = std::clamp(Core::Vec3Dot(normal, viewDir), 0.0f, 1.0f);
    const float ndl = std::clamp(Core::Vec3Dot(normal, lightDir), 0.0f, 1.0f);
    const float ndh = std::clamp(Core::Vec3Dot(normal, halfVec), 0.0f, 1.0f);
    const float vdh = std::clamp(Core::Vec3Dot(viewDir, halfVec), 0.0f, 1.0f);
    const float alpha = roughness * roughness;
    const float alpha2 = alpha * alpha;
    const float denom = ndh * ndh * (alpha2 - 1.0f) + 1.0f;
    const float distribution = alpha2 / (3.14159265f * denom * denom + 1e-8f);
    const float k = roughness * roughness * 0.5f;
    const float geometryV = ndv / (ndv * (1.0f - k) + k + 1e-8f);
    const float geometryL = ndl / (ndl * (1.0f - k) + k + 1e-8f);
    const float geometry = geometryV * geometryL;
    const Core::Vec3 f0{0.04f * (1.0f - metallic) + albedo.x * metallic,
                        0.04f * (1.0f - metallic) + albedo.y * metallic,
                        0.04f * (1.0f - metallic) + albedo.z * metallic};
    const float fresnelPow = std::pow(1.0f - vdh, 5.0f);
    const Core::Vec3 fresnel{f0.x + (1.0f - f0.x) * fresnelPow,
                             f0.y + (1.0f - f0.y) * fresnelPow,
                             f0.z + (1.0f - f0.z) * fresnelPow};
    const float scale = distribution * geometry * ndl / (4.0f * ndv * ndl + 1e-4f);
    return {fresnel.x * scale, fresnel.y * scale, fresnel.z * scale};
}

// 法線マップの接空間法線（0〜1へ格納された値）からワールド法線を求める。
// tangent は正規化済み、tangentSign は従法線の向き（±1）。
inline Core::Vec3 ApplyNormalMap(Core::Vec3 normal, Core::Vec3 tangent, float tangentSign,
                                 Core::Vec3 tangentSpaceNormal, float normalScale) {
    const Core::Vec3 n = normal.Normalized();
    const Core::Vec3 t = (tangent - n * Core::Vec3Dot(n, tangent)).Normalized();
    const Core::Vec3 bitangent = Core::Vec3Cross(n, t) * tangentSign;
    Core::Vec3 ts{tangentSpaceNormal.x * 2.0f - 1.0f, tangentSpaceNormal.y * 2.0f - 1.0f,
                  tangentSpaceNormal.z * 2.0f - 1.0f};
    ts.x *= normalScale;
    ts.y *= normalScale;
    return (t * ts.x + bitangent * ts.y + n * ts.z).Normalized();
}

} // namespace MuDX::Engine
