#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "BcCodec.h"

namespace MuDX::Engine {

// テクスチャのGPU形式（インポート処理の結果として決まる）。
enum class TextureFormatKind {
    Rgba8, // 非圧縮RGBA8（従来形式）
    Bc1,
    Bc3,
    Bc4,
    Bc5,
    Bc7,
};

// インポート設定で選ぶ圧縮方式。
enum class TextureCompression {
    Auto, // 用途から自動選択（既定）
    None, // 圧縮なし（従来と完全一致）
    Bc7,
    Bc3,
    Bc1,
    Bc5, // 法線用（RG）
    Bc4, // 単チャンネル用（R）
};

// テクスチャの用途（Auto時の形式選択と色空間の既定に使う）。
enum class TextureUsage {
    Color,  // ベースカラー・発光（sRGB）
    Sprite, // スプライト・UI・パーティクル（従来どおり非圧縮が既定）
    Normal, // 法線マップ（リニア、BC5）
    Data,   // 粗さ・金属度・AO等のデータ（リニア、ORM安全のためBC7）
};

// 処理済みテクスチャ（GPUへ送る直前の形）。
struct ProcessedTexture {
    TextureFormatKind format = TextureFormatKind::Rgba8;
    bool srgb = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // ミップレベルごとのデータ（圧縮時はBCブロック列、非圧縮時はRGBA8）。
    std::vector<std::vector<std::uint8_t>> mipData;
    // アルファ情報（レベル0の元ピクセルから集計。半透明・切り抜き判定用）。
    bool hasAlpha = false;
    float midAlphaRatio = 0.0f;

    bool IsValid() const { return width > 0 && height > 0 && !mipData.empty(); }
    std::uint32_t MipLevels() const { return static_cast<std::uint32_t>(mipData.size()); }
    // GPU上の推定バイト数（全ミップ合計）。
    std::uint64_t ByteSize() const {
        std::uint64_t total = 0;
        for (const std::vector<std::uint8_t>& mip : mipData) {
            total += mip.size();
        }
        return total;
    }
};

// ミップレベルの寸法（レベル0は元の寸法）。
inline void MipDimensions(std::uint32_t width, std::uint32_t height, std::uint32_t level,
                          std::uint32_t& outWidth, std::uint32_t& outHeight) {
    outWidth = std::max(1u, width >> level);
    outHeight = std::max(1u, height >> level);
}

// フルミップチェーンのレベル数。
inline std::uint32_t FullMipLevels(std::uint32_t width, std::uint32_t height) {
    std::uint32_t levels = 1;
    while (width > 1 || height > 1) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
        ++levels;
    }
    return levels;
}

// 形式と寸法・ミップ数からGPUバイト数を推定する（Scene Stats用）。
inline std::uint64_t EstimateTextureFormatBytes(TextureFormatKind format,
                                                std::uint32_t width, std::uint32_t height,
                                                std::uint32_t mipLevels) {
    std::uint64_t total = 0;
    for (std::uint32_t level = 0; level < mipLevels; ++level) {
        std::uint32_t mipWidth = 0;
        std::uint32_t mipHeight = 0;
        MipDimensions(width, height, level, mipWidth, mipHeight);
        switch (format) {
        case TextureFormatKind::Rgba8:
            total += static_cast<std::uint64_t>(mipWidth) * mipHeight * 4u;
            break;
        case TextureFormatKind::Bc1:
            total += BcCompressedSize(BcFormat::Bc1, mipWidth, mipHeight);
            break;
        case TextureFormatKind::Bc3:
            total += BcCompressedSize(BcFormat::Bc3, mipWidth, mipHeight);
            break;
        case TextureFormatKind::Bc4:
            total += BcCompressedSize(BcFormat::Bc4, mipWidth, mipHeight);
            break;
        case TextureFormatKind::Bc5:
            total += BcCompressedSize(BcFormat::Bc5, mipWidth, mipHeight);
            break;
        case TextureFormatKind::Bc7:
            total += BcCompressedSize(BcFormat::Bc7, mipWidth, mipHeight);
            break;
        }
    }
    return total;
}

namespace texture_detail {

inline float SrgbToLinear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float LinearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline std::uint8_t ToByte(float v01) {
    return static_cast<std::uint8_t>(
        std::lround(std::clamp(v01, 0.0f, 1.0f) * 255.0f));
}

// 2x2ボックスフィルタで半分に縮小する。
// srgb の場合はリニア化して平均し、法線の場合は方向を再正規化する。
inline std::vector<std::uint8_t> DownsampleHalf(const std::uint8_t* rgba,
                                                std::uint32_t width, std::uint32_t height,
                                                bool srgb, bool isNormal,
                                                std::uint32_t& outWidth,
                                                std::uint32_t& outHeight) {
    outWidth = std::max(1u, width / 2);
    outHeight = std::max(1u, height / 2);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(outWidth) * outHeight * 4);
    for (std::uint32_t y = 0; y < outHeight; ++y) {
        for (std::uint32_t x = 0; x < outWidth; ++x) {
            float sum[4] = {};
            int count = 0;
            for (std::uint32_t dy = 0; dy < 2; ++dy) {
                const std::uint32_t sy = std::min(y * 2 + dy, height - 1);
                for (std::uint32_t dx = 0; dx < 2; ++dx) {
                    const std::uint32_t sx = std::min(x * 2 + dx, width - 1);
                    const std::uint8_t* p =
                        rgba + (static_cast<std::size_t>(sy) * width + sx) * 4;
                    if (isNormal) {
                        // 法線は方向ベクトルとして平均する（0〜1へ戻すのは後段）。
                        sum[0] += p[0] / 255.0f * 2.0f - 1.0f;
                        sum[1] += p[1] / 255.0f * 2.0f - 1.0f;
                        sum[2] += p[2] / 255.0f * 2.0f - 1.0f;
                        sum[3] += p[3] / 255.0f;
                    } else if (srgb) {
                        sum[0] += SrgbToLinear(p[0] / 255.0f);
                        sum[1] += SrgbToLinear(p[1] / 255.0f);
                        sum[2] += SrgbToLinear(p[2] / 255.0f);
                        sum[3] += p[3] / 255.0f;
                    } else {
                        sum[0] += p[0] / 255.0f;
                        sum[1] += p[1] / 255.0f;
                        sum[2] += p[2] / 255.0f;
                        sum[3] += p[3] / 255.0f;
                    }
                    ++count;
                }
            }
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(y) * outWidth + x) * 4;
            if (isNormal) {
                float nx = sum[0] / count;
                float ny = sum[1] / count;
                float nz = sum[2] / count;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    nx /= len;
                    ny /= len;
                    nz /= len;
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                dst[0] = ToByte(nx * 0.5f + 0.5f);
                dst[1] = ToByte(ny * 0.5f + 0.5f);
                dst[2] = ToByte(nz * 0.5f + 0.5f);
                dst[3] = ToByte(sum[3] / count);
            } else if (srgb) {
                dst[0] = ToByte(LinearToSrgb(sum[0] / count));
                dst[1] = ToByte(LinearToSrgb(sum[1] / count));
                dst[2] = ToByte(LinearToSrgb(sum[2] / count));
                dst[3] = ToByte(sum[3] / count);
            } else {
                dst[0] = ToByte(sum[0] / count);
                dst[1] = ToByte(sum[1] / count);
                dst[2] = ToByte(sum[2] / count);
                dst[3] = ToByte(sum[3] / count);
            }
        }
    }
    return out;
}

// バイリニア縮小（最大サイズ制限用。色空間・法線の扱いは DownsampleHalf と同じ）。
inline std::vector<std::uint8_t> ResizeBilinear(const std::uint8_t* rgba,
                                                std::uint32_t width, std::uint32_t height,
                                                std::uint32_t outWidth,
                                                std::uint32_t outHeight, bool srgb,
                                                bool isNormal) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(outWidth) * outHeight * 4);
    const auto sample = [&](float fx, float fy, int channel) {
        const std::uint32_t x0 = std::min(static_cast<std::uint32_t>(fx), width - 1);
        const std::uint32_t y0 = std::min(static_cast<std::uint32_t>(fy), height - 1);
        const std::uint32_t x1 = std::min(x0 + 1, width - 1);
        const std::uint32_t y1 = std::min(y0 + 1, height - 1);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const auto at = [&](std::uint32_t x, std::uint32_t y) {
            const float v =
                rgba[(static_cast<std::size_t>(y) * width + x) * 4 + channel] / 255.0f;
            if (isNormal && channel < 3) {
                return v * 2.0f - 1.0f;
            }
            if (srgb && channel < 3) {
                return SrgbToLinear(v);
            }
            return v;
        };
        const float top = at(x0, y0) * (1.0f - tx) + at(x1, y0) * tx;
        const float bottom = at(x0, y1) * (1.0f - tx) + at(x1, y1) * tx;
        return top * (1.0f - ty) + bottom * ty;
    };
    for (std::uint32_t y = 0; y < outHeight; ++y) {
        const float fy = (y + 0.5f) * static_cast<float>(height) / outHeight - 0.5f;
        for (std::uint32_t x = 0; x < outWidth; ++x) {
            const float fx = (x + 0.5f) * static_cast<float>(width) / outWidth - 0.5f;
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(y) * outWidth + x) * 4;
            if (isNormal) {
                float nx = sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 0);
                float ny = sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 1);
                float nz = sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 2);
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f) {
                    nx /= len;
                    ny /= len;
                    nz /= len;
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                dst[0] = ToByte(nx * 0.5f + 0.5f);
                dst[1] = ToByte(ny * 0.5f + 0.5f);
                dst[2] = ToByte(nz * 0.5f + 0.5f);
                dst[3] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 3));
            } else if (srgb) {
                dst[0] = ToByte(LinearToSrgb(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 0)));
                dst[1] = ToByte(LinearToSrgb(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 1)));
                dst[2] = ToByte(LinearToSrgb(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 2)));
                dst[3] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 3));
            } else {
                dst[0] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 0));
                dst[1] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 1));
                dst[2] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 2));
                dst[3] = ToByte(sample(std::max(fx, 0.0f), std::max(fy, 0.0f), 3));
            }
        }
    }
    return out;
}

inline void AnalyzeAlpha(const std::uint8_t* rgba, std::uint32_t width,
                         std::uint32_t height, bool& outHasAlpha, float& outMidRatio) {
    outHasAlpha = false;
    outMidRatio = 0.0f;
    if (rgba == nullptr || width == 0 || height == 0) {
        return;
    }
    const std::size_t count = static_cast<std::size_t>(width) * height;
    std::size_t midCount = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t alpha = rgba[i * 4 + 3];
        if (alpha < 250) {
            outHasAlpha = true;
        }
        if (alpha > 5 && alpha < 250) {
            ++midCount;
        }
    }
    outMidRatio = static_cast<float>(midCount) / static_cast<float>(count);
}

} // namespace texture_detail

// テクスチャ処理の条件（インポート設定から解決した最終形）。
struct TextureProcessOptions {
    TextureFormatKind format = TextureFormatKind::Rgba8;
    bool srgb = false;
    bool isNormal = false;       // 法線として扱う（ミップ再正規化）
    bool generateMips = false;
    std::uint32_t maxSize = 0;   // 長辺の上限（0: 無制限）
};

// RGBAピクセルへ縮小・ミップ生成・圧縮を適用する。
// format が Rgba8 かつ generateMips=false かつ maxSize=0 の場合は
// 入力ピクセルをそのまま返す（従来経路と完全一致）。
inline ProcessedTexture ProcessTexturePixels(const std::uint8_t* rgba, std::uint32_t width,
                                             std::uint32_t height,
                                             const TextureProcessOptions& options) {
    ProcessedTexture result;
    if (rgba == nullptr || width == 0 || height == 0) {
        return result;
    }
    result.format = options.format;
    result.srgb = options.srgb;
    texture_detail::AnalyzeAlpha(rgba, width, height, result.hasAlpha, result.midAlphaRatio);

    // 最大サイズへ縮小する（半分ずつ落としてからバイリニアで合わせる）。
    std::vector<std::uint8_t> level0(rgba, rgba + static_cast<std::size_t>(width) * height * 4);
    std::uint32_t currentWidth = width;
    std::uint32_t currentHeight = height;
    if (options.maxSize > 0 &&
        (currentWidth > options.maxSize || currentHeight > options.maxSize)) {
        while (currentWidth / 2 >= 1 && currentHeight / 2 >= 1 &&
               (currentWidth / 2 > options.maxSize || currentHeight / 2 > options.maxSize) &&
               currentWidth > 1 && currentHeight > 1) {
            std::uint32_t nextWidth = 0;
            std::uint32_t nextHeight = 0;
            level0 = texture_detail::DownsampleHalf(level0.data(), currentWidth, currentHeight,
                                                    options.srgb, options.isNormal, nextWidth,
                                                    nextHeight);
            currentWidth = nextWidth;
            currentHeight = nextHeight;
        }
        const std::uint32_t longEdge = std::max(currentWidth, currentHeight);
        if (longEdge > options.maxSize) {
            const float scale = static_cast<float>(options.maxSize) / longEdge;
            const std::uint32_t targetWidth =
                std::max(1u, static_cast<std::uint32_t>(std::lround(currentWidth * scale)));
            const std::uint32_t targetHeight =
                std::max(1u, static_cast<std::uint32_t>(std::lround(currentHeight * scale)));
            level0 = texture_detail::ResizeBilinear(level0.data(), currentWidth, currentHeight,
                                                    targetWidth, targetHeight, options.srgb,
                                                    options.isNormal);
            currentWidth = targetWidth;
            currentHeight = targetHeight;
        }
    }
    result.width = currentWidth;
    result.height = currentHeight;

    // ミップチェーンを作る（レベル0は縮小済みピクセル）。
    std::vector<std::vector<std::uint8_t>> levels;
    levels.push_back(level0);
    if (options.generateMips) {
        std::uint32_t levelWidth = currentWidth;
        std::uint32_t levelHeight = currentHeight;
        while (levelWidth > 1 || levelHeight > 1) {
            std::uint32_t nextWidth = 0;
            std::uint32_t nextHeight = 0;
            std::vector<std::uint8_t> next = texture_detail::DownsampleHalf(
                levels.back().data(), levelWidth, levelHeight, options.srgb,
                options.isNormal, nextWidth, nextHeight);
            levels.push_back(std::move(next));
            levelWidth = nextWidth;
            levelHeight = nextHeight;
        }
    }

    // 形式ごとに符号化する。
    result.mipData.reserve(levels.size());
    std::uint32_t levelWidth = currentWidth;
    std::uint32_t levelHeight = currentHeight;
    for (const std::vector<std::uint8_t>& level : levels) {
        switch (options.format) {
        case TextureFormatKind::Rgba8:
            result.mipData.push_back(level);
            break;
        case TextureFormatKind::Bc1:
            result.mipData.push_back(EncodeBc(BcFormat::Bc1, level.data(), levelWidth,
                                              levelHeight));
            break;
        case TextureFormatKind::Bc3:
            result.mipData.push_back(EncodeBc(BcFormat::Bc3, level.data(), levelWidth,
                                              levelHeight));
            break;
        case TextureFormatKind::Bc4:
            result.mipData.push_back(EncodeBc(BcFormat::Bc4, level.data(), levelWidth,
                                              levelHeight));
            break;
        case TextureFormatKind::Bc5:
            result.mipData.push_back(EncodeBc(BcFormat::Bc5, level.data(), levelWidth,
                                              levelHeight));
            break;
        case TextureFormatKind::Bc7:
            result.mipData.push_back(EncodeBc(BcFormat::Bc7, level.data(), levelWidth,
                                              levelHeight));
            break;
        }
        levelWidth = std::max(1u, levelWidth / 2);
        levelHeight = std::max(1u, levelHeight / 2);
    }
    return result;
}

} // namespace MuDX::Engine
