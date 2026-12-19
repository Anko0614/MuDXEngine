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
// 非有限値は有限へ寄せる（std::clamp は NaN をそのまま通すため、
// HDR経路のNaNが表示色まで残らないようにする）。
inline float LinearToSrgb(float c) {
    c = std::isfinite(c) ? std::clamp(c, 0.0f, 1.0f) : (c > 0.0f ? 1.0f : 0.0f);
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

// PBRテクスチャのチャンネル規約と、スカラー×テクスチャの合成。
// AOはR成分、粗さはG成分、金属度はB成分を使う（グレースケール単体でも
// ORMパックでも同じ式で働く）。シェーダ側（SceneRendererのHLSL）と同じ式。
// テクスチャ未設定時は白（全成分1）として扱うため、粗さ・金属度は
// スカラーそのまま、AOは1（遮蔽なし）になる。
inline float ComputeRoughnessFactor(float roughnessScalar, float textureG) {
    const float scalar = std::isfinite(roughnessScalar)
                             ? std::clamp(roughnessScalar, 0.0f, 1.0f)
                             : 0.5f;
    const float texel = std::isfinite(textureG) ? std::clamp(textureG, 0.0f, 1.0f) : 1.0f;
    return std::clamp(scalar * texel, 0.05f, 1.0f);
}

inline float ComputeMetallicFactor(float metallicScalar, float textureB) {
    const float scalar =
        std::isfinite(metallicScalar) ? std::clamp(metallicScalar, 0.0f, 1.0f) : 0.0f;
    const float texel = std::isfinite(textureB) ? std::clamp(textureB, 0.0f, 1.0f) : 1.0f;
    return std::clamp(scalar * texel, 0.0f, 1.0f);
}

// AOの効き具合（環境光への乗算係数）。strength は強さ（0: 無効、1: そのまま）。
inline float ComputeAmbientOcclusionFactor(float strength, float textureR) {
    const float clampedStrength =
        std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 1.0f;
    const float texel = std::isfinite(textureR) ? std::clamp(textureR, 0.0f, 1.0f) : 1.0f;
    return 1.0f - clampedStrength * (1.0f - texel);
}

// 発光（emissive）の強さの上限。ブルームで光らせるため1を超える値を許すが、
// 極端な値で画面が白飛びし続けないよう上限を設ける。
inline constexpr float kEmissiveIntensityMax = 16.0f;

// 発光の強さを有効範囲へ丸める（非有限値は0＝発光なし）。
inline float ClampEmissiveIntensity(float intensity) {
    return std::isfinite(intensity) ? std::clamp(intensity, 0.0f, kEmissiveIntensityMax) : 0.0f;
}

// 発光色（表示用sRGB）の成分を有効範囲へ丸める（非有限値は0）。
// 1を超える成分も許す（HDRの発光色として扱う）。
inline float ClampEmissiveColorChannel(float channel) {
    return std::isfinite(channel) ? std::clamp(channel, 0.0f, kEmissiveIntensityMax) : 0.0f;
}

// 発光の寄与（リニア色）を求める。シェーダの発光加算と同じ式。
// emissiveColor は表示用sRGBの発光色、textureLinear は発光テクスチャの
// リニア値（テクスチャ無しは白）。結果はライティング結果へそのまま加算され、
// 直接光や影の影響を受けない。強さ0・色が黒のときはゼロになる。
inline Core::Vec3 ComputeEmissive(Core::Vec3 emissiveColor, float intensity,
                                  Core::Vec3 textureLinear) {
    const Core::Vec3 linear = SrgbToLinearVec3(emissiveColor);
    const float scale = ClampEmissiveIntensity(intensity);
    return {linear.x * scale * textureLinear.x, linear.y * scale * textureLinear.y,
            linear.z * scale * textureLinear.z};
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
