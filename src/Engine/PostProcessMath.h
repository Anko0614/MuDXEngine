#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "Scene.h"
#include "ShadingMath.h"

namespace MuDX::Engine {

// ポストプロセス（ブルーム＋トーンマッピング）のCPU側の数式。
// SceneRendererのポストプロセス用HLSLと同じ式を保ち、単体テストと
// CPUシミュレーションで検証する。HLSL側を変更した場合はこちらも合わせること。

// ブルーム抽出のソフトニーの幅（しきい値に対する割合）。
// しきい値付近の明るさが急に切り替わらないよう、なだらかに抽出する。
inline constexpr float kBloomSoftKnee = 0.5f;
// ブルームのダウンサンプル段数の上限。
inline constexpr std::size_t kBloomMaxLevels = 5;

// HDR色の1成分を有限な範囲へ寄せる。Infは半精度の最大値へ、NaNと負値は0へ。
// HDRターゲットには半精度の溢れでInfが入り得るため、NaN/Infをそのまま
// 計算へ通すとブルームの縮小で画面全体へ広がってしまう。
inline float SanitizeHdrComponent(float value) {
    if (!(value >= 0.0f)) {
        return 0.0f; // NaNと負値
    }
    return std::min(value, 65504.0f); // Infは半精度の最大有限値へ
}

inline Core::Vec3 SanitizeHdrColor(Core::Vec3 color) {
    return {SanitizeHdrComponent(color.x), SanitizeHdrComponent(color.y),
            SanitizeHdrComponent(color.z)};
}

// ACESフィルミックトーンマッピング（Narkowicz近似）。
// 入力0で0、単調増加し、大きな入力でも1へなだらかに近づく。
// 非有限入力でも有限な結果を返す（Infは1、NaNは0）。
inline float AcesTonemap(float x) {
    if (!std::isfinite(x)) {
        return x > 0.0f ? 1.0f : 0.0f;
    }
    // 大きな入力では分子・分母とも溢れてNaNになるため、先に抑える
    // （この範囲では結果は1へ丸まる）。
    x = std::clamp(x, 0.0f, 1000.0f);
    const float mapped = x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f);
    return std::clamp(mapped, 0.0f, 1.0f);
}

inline Core::Vec3 AcesTonemapVec3(Core::Vec3 c) {
    return {AcesTonemap(c.x), AcesTonemap(c.y), AcesTonemap(c.z)};
}

// 露出とトーンマッピングをリニア色へ適用する（sRGB変換の前段）。
// トーンマッピング無効時は露出だけを掛ける（表示変換側で0〜1に丸められる）。
inline Core::Vec3 ApplyExposureAndTonemap(Core::Vec3 linearColor, float exposure,
                                          bool tonemapping) {
    const Core::Vec3 exposed{linearColor.x * exposure, linearColor.y * exposure,
                             linearColor.z * exposure};
    return tonemapping ? AcesTonemapVec3(exposed) : exposed;
}

// 輝度（Rec.709）。ブルーム抽出の明るさ判定に使う。
inline float Luminance(Core::Vec3 c) {
    return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
}

// ブルーム用に明るい部分だけを抽出する（ソフトニー付き）。
// しきい値以下の暗い部分は0になり、しきい値を超えた分だけが残る。
// 入力の非有限成分は先に寄せる（Inf輝度で寄与率がInf/Inf=NaNになるのを防ぐ）。
inline Core::Vec3 BloomBrightExtract(Core::Vec3 color, float threshold, float softKnee) {
    color = SanitizeHdrColor(color);
    threshold = std::isfinite(threshold) ? std::clamp(threshold, 0.0f, 65504.0f) : 1.0f;
    softKnee = std::isfinite(softKnee) ? std::clamp(softKnee, 0.0f, 1.0f) : kBloomSoftKnee;
    const float luminance = Luminance(color);
    const float knee = threshold * softKnee;
    float soft = std::clamp(luminance - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee + 1e-5f);
    const float contribution =
        std::max(soft, luminance - threshold) / std::max(luminance, 1e-5f);
    return {color.x * contribution, color.y * contribution, color.z * contribution};
}

// ブルーム各段の大きさを求める。先頭は元画像の半分で、段ごとに半分になる。
// 大きさが2未満になる段は作らない（ぼかしが意味を持たないため）。
inline std::vector<std::pair<std::uint32_t, std::uint32_t>> ComputeBloomLevelSizes(
    std::uint32_t width, std::uint32_t height, std::size_t maxLevels = kBloomMaxLevels) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes;
    std::uint32_t levelWidth = width;
    std::uint32_t levelHeight = height;
    for (std::size_t i = 0; i < maxLevels; ++i) {
        levelWidth = std::max(levelWidth / 2, 1u);
        levelHeight = std::max(levelHeight / 2, 1u);
        if (levelWidth < 2 && levelHeight < 2) {
            break;
        }
        sizes.emplace_back(levelWidth, levelHeight);
        if (levelWidth <= 2 && levelHeight <= 2) {
            break;
        }
    }
    return sizes;
}

// ポストプロセス設定を安全な範囲へ丸める。非有限値は既定値へ戻す
// （手編集JSONやスライダー範囲外入力で壊れた値を持ち込まないため）。
inline void ClampPostProcessSettings(PostProcessSettings& settings) {
    const PostProcessSettings defaults;
    const auto clampFinite = [](float value, float fallback, float low, float high) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    settings.exposure = clampFinite(settings.exposure, defaults.exposure, 0.05f, 8.0f);
    settings.bloomThreshold =
        clampFinite(settings.bloomThreshold, defaults.bloomThreshold, 0.0f, 4.0f);
    settings.bloomIntensity =
        clampFinite(settings.bloomIntensity, defaults.bloomIntensity, 0.0f, 3.0f);
}

// ---- CPUシミュレーション用の浮動小数点画像とブルーム処理 ----
// GPU側の多段ダウンサンプル＋アップサンプル合成と同じ手順をCPUで再現し、
// シミュレーション画像と数値検証に使う（実GPUの描画ではない）。

struct FloatImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<Core::Vec3> pixels; // リニア色（行優先）

    FloatImage() = default;
    FloatImage(std::uint32_t imageWidth, std::uint32_t imageHeight)
        : width(imageWidth), height(imageHeight),
          pixels(static_cast<std::size_t>(imageWidth) * imageHeight) {}

    Core::Vec3& At(std::uint32_t x, std::uint32_t y) {
        return pixels[static_cast<std::size_t>(y) * width + x];
    }
    const Core::Vec3& At(std::uint32_t x, std::uint32_t y) const {
        return pixels[static_cast<std::size_t>(y) * width + x];
    }
};

// バイリニアサンプル（UVは0〜1、端はクランプ）。
// GPUのテクスチャサンプリングと同じテクセル中心規約で引く
// （テクセルiの中心はUV (i+0.5)/幅。CPUシミュレーションがGPUと
// 半テクセルずれた位置を引くと、ぼかしの広がり方が実描画と食い違う）。
inline Core::Vec3 SampleBilinear(const FloatImage& image, float u, float v) {
    if (image.width == 0 || image.height == 0) {
        return {};
    }
    const float x = std::clamp(u * static_cast<float>(image.width) - 0.5f, 0.0f,
                               static_cast<float>(image.width - 1));
    const float y = std::clamp(v * static_cast<float>(image.height) - 0.5f, 0.0f,
                               static_cast<float>(image.height - 1));
    const std::uint32_t x0 = static_cast<std::uint32_t>(x);
    const std::uint32_t y0 = static_cast<std::uint32_t>(y);
    const std::uint32_t x1 = std::min(x0 + 1, image.width - 1);
    const std::uint32_t y1 = std::min(y0 + 1, image.height - 1);
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const Core::Vec3 top = image.At(x0, y0) * (1.0f - fx) + image.At(x1, y0) * fx;
    const Core::Vec3 bottom = image.At(x0, y1) * (1.0f - fx) + image.At(x1, y1) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

// 明るい部分を抽出しながら半分の大きさへ縮小する（ブルームの初段）。
inline FloatImage BloomBrightDownsample(const FloatImage& source, std::uint32_t width,
                                        std::uint32_t height, float threshold) {
    FloatImage result(width, height);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            result.At(x, y) =
                BloomBrightExtract(SampleBilinear(source, u, v), threshold, kBloomSoftKnee);
        }
    }
    return result;
}

// 4点平均で半分の大きさへ縮小する（ブルームのダウンサンプル段）。
inline FloatImage BloomDownsample(const FloatImage& source, std::uint32_t width,
                                  std::uint32_t height) {
    FloatImage result(width, height);
    const float texelX = 1.0f / static_cast<float>(std::max(source.width, 1u));
    const float texelY = 1.0f / static_cast<float>(std::max(source.height, 1u));
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            Core::Vec3 sum{};
            sum = sum + SampleBilinear(source, u - texelX * 0.5f, v - texelY * 0.5f);
            sum = sum + SampleBilinear(source, u + texelX * 0.5f, v - texelY * 0.5f);
            sum = sum + SampleBilinear(source, u - texelX * 0.5f, v + texelY * 0.5f);
            sum = sum + SampleBilinear(source, u + texelX * 0.5f, v + texelY * 0.5f);
            result.At(x, y) = sum * 0.25f;
        }
    }
    return result;
}

// テントフィルタ（3x3）で拡大した値を対象へ加算する（ブルームのアップサンプル段）。
inline void BloomUpsampleAdd(FloatImage& target, const FloatImage& source) {
    const float texelX = 1.0f / static_cast<float>(std::max(source.width, 1u));
    const float texelY = 1.0f / static_cast<float>(std::max(source.height, 1u));
    for (std::uint32_t y = 0; y < target.height; ++y) {
        for (std::uint32_t x = 0; x < target.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(target.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(target.height);
            Core::Vec3 sum{};
            for (int offsetY = -1; offsetY <= 1; ++offsetY) {
                for (int offsetX = -1; offsetX <= 1; ++offsetX) {
                    const float weight =
                        static_cast<float>((2 - std::abs(offsetX)) * (2 - std::abs(offsetY)));
                    sum = sum + SampleBilinear(source, u + offsetX * texelX,
                                               v + offsetY * texelY) *
                                    (weight / 16.0f);
                }
            }
            target.At(x, y) = target.At(x, y) + sum;
        }
    }
}

// HDR画像へブルームを合成した結果（ブルーム画像そのもの）を返す。
// GPU側と同じ手順: 明るさ抽出＋縮小 → 段ごとの縮小 → テント拡大で加算。
inline FloatImage ComputeBloomImage(const FloatImage& hdrImage, float threshold) {
    const auto sizes = ComputeBloomLevelSizes(hdrImage.width, hdrImage.height);
    if (sizes.empty()) {
        return FloatImage(hdrImage.width, hdrImage.height);
    }
    std::vector<FloatImage> levels;
    levels.reserve(sizes.size());
    levels.push_back(BloomBrightDownsample(hdrImage, sizes[0].first, sizes[0].second, threshold));
    for (std::size_t i = 1; i < sizes.size(); ++i) {
        levels.push_back(BloomDownsample(levels[i - 1], sizes[i].first, sizes[i].second));
    }
    for (std::size_t i = levels.size() - 1; i > 0; --i) {
        BloomUpsampleAdd(levels[i - 1], levels[i]);
    }
    // 元の大きさへ拡大して返す（合成段で同じUVで引けるようにする）。
    FloatImage result(hdrImage.width, hdrImage.height);
    for (std::uint32_t y = 0; y < result.height; ++y) {
        for (std::uint32_t x = 0; x < result.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(result.width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(result.height);
            result.At(x, y) = SampleBilinear(levels[0], u, v);
        }
    }
    return result;
}

// HDR画像へポストプロセス全体（ブルーム合成＋露出＋トーンマッピング＋
// sRGB変換）を適用し、表示用（0〜1のsRGB値）の画像を返す。
inline FloatImage ApplyPostProcessCpu(const FloatImage& hdrImage,
                                      const PostProcessSettings& settings) {
    FloatImage bloom;
    if (settings.bloomEnabled && settings.bloomIntensity > 0.0f) {
        bloom = ComputeBloomImage(hdrImage, settings.bloomThreshold);
    }
    FloatImage result(hdrImage.width, hdrImage.height);
    for (std::size_t i = 0; i < hdrImage.pixels.size(); ++i) {
        Core::Vec3 color = hdrImage.pixels[i];
        if (!bloom.pixels.empty()) {
            color = color + bloom.pixels[i] * settings.bloomIntensity;
        }
        color = ApplyExposureAndTonemap(color, settings.exposure, settings.tonemapping);
        result.pixels[i] = LinearToSrgbVec3(color);
    }
    return result;
}

} // namespace MuDX::Engine
