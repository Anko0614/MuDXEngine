#pragma once

#include <algorithm>
#include <cmath>

#include "IblMath.h"
#include "Scene.h"
#include "SkyMath.h"

namespace MuDX::Engine {

// 距離フォグのCPU側の計算。SceneRendererのHLSL（メッシュ・スプライトの
// フォグ混合）と同じ式を保ち、単体テストとCPUシミュレーションで検証する。
// HLSL側を変更した場合はこちらも合わせること。
//
// 距離はカメラからのユークリッド距離ではなく、カメラ前方への視点深度
// （ビュー空間のZ）を使う。平行投影でも画面位置によらず深度で一様に効き、
// 軸方向ビューでも破綻しないためである。混合はリニア空間で行い、
// HDR経路ではそのまま、非HDR経路では表示変換の前段で混ぜる。

// フォグ距離の上限（極端な値で係数計算が壊れないようにする）。
inline constexpr float kFogMaxDistance = 10000.0f;
// 指数方式の密度の上限（1.0では数メートルでほぼ完全にフォグ色になる）。
inline constexpr float kFogMaxDensity = 1.0f;
// 線形方式の開始・終了距離の最小の幅（ゼロ除算を避ける）。
inline constexpr float kFogMinRange = 0.01f;

// フォグ設定を有限な範囲へ丸める（手編集JSONやInspectorの直接入力で
// 壊れた値を持ち込まないため）。開始距離が終了距離以上の場合は入れ替え、
// それでも幅が無い場合は終了距離をわずかに広げる。
inline void ClampFogSettings(FogSettings& settings) {
    const FogSettings defaults;
    if (settings.mode != FogMode::Linear && settings.mode != FogMode::Exponential) {
        settings.mode = FogMode::Linear;
    }
    settings.startDistance =
        SkyClampFinite(settings.startDistance, 0.0f, kFogMaxDistance, defaults.startDistance);
    settings.endDistance =
        SkyClampFinite(settings.endDistance, 0.0f, kFogMaxDistance, defaults.endDistance);
    if (settings.endDistance < settings.startDistance) {
        std::swap(settings.startDistance, settings.endDistance);
    }
    if (settings.endDistance - settings.startDistance < kFogMinRange) {
        settings.endDistance = settings.startDistance + kFogMinRange;
        if (settings.endDistance > kFogMaxDistance) {
            settings.endDistance = kFogMaxDistance;
            // floatの丸めで幅が最小幅を下回らないよう少し余分に広げる。
            settings.startDistance = kFogMaxDistance - kFogMinRange * 5.0f;
        }
    }
    settings.density = SkyClampFinite(settings.density, 0.0f, kFogMaxDensity, defaults.density);
    settings.color.r = SkyClampFinite(settings.color.r, 0.0f, 1.0f, defaults.color.r);
    settings.color.g = SkyClampFinite(settings.color.g, 0.0f, 1.0f, defaults.color.g);
    settings.color.b = SkyClampFinite(settings.color.b, 0.0f, 1.0f, defaults.color.b);
    settings.color.a = 1.0f; // フォグ色のアルファは使わない
}

// フォグが実際に効く設定か（無効時・密度0の指数方式では従来表示になる）。
inline bool IsFogActive(const FogSettings& settings) {
    FogSettings clamped = settings;
    ClampFogSettings(clamped);
    if (!clamped.enabled) {
        return false;
    }
    return clamped.mode == FogMode::Linear || clamped.density > 0.0f;
}

// 視点深度からフォグ係数（0: フォグなし、1: 完全にフォグ色）を求める。
// 線形方式は開始距離で0・終了距離で1、指数方式は 1-exp(-密度×深度)。
// 無効時・深度0以下・非有限の深度では0を返す。
inline float ComputeFogFactor(const FogSettings& settings, float viewDepth) {
    FogSettings clamped = settings;
    ClampFogSettings(clamped);
    if (!clamped.enabled || !std::isfinite(viewDepth) || viewDepth <= 0.0f) {
        return 0.0f;
    }
    if (clamped.mode == FogMode::Exponential) {
        if (clamped.density <= 0.0f) {
            return 0.0f;
        }
        const float factor = 1.0f - std::exp(-clamped.density * viewDepth);
        return std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 1.0f;
    }
    const float range = clamped.endDistance - clamped.startDistance;
    return std::clamp((viewDepth - clamped.startDistance) / range, 0.0f, 1.0f);
}

// ワールド位置から視点深度（カメラ前方への距離）を求める。
// カメラより後ろの点は0になる。非有限の入力では0を返す。
inline float ComputeFogViewDepth(Core::Vec3 worldPosition, Core::Vec3 cameraPosition,
                                 Core::Vec3 cameraForward) {
    const Core::Vec3 forward = cameraForward.Normalized();
    if (forward.Length() <= 0.0f) {
        return 0.0f;
    }
    const float depth = Core::Vec3Dot(worldPosition - cameraPosition, forward);
    return std::isfinite(depth) ? std::max(depth, 0.0f) : 0.0f;
}

// フォグ色（リニア）を解決する。地平色追随が有効な場合はスカイの地平色を
// 使い、パノラマ画像が読み込み済みの場合は地平線付近（緯度0）の平均色を
// 使う。スカイ無効時は背景のクリア色へ合わせる（遠景が背景へ溶ける）。
// panorama は読み込み済みのパノラマ画像（無ければ nullptr）。
inline Core::Vec3 ResolveFogColorLinear(const FogSettings& settings, const SkySettings& sky,
                                        const Core::Color& clearColor,
                                        const PanoramaPixels* panorama = nullptr) {
    FogSettings clamped = settings;
    ClampFogSettings(clamped);
    if (!clamped.followHorizonColor) {
        const Core::Color linear = SkyColorToLinear(clamped.color);
        return {linear.r, linear.g, linear.b};
    }
    if (sky.enabled) {
        if (panorama != nullptr && panorama->IsValid()) {
            // 地平線（緯度0）を16方向でサンプルして平均する。
            Core::Vec3 sum{};
            constexpr int kSampleCount = 16;
            for (int i = 0; i < kSampleCount; ++i) {
                const float angle =
                    static_cast<float>(i) * 2.0f * kSkyPi / static_cast<float>(kSampleCount);
                const Core::Vec3 direction{std::sin(angle), 0.0f, std::cos(angle)};
                sum = sum + SampleEnvironmentLinear(sky, panorama, direction);
            }
            const float scale = 1.0f / static_cast<float>(kSampleCount);
            return {SkyClampFinite(sum.x * scale, 0.0f, 16.0f, 0.0f),
                    SkyClampFinite(sum.y * scale, 0.0f, 16.0f, 0.0f),
                    SkyClampFinite(sum.z * scale, 0.0f, 16.0f, 0.0f)};
        }
        const Core::Color linear = SkyColorToLinear(sky.horizonColor);
        return {linear.r, linear.g, linear.b};
    }
    const Core::Color linear = SkyColorToLinear(clearColor);
    return {linear.r, linear.g, linear.b};
}

// リニア色へフォグを混ぜる。係数0では元の色をそのまま返す
// （フォグ無効時と完全に同じ結果になる）。
inline Core::Vec3 ApplyFogLinear(Core::Vec3 color, Core::Vec3 fogColorLinear, float factor) {
    const float t = std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 0.0f;
    if (t <= 0.0f) {
        return color;
    }
    const Core::Vec3 fog{SkyClampFinite(fogColorLinear.x, 0.0f, 16.0f, 0.0f),
                         SkyClampFinite(fogColorLinear.y, 0.0f, 16.0f, 0.0f),
                         SkyClampFinite(fogColorLinear.z, 0.0f, 16.0f, 0.0f)};
    return {color.x + (fog.x - color.x) * t, color.y + (fog.y - color.y) * t,
            color.z + (fog.z - color.z) * t};
}

// 設定と視点深度からリニア色へフォグを適用する（シェーダと同じ手順）。
inline Core::Vec3 ApplyFog(const FogSettings& settings, Core::Vec3 color, float viewDepth,
                           Core::Vec3 fogColorLinear) {
    return ApplyFogLinear(color, fogColorLinear, ComputeFogFactor(settings, viewDepth));
}

} // namespace MuDX::Engine
