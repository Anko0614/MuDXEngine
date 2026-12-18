#pragma once

#include <algorithm>
#include <cmath>

#include "../Core/Math.h"
#include "Scene.h"

namespace MuDX::Engine {

// スカイボックス（空の背景）の計算。描画（SceneRenderer）と単体テストで
// 共有する。D3Dに依存しないため、シェーダ側の計算をそのまま検証できる。
// シェーダ（SceneRenderer.cpp の kSkyShaderSource）はここと同じ式を使うため、
// 片方を変えたらもう片方も合わせること。
//
// 色の扱いは本体描画と同じ: 設定色（sRGB）をリニアへ変換して混ぜ、
// 最後にsRGBへ戻して出力する。パノラマ画像はsRGBビューで読むため
// サンプル結果が既にリニアであり、同じ出力変換を通す。

inline constexpr float kSkyPi = 3.14159265f;

// sRGB（表示用）の1成分をリニアへ変換する（シェーダの SrgbToLinear と同じ式）。
inline float SkySrgbToLinear(float c) {
    const float lo = c / 12.92f;
    const float hi = std::pow(std::max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
    return c <= 0.04045f ? lo : hi;
}

// リニアの1成分をsRGB（表示用）へ変換する（シェーダの LinearToSrgb と同じ式）。
inline float SkyLinearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    const float lo = c * 12.92f;
    const float hi = 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return c <= 0.0031308f ? lo : hi;
}

// 色のRGBをリニアへ変換する（アルファはそのまま）。
inline Core::Color SkyColorToLinear(const Core::Color& color) {
    return {SkySrgbToLinear(color.r), SkySrgbToLinear(color.g), SkySrgbToLinear(color.b),
            color.a};
}

// 色のRGBをsRGBへ変換する（アルファはそのまま）。
inline Core::Color SkyColorToSrgb(const Core::Color& color) {
    return {SkyLinearToSrgb(color.r), SkyLinearToSrgb(color.g), SkyLinearToSrgb(color.b),
            color.a};
}

inline Core::Color SkyLerpColor(const Core::Color& a, const Core::Color& b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

// 太陽ディスクの被覆率（0〜1）。cosAngle は視線と太陽方向の内積、
// cosRadius はディスク半径の余弦。境界はわずかにぼかす。
inline float SkySunDiscFactor(float cosAngle, float cosRadius) {
    // ぼかし幅は半径が小さいほど狭くする（境界の段差を目立たせない程度）。
    const float soft = std::max((1.0f - cosRadius) * 0.25f, 0.0002f);
    const float t = std::clamp((cosAngle - (cosRadius - soft)) / (2.0f * soft), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t); // smoothstep
}

// 太陽周辺の明るさ（グロー）。内積が正の範囲でなだらかに増える。
inline float SkySunGlowFactor(float cosAngle) {
    const float c = std::max(cosAngle, 0.0f);
    return std::pow(c, 350.0f) * 0.6f + std::pow(c, 8.0f) * 0.12f;
}

// 視線方向から空の色を求める（グラデーション＋太陽、リニア空間）。
// direction は正規化済みであること。sunDirection は太陽への方向（正規化済み）、
// sunColorLinear は太陽の色（リニア、強さ込み）。戻り値はリニア色。
inline Core::Color EvaluateSkyGradientLinear(const SkySettings& sky, Core::Vec3 direction,
                                             Core::Vec3 sunDirection,
                                             const Core::Color& sunColorLinear) {
    const Core::Color zenith = SkyColorToLinear(sky.zenithColor);
    const Core::Color horizon = SkyColorToLinear(sky.horizonColor);
    const Core::Color ground = SkyColorToLinear(sky.groundColor);
    const float exponent = std::clamp(sky.gradientExponent, 0.05f, 8.0f);

    Core::Color color;
    if (direction.y >= 0.0f) {
        // 地平線（y=0）で horizon、天頂（y=1）で zenith。
        const float t = std::pow(std::clamp(direction.y, 0.0f, 1.0f), exponent);
        color = SkyLerpColor(horizon, zenith, t);
    } else {
        // 地平線下は ground へ寄る（真下で ground）。
        const float t = std::pow(std::clamp(-direction.y, 0.0f, 1.0f), exponent);
        color = SkyLerpColor(horizon, ground, t);
    }

    if (sky.sunEnabled) {
        const float cosAngle = Core::Vec3Dot(direction, sunDirection);
        const float cosRadius =
            std::cos(std::clamp(sky.sunSizeDegrees, 0.1f, 30.0f) * kSkyPi / 180.0f);
        const float disc = SkySunDiscFactor(cosAngle, cosRadius);
        const float glow = SkySunGlowFactor(cosAngle);
        const float sunAmount = disc + glow * (1.0f - disc);
        color.r += sunColorLinear.r * sunAmount;
        color.g += sunColorLinear.g * sunAmount;
        color.b += sunColorLinear.b * sunAmount;
    }
    color.a = 1.0f;
    return color;
}

// 視線方向から空の色を求める（sRGB出力。描画結果と同じ値になる）。
inline Core::Color EvaluateSkyGradient(const SkySettings& sky, Core::Vec3 direction,
                                       Core::Vec3 sunDirection,
                                       const Core::Color& sunColorLinear) {
    return SkyColorToSrgb(EvaluateSkyGradientLinear(sky, direction, sunDirection,
                                                    sunColorLinear));
}

// パノラマ画像（正距円筒図法）のUVを求める。direction は正規化済みであること。
// u は経度（+Z方向が0.5、+X方向が0.75）、v は緯度（天頂0、地平線0.5、真下1）。
// 経度の継ぎ目（-Z方向）では u が 0/1 を跨ぐため、サンプラーは繰り返し
// （Wrap）で読むこと。
inline Core::Vec2 SkyPanoramaUv(Core::Vec3 direction) {
    const float u = 0.5f + std::atan2(direction.x, direction.z) / (2.0f * kSkyPi);
    const float v =
        0.5f - std::asin(std::clamp(direction.y, -1.0f, 1.0f)) / kSkyPi;
    return {u, v};
}

// 画面上の位置（NDC、x/y は -1〜1）から視線のワールド方向を求める。
// inverseViewProjection はビュー×投影の逆行列。NDCの奥（z=1）と手前（z=0）
// の2点を逆変換し、その差を方向とするため、透視投影でも平行投影でも
// 正しい方向になる（平行投影では画面全体で同じ方向になる）。
// シェーダの頂点側と同じ計算であり、描画結果の検証に使う。
inline Core::Vec3 SkyDirectionFromNdc(float ndcX, float ndcY,
                                      const Core::Mat4& inverseViewProjection) {
    const auto unproject = [&inverseViewProjection, ndcX, ndcY](float z) {
        const float x = ndcX * inverseViewProjection.m[0][0] +
                        ndcY * inverseViewProjection.m[1][0] +
                        z * inverseViewProjection.m[2][0] +
                        inverseViewProjection.m[3][0];
        const float y = ndcX * inverseViewProjection.m[0][1] +
                        ndcY * inverseViewProjection.m[1][1] +
                        z * inverseViewProjection.m[2][1] +
                        inverseViewProjection.m[3][1];
        const float zz = ndcX * inverseViewProjection.m[0][2] +
                         ndcY * inverseViewProjection.m[1][2] +
                         z * inverseViewProjection.m[2][2] +
                         inverseViewProjection.m[3][2];
        const float w = ndcX * inverseViewProjection.m[0][3] +
                        ndcY * inverseViewProjection.m[1][3] +
                        z * inverseViewProjection.m[2][3] +
                        inverseViewProjection.m[3][3];
        const float invW = w != 0.0f ? 1.0f / w : 0.0f;
        return Core::Vec3{x * invW, y * invW, zz * invW};
    };
    const Core::Vec3 farPoint = unproject(1.0f);
    const Core::Vec3 nearPoint = unproject(0.0f);
    const Core::Vec3 direction = (farPoint - nearPoint).Normalized();
    // 逆行列が壊れている場合は前方を返し、描画全体を壊さない。
    return direction.Length() > 0.0f ? direction : Core::Vec3{0.0f, 0.0f, 1.0f};
}

} // namespace MuDX::Engine
