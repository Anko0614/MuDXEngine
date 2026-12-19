#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace MuDX::Engine {

// BC（Block Compression）テクスチャ圧縮のコーデック（CPUのみ、D3D非依存）。
// DXGI_FORMAT_BC1/BC3/BC4/BC5/BC7 のブロック形式でエンコード・デコードする。
// BC7はモード6（1サブセット、7ビット端点＋Pビット、4ビットインデックス）のみ
// エンコードする。デコードも自前エンコードの往復確認用にモード6のみ対応する
// （GPU側は全モードをデコードできるが、本エンジンが生成するのはモード6だけ）。
//
// ピクセルはRGBA8（R,G,B,Aの順）で受け渡す。画像の幅・高さが4の倍数でない
// 場合は端を複製して4x4ブロックへ詰める（DXGIのBC形式の扱いと同じ）。

enum class BcFormat {
    Bc1, // RGB 4bpp（1ビットアルファ）
    Bc3, // RGBA 8bpp（BC1色＋BC4アルファ）
    Bc4, // R 4bpp
    Bc5, // RG 8bpp（BC4×2）
    Bc7, // RGBA 8bpp（モード6）
};

// 1ブロック（4x4ピクセル）あたりのバイト数。
inline std::uint32_t BcBlockBytes(BcFormat format) {
    switch (format) {
    case BcFormat::Bc1:
    case BcFormat::Bc4:
        return 8;
    case BcFormat::Bc3:
    case BcFormat::Bc5:
    case BcFormat::Bc7:
        return 16;
    }
    return 16;
}

// 圧縮後データのバイト数（幅・高さはミップレベル単体の寸法）。
inline std::size_t BcCompressedSize(BcFormat format, std::uint32_t width,
                                    std::uint32_t height) {
    const std::uint32_t blocksX = std::max(1u, (width + 3) / 4);
    const std::uint32_t blocksY = std::max(1u, (height + 3) / 4);
    return static_cast<std::size_t>(blocksX) * blocksY * BcBlockBytes(format);
}

namespace bc_detail {

struct Rgba {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
};

inline float Clamp255(float v) { return std::clamp(v, 0.0f, 255.0f); }

inline std::uint8_t RoundByte(float v) {
    return static_cast<std::uint8_t>(std::lround(Clamp255(v)));
}

// 4x4ブロックのピクセルを取り出す（範囲外は端を複製する）。
inline std::array<Rgba, 16> GatherBlock(const std::uint8_t* rgba, std::uint32_t width,
                                        std::uint32_t height, std::uint32_t blockX,
                                        std::uint32_t blockY) {
    std::array<Rgba, 16> block{};
    for (std::uint32_t y = 0; y < 4; ++y) {
        const std::uint32_t py = std::min(blockY * 4 + y, height - 1);
        for (std::uint32_t x = 0; x < 4; ++x) {
            const std::uint32_t px = std::min(blockX * 4 + x, width - 1);
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(py) * width + px) * 4;
            block[y * 4 + x] = {static_cast<float>(p[0]), static_cast<float>(p[1]),
                                static_cast<float>(p[2]), static_cast<float>(p[3])};
        }
    }
    return block;
}

inline void ScatterBlock(std::uint8_t* rgba, std::uint32_t width, std::uint32_t height,
                         std::uint32_t blockX, std::uint32_t blockY,
                         const std::array<Rgba, 16>& block) {
    for (std::uint32_t y = 0; y < 4; ++y) {
        const std::uint32_t py = blockY * 4 + y;
        if (py >= height) {
            break;
        }
        for (std::uint32_t x = 0; x < 4; ++x) {
            const std::uint32_t px = blockX * 4 + x;
            if (px >= width) {
                break;
            }
            std::uint8_t* p = rgba + (static_cast<std::size_t>(py) * width + px) * 4;
            const Rgba& c = block[y * 4 + x];
            p[0] = RoundByte(c.r);
            p[1] = RoundByte(c.g);
            p[2] = RoundByte(c.b);
            p[3] = RoundByte(c.a);
        }
    }
}

// ---- BC4（単チャンネル）----

// BC4の8値補間表（端点から8値を生成する）。
inline std::array<float, 8> Bc4Palette(float e0, float e1) {
    std::array<float, 8> palette{};
    palette[0] = e0;
    palette[1] = e1;
    if (e0 > e1) {
        for (int i = 1; i <= 6; ++i) {
            palette[1 + i] = (e0 * (7 - i) + e1 * i) / 7.0f;
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            palette[1 + i] = (e0 * (5 - i) + e1 * i) / 5.0f;
        }
        palette[6] = 0.0f;
        palette[7] = 255.0f;
    }
    return palette;
}

// BC4ブロック（8バイト）へエンコードする。values は16個の0〜255値。
inline void EncodeBc4Block(const std::array<float, 16>& values, std::uint8_t* out) {
    float minV = 255.0f;
    float maxV = 0.0f;
    for (float v : values) {
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
    }
    // 候補: 8値モード（e0>e1）と6値モード（e0<=e1、0と255を含む）を両方試す。
    float bestError = 1e30f;
    std::uint8_t bestE0 = 0;
    std::uint8_t bestE1 = 0;
    std::array<std::uint8_t, 16> bestIndices{};
    const auto tryEndpoints = [&](float e0f, float e1f) {
        const std::uint8_t e0 = RoundByte(e0f);
        const std::uint8_t e1 = RoundByte(e1f);
        const std::array<float, 8> palette = Bc4Palette(e0, e1);
        std::array<std::uint8_t, 16> indices{};
        float error = 0.0f;
        for (int i = 0; i < 16; ++i) {
            float bestDist = 1e30f;
            int bestIndex = 0;
            for (int p = 0; p < 8; ++p) {
                const float d = values[i] - palette[p];
                if (d * d < bestDist) {
                    bestDist = d * d;
                    bestIndex = p;
                }
            }
            indices[i] = static_cast<std::uint8_t>(bestIndex);
            error += bestDist;
        }
        if (error < bestError) {
            bestError = error;
            bestE0 = e0;
            bestE1 = e1;
            bestIndices = indices;
        }
    };
    tryEndpoints(maxV, minV); // 8値モード
    if (minV > 0.0f && maxV < 255.0f) {
        tryEndpoints(minV, maxV); // 6値モード（0/255が不要な範囲では不利だが念のため）
    } else if (minV <= 0.0f || maxV >= 255.0f) {
        // 0や255を含む場合は6値モードが有利なことがある。
        tryEndpoints(minV, maxV);
    }
    out[0] = bestE0;
    out[1] = bestE1;
    std::uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        bits |= static_cast<std::uint64_t>(bestIndices[i] & 7) << (3 * i);
    }
    for (int i = 0; i < 6; ++i) {
        out[2 + i] = static_cast<std::uint8_t>((bits >> (8 * i)) & 0xFF);
    }
}

inline void DecodeBc4Block(const std::uint8_t* in, std::array<float, 16>& values) {
    const std::array<float, 8> palette = Bc4Palette(in[0], in[1]);
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<std::uint64_t>(in[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        values[i] = palette[(bits >> (3 * i)) & 7];
    }
}

// ---- BC1色ブロック（BC3の色部分と共通）----

inline std::uint16_t Pack565(float r, float g, float b) {
    const std::uint16_t r5 = static_cast<std::uint16_t>(std::lround(Clamp255(r) * 31.0f / 255.0f));
    const std::uint16_t g6 = static_cast<std::uint16_t>(std::lround(Clamp255(g) * 63.0f / 255.0f));
    const std::uint16_t b5 = static_cast<std::uint16_t>(std::lround(Clamp255(b) * 31.0f / 255.0f));
    return static_cast<std::uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

inline Rgba Unpack565(std::uint16_t v) {
    const float r5 = static_cast<float>((v >> 11) & 31);
    const float g6 = static_cast<float>((v >> 5) & 63);
    const float b5 = static_cast<float>(v & 31);
    // ビット複製で8ビットへ広げる（GPUのデコードと同じ）。
    return {r5 * 8.0f + r5 / 4.0f, g6 * 4.0f + g6 / 16.0f, b5 * 8.0f + b5 / 4.0f, 255.0f};
}

// BC1の色パレット（4色モード）。3色モードは使わない（BC3色部でも4色が使える）。
inline std::array<Rgba, 4> Bc1Palette(std::uint16_t e0, std::uint16_t e1) {
    std::array<Rgba, 4> palette{};
    palette[0] = Unpack565(e0);
    palette[1] = Unpack565(e1);
    if (e0 > e1) {
        palette[2] = {(2.0f * palette[0].r + palette[1].r) / 3.0f,
                      (2.0f * palette[0].g + palette[1].g) / 3.0f,
                      (2.0f * palette[0].b + palette[1].b) / 3.0f, 255.0f};
        palette[3] = {(palette[0].r + 2.0f * palette[1].r) / 3.0f,
                      (palette[0].g + 2.0f * palette[1].g) / 3.0f,
                      (palette[0].b + 2.0f * palette[1].b) / 3.0f, 255.0f};
    } else {
        palette[2] = {(palette[0].r + palette[1].r) / 2.0f,
                      (palette[0].g + palette[1].g) / 2.0f,
                      (palette[0].b + palette[1].b) / 2.0f, 255.0f};
        palette[3] = {0.0f, 0.0f, 0.0f, 0.0f}; // 透明
    }
    return palette;
}

inline float ColorDistanceSq(const Rgba& a, const Rgba& b) {
    const float dr = a.r - b.r;
    const float dg = a.g - b.g;
    const float db = a.b - b.b;
    return dr * dr + dg * dg + db * db;
}

// BC1色ブロック（8バイト）へエンコードする。
// allowCutout が true の場合、アルファ<128のピクセルは透明として扱い
// 3色モード（e0<=e1）でエンコードする。
inline void EncodeBc1ColorBlock(const std::array<Rgba, 16>& block, bool allowCutout,
                                std::uint8_t* out) {
    bool hasTransparent = false;
    if (allowCutout) {
        for (const Rgba& c : block) {
            if (c.a < 128.0f) {
                hasTransparent = true;
                break;
            }
        }
    }
    // 端点候補: RGBの主成分方向の両端（PCA近似として最大分散軸を使う）。
    Rgba mean{};
    int opaqueCount = 0;
    for (const Rgba& c : block) {
        if (hasTransparent && c.a < 128.0f) {
            continue;
        }
        mean.r += c.r;
        mean.g += c.g;
        mean.b += c.b;
        ++opaqueCount;
    }
    if (opaqueCount == 0) {
        // 全透明: 透明ブロックを書く。
        out[0] = 0;
        out[1] = 0;
        out[2] = 0;
        out[3] = 0;
        out[4] = 0xFF;
        out[5] = 0xFF;
        out[6] = 0xFF;
        out[7] = 0xFF;
        return;
    }
    mean.r /= opaqueCount;
    mean.g /= opaqueCount;
    mean.b /= opaqueCount;
    // 共分散から最大分散軸を求める（べき乗法）。
    float cov[3][3] = {};
    for (const Rgba& c : block) {
        if (hasTransparent && c.a < 128.0f) {
            continue;
        }
        const float d[3] = {c.r - mean.r, c.g - mean.g, c.b - mean.b};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                cov[i][j] += d[i] * d[j];
            }
        }
    }
    float axis[3] = {1.0f, 0.0f, 0.0f};
    for (int iter = 0; iter < 8; ++iter) {
        float next[3] = {0.0f, 0.0f, 0.0f};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                next[i] += cov[i][j] * axis[j];
            }
        }
        const float len = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (len <= 1e-6f) {
            break;
        }
        axis[0] = next[0] / len;
        axis[1] = next[1] / len;
        axis[2] = next[2] / len;
    }
    float minProj = 1e30f;
    float maxProj = -1e30f;
    Rgba minColor = mean;
    Rgba maxColor = mean;
    for (const Rgba& c : block) {
        if (hasTransparent && c.a < 128.0f) {
            continue;
        }
        const float proj = (c.r - mean.r) * axis[0] + (c.g - mean.g) * axis[1] +
                           (c.b - mean.b) * axis[2];
        if (proj < minProj) {
            minProj = proj;
            minColor = c;
        }
        if (proj > maxProj) {
            maxProj = proj;
            maxColor = c;
        }
    }

    float bestError = 1e30f;
    std::uint16_t bestE0 = 0;
    std::uint16_t bestE1 = 0;
    std::array<std::uint8_t, 16> bestIndices{};
    const auto evaluate = [&](std::uint16_t e0, std::uint16_t e1) {
        const std::array<Rgba, 4> palette = Bc1Palette(e0, e1);
        std::array<std::uint8_t, 16> indices{};
        float error = 0.0f;
        for (int i = 0; i < 16; ++i) {
            if (hasTransparent && block[i].a < 128.0f) {
                indices[i] = 3;
                continue;
            }
            float bestDist = 1e30f;
            int bestIndex = 0;
            const int paletteCount = (e0 > e1) ? 4 : 3;
            for (int p = 0; p < paletteCount; ++p) {
                const float d = ColorDistanceSq(block[i], palette[p]);
                if (d < bestDist) {
                    bestDist = d;
                    bestIndex = p;
                }
            }
            indices[i] = static_cast<std::uint8_t>(bestIndex);
            error += bestDist;
        }
        if (error < bestError) {
            bestError = error;
            bestE0 = e0;
            bestE1 = e1;
            bestIndices = indices;
        }
    };
    // 候補1: PCA両端。4色モードは e0>e1、3色モードは e0<=e1 が必要。
    std::uint16_t cand0 = Pack565(maxColor.r, maxColor.g, maxColor.b);
    std::uint16_t cand1 = Pack565(minColor.r, minColor.g, minColor.b);
    if (hasTransparent) {
        if (cand0 > cand1) {
            std::swap(cand0, cand1);
        }
        evaluate(cand0, cand1);
    } else {
        if (cand0 <= cand1) {
            std::swap(cand0, cand1);
            if (cand0 == cand1) {
                cand0 = static_cast<std::uint16_t>(cand0 + 1);
            }
        }
        evaluate(cand0, cand1);
        // 候補2: 最小二乗で端点を再推定して再評価する。
        for (int refine = 0; refine < 2; ++refine) {
            const std::array<Rgba, 4> palette = Bc1Palette(bestE0, bestE1);
            // 各ピクセルの補間係数から端点を最小二乗推定する。
            // palette[2]=(2e0+e1)/3, palette[3]=(e0+2e1)/3 の係数を使う。
            const float weights[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
            float sw = 0.0f, sww = 0.0f;
            float sr = 0.0f, sg = 0.0f, sb = 0.0f;
            float swr = 0.0f, swg = 0.0f, swb = 0.0f;
            for (int i = 0; i < 16; ++i) {
                const float w = weights[bestIndices[i]];
                sw += w;
                sww += w * w;
                sr += block[i].r;
                sg += block[i].g;
                sb += block[i].b;
                swr += w * block[i].r;
                swg += w * block[i].g;
                swb += w * block[i].b;
            }
            const float n = 16.0f;
            const float det = sww * n - sw * sw;
            if (std::fabs(det) <= 1e-6f) {
                break;
            }
            // color = e1 + w*(e0-e1) と置いて e0, e1 を解く。
            const auto solve = [&](float s, float sws) {
                const float slope = (sws * n - sw * s) / det;
                const float intercept = (s - slope * sw) / n;
                return std::pair<float, float>{intercept + slope, intercept};
            };
            const auto rr = solve(sr, swr);
            const auto gg = solve(sg, swg);
            const auto bb = solve(sb, swb);
            std::uint16_t e0 = Pack565(rr.first, gg.first, bb.first);
            std::uint16_t e1 = Pack565(rr.second, gg.second, bb.second);
            if (e0 <= e1) {
                std::swap(e0, e1);
                if (e0 == e1) {
                    break;
                }
            }
            const float before = bestError;
            evaluate(e0, e1);
            if (bestError >= before) {
                break;
            }
            (void)palette;
        }
    }
    out[0] = static_cast<std::uint8_t>(bestE0 & 0xFF);
    out[1] = static_cast<std::uint8_t>(bestE0 >> 8);
    out[2] = static_cast<std::uint8_t>(bestE1 & 0xFF);
    out[3] = static_cast<std::uint8_t>(bestE1 >> 8);
    std::uint32_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        bits |= static_cast<std::uint32_t>(bestIndices[i] & 3) << (2 * i);
    }
    out[4] = static_cast<std::uint8_t>(bits & 0xFF);
    out[5] = static_cast<std::uint8_t>((bits >> 8) & 0xFF);
    out[6] = static_cast<std::uint8_t>((bits >> 16) & 0xFF);
    out[7] = static_cast<std::uint8_t>((bits >> 24) & 0xFF);
}

inline void DecodeBc1ColorBlock(const std::uint8_t* in, std::array<Rgba, 16>& block) {
    const std::uint16_t e0 = static_cast<std::uint16_t>(in[0] | (in[1] << 8));
    const std::uint16_t e1 = static_cast<std::uint16_t>(in[2] | (in[3] << 8));
    const std::array<Rgba, 4> palette = Bc1Palette(e0, e1);
    const std::uint32_t bits = static_cast<std::uint32_t>(in[4]) |
                               (static_cast<std::uint32_t>(in[5]) << 8) |
                               (static_cast<std::uint32_t>(in[6]) << 16) |
                               (static_cast<std::uint32_t>(in[7]) << 24);
    for (int i = 0; i < 16; ++i) {
        block[i] = palette[(bits >> (2 * i)) & 3];
    }
}

// ---- BC7 モード6 ----

// 4ビットインデックスの補間重み（BC7仕様）。
inline constexpr int kBc7Weights4[16] = {0, 4, 9, 13, 17, 21, 26, 30,
                                         34, 38, 43, 47, 51, 55, 60, 64};

// 7ビット端点＋Pビットを8ビットへ展開する。
inline float Bc7Unquantize7(std::uint32_t v, std::uint32_t p) {
    return static_cast<float>((v << 1) | p);
}

inline float Bc7Interpolate(float e0, float e1, int index) {
    const int w = kBc7Weights4[index & 15];
    return (e0 * (64 - w) + e1 * w + 32.0f) / 64.0f;
}

struct Bc7Endpoints {
    // 8ビット展開済みの端点（0: e0、1: e1）。
    Rgba e[2];
    // 量子化済みの生値（7ビット×4成分×2端点とPビット）。
    std::uint32_t raw[2][4] = {};
    std::uint32_t pbit[2] = {};
};

// 8ビット値を7ビット＋Pビットへ量子化する（展開値が最も近くなる組み合わせ）。
inline void Bc7Quantize7(float value, std::uint32_t& outRaw, std::uint32_t& outP) {
    const float v = Clamp255(value);
    float bestDist = 1e30f;
    outRaw = 0;
    outP = 0;
    for (std::uint32_t p = 0; p < 2; ++p) {
        const float rawF = (v - static_cast<float>(p)) / 2.0f;
        for (int cand = -1; cand <= 1; ++cand) {
            const int raw = std::clamp(static_cast<int>(std::lround(rawF)) + cand, 0, 127);
            const float expanded = Bc7Unquantize7(static_cast<std::uint32_t>(raw), p);
            const float d = expanded - v;
            if (d * d < bestDist) {
                bestDist = d * d;
                outRaw = static_cast<std::uint32_t>(raw);
                outP = p;
            }
        }
    }
}

inline Bc7Endpoints Bc7MakeEndpoints(const Rgba& c0, const Rgba& c1) {
    Bc7Endpoints ep;
    const float src[2][4] = {{c0.r, c0.g, c0.b, c0.a}, {c1.r, c1.g, c1.b, c1.a}};
    for (int e = 0; e < 2; ++e) {
        // Pビットは端点ごとに1つ（4成分共通）。成分ごとに最良のPが違うため、
        // P=0/1の両方を試して合計誤差が小さい方を選ぶ。
        float bestError = 1e30f;
        std::uint32_t bestRaw[4] = {};
        std::uint32_t bestP = 0;
        for (std::uint32_t p = 0; p < 2; ++p) {
            float error = 0.0f;
            std::uint32_t raw[4] = {};
            for (int ch = 0; ch < 4; ++ch) {
                const float rawF = (Clamp255(src[e][ch]) - static_cast<float>(p)) / 2.0f;
                raw[ch] = static_cast<std::uint32_t>(
                    std::clamp(static_cast<int>(std::lround(rawF)), 0, 127));
                const float expanded = Bc7Unquantize7(raw[ch], p);
                const float d = expanded - Clamp255(src[e][ch]);
                error += d * d;
            }
            if (error < bestError) {
                bestError = error;
                bestP = p;
                for (int ch = 0; ch < 4; ++ch) {
                    bestRaw[ch] = raw[ch];
                }
            }
        }
        ep.pbit[e] = bestP;
        for (int ch = 0; ch < 4; ++ch) {
            ep.raw[e][ch] = bestRaw[ch];
        }
        ep.e[e] = {Bc7Unquantize7(bestRaw[0], bestP), Bc7Unquantize7(bestRaw[1], bestP),
                   Bc7Unquantize7(bestRaw[2], bestP), Bc7Unquantize7(bestRaw[3], bestP)};
    }
    return ep;
}

inline float Bc7AssignIndices(const Bc7Endpoints& ep, const std::array<Rgba, 16>& block,
                              std::array<std::uint8_t, 16>& indices) {
    float error = 0.0f;
    for (int i = 0; i < 16; ++i) {
        float bestDist = 1e30f;
        int bestIndex = 0;
        for (int idx = 0; idx < 16; ++idx) {
            const float r = Bc7Interpolate(ep.e[0].r, ep.e[1].r, idx);
            const float g = Bc7Interpolate(ep.e[0].g, ep.e[1].g, idx);
            const float b = Bc7Interpolate(ep.e[0].b, ep.e[1].b, idx);
            const float a = Bc7Interpolate(ep.e[0].a, ep.e[1].a, idx);
            const float dr = block[i].r - r;
            const float dg = block[i].g - g;
            const float db = block[i].b - b;
            const float da = block[i].a - a;
            const float dist = dr * dr + dg * dg + db * db + da * da;
            if (dist < bestDist) {
                bestDist = dist;
                bestIndex = idx;
            }
        }
        indices[i] = static_cast<std::uint8_t>(bestIndex);
        error += bestDist;
    }
    return error;
}

// インデックスから端点を最小二乗で再推定する（RGBA共通の補間係数）。
inline void Bc7RefineEndpoints(const std::array<Rgba, 16>& block,
                               const std::array<std::uint8_t, 16>& indices, Rgba& c0,
                               Rgba& c1) {
    float sw = 0.0f;
    float sww = 0.0f;
    float s[4] = {};
    float sws[4] = {};
    for (int i = 0; i < 16; ++i) {
        const float w = kBc7Weights4[indices[i] & 15] / 64.0f;
        const float v[4] = {block[i].r, block[i].g, block[i].b, block[i].a};
        sw += w;
        sww += w * w;
        for (int ch = 0; ch < 4; ++ch) {
            s[ch] += v[ch];
            sws[ch] += w * v[ch];
        }
    }
    const float n = 16.0f;
    const float det = sww * n - sw * sw;
    if (std::fabs(det) <= 1e-6f) {
        return;
    }
    float out0[4];
    float out1[4];
    for (int ch = 0; ch < 4; ++ch) {
        const float slope = (sws[ch] * n - sw * s[ch]) / det;
        const float intercept = (s[ch] - slope * sw) / n;
        out0[ch] = intercept;
        out1[ch] = intercept + slope;
    }
    c0 = {Clamp255(out0[0]), Clamp255(out0[1]), Clamp255(out0[2]), Clamp255(out0[3])};
    c1 = {Clamp255(out1[0]), Clamp255(out1[1]), Clamp255(out1[2]), Clamp255(out1[3])};
}

inline void EncodeBc7Block(const std::array<Rgba, 16>& block, std::uint8_t* out) {
    // 端点候補: RGBA空間の主成分両端と、最も離れた2ピクセル。
    Rgba mean{};
    for (const Rgba& c : block) {
        mean.r += c.r;
        mean.g += c.g;
        mean.b += c.b;
        mean.a += c.a;
    }
    mean.r /= 16.0f;
    mean.g /= 16.0f;
    mean.b /= 16.0f;
    mean.a /= 16.0f;
    float cov[4][4] = {};
    for (const Rgba& c : block) {
        const float d[4] = {c.r - mean.r, c.g - mean.g, c.b - mean.b, c.a - mean.a};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                cov[i][j] += d[i] * d[j];
            }
        }
    }
    float axis[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    for (int iter = 0; iter < 10; ++iter) {
        float next[4] = {};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                next[i] += cov[i][j] * axis[j];
            }
        }
        const float len =
            std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] +
                      next[3] * next[3]);
        if (len <= 1e-6f) {
            break;
        }
        for (int i = 0; i < 4; ++i) {
            axis[i] = next[i] / len;
        }
    }
    float minProj = 1e30f;
    float maxProj = -1e30f;
    Rgba minColor = block[0];
    Rgba maxColor = block[0];
    for (const Rgba& c : block) {
        const float proj = (c.r - mean.r) * axis[0] + (c.g - mean.g) * axis[1] +
                           (c.b - mean.b) * axis[2] + (c.a - mean.a) * axis[3];
        if (proj < minProj) {
            minProj = proj;
            minColor = c;
        }
        if (proj > maxProj) {
            maxProj = proj;
            maxColor = c;
        }
    }

    Bc7Endpoints bestEp{};
    std::array<std::uint8_t, 16> bestIndices{};
    float bestError = 1e30f;
    const auto tryCandidate = [&](Rgba c0, Rgba c1) {
        for (int iter = 0; iter < 3; ++iter) {
            Bc7Endpoints ep = Bc7MakeEndpoints(c0, c1);
            std::array<std::uint8_t, 16> indices{};
            const float error = Bc7AssignIndices(ep, block, indices);
            if (error < bestError) {
                bestError = error;
                bestEp = ep;
                bestIndices = indices;
            }
            Rgba refined0 = c0;
            Rgba refined1 = c1;
            Bc7RefineEndpoints(block, indices, refined0, refined1);
            c0 = refined0;
            c1 = refined1;
        }
    };
    tryCandidate(minColor, maxColor);
    // 候補2: 成分ごとの最小・最大（軸平行な端点）。
    Rgba boxMin{255.0f, 255.0f, 255.0f, 255.0f};
    Rgba boxMax{0.0f, 0.0f, 0.0f, 0.0f};
    for (const Rgba& c : block) {
        boxMin.r = std::min(boxMin.r, c.r);
        boxMin.g = std::min(boxMin.g, c.g);
        boxMin.b = std::min(boxMin.b, c.b);
        boxMin.a = std::min(boxMin.a, c.a);
        boxMax.r = std::max(boxMax.r, c.r);
        boxMax.g = std::max(boxMax.g, c.g);
        boxMax.b = std::max(boxMax.b, c.b);
        boxMax.a = std::max(boxMax.a, c.a);
    }
    tryCandidate(boxMin, boxMax);

    // ビット詰め（モード6）: mode(7) + R(7x2) G(7x2) B(7x2) A(7x2) + P(1x2)
    // + indices（先頭3ビット、残り4ビット×15）。
    std::uint64_t low = 0;
    std::uint64_t high = 0;
    int bitPos = 0;
    const auto putBits = [&](std::uint32_t value, int bits) {
        for (int i = 0; i < bits; ++i) {
            const std::uint64_t bit = (value >> i) & 1u;
            if (bitPos < 64) {
                low |= bit << bitPos;
            } else {
                high |= bit << (bitPos - 64);
            }
            ++bitPos;
        }
    };
    putBits(0x40, 7); // モード6: bit6だけ1
    for (int ch = 0; ch < 4; ++ch) {
        putBits(bestEp.raw[0][ch], 7);
        putBits(bestEp.raw[1][ch], 7);
    }
    putBits(bestEp.pbit[0], 1);
    putBits(bestEp.pbit[1], 1);
    // 先頭ピクセルのインデックスは最上位ビットが0になるよう端点を入れ替える
    // 必要がある場合は、端点とインデックス（15-idx）を反転する。
    if ((bestIndices[0] & 8) != 0) {
        std::swap(bestEp.raw[0], bestEp.raw[1]);
        std::swap(bestEp.pbit[0], bestEp.pbit[1]);
        // ビット詰めをやり直すため位置を戻す。
        low = 0;
        high = 0;
        bitPos = 0;
        putBits(0x40, 7);
        for (int ch = 0; ch < 4; ++ch) {
            putBits(bestEp.raw[0][ch], 7);
            putBits(bestEp.raw[1][ch], 7);
        }
        putBits(bestEp.pbit[0], 1);
        putBits(bestEp.pbit[1], 1);
        for (int i = 0; i < 16; ++i) {
            bestIndices[i] = static_cast<std::uint8_t>(15 - bestIndices[i]);
        }
    }
    putBits(bestIndices[0] & 7, 3);
    for (int i = 1; i < 16; ++i) {
        putBits(bestIndices[i], 4);
    }
    for (int i = 0; i < 8; ++i) {
        out[i] = static_cast<std::uint8_t>((low >> (8 * i)) & 0xFF);
        out[8 + i] = static_cast<std::uint8_t>((high >> (8 * i)) & 0xFF);
    }
}

inline void DecodeBc7Block(const std::uint8_t* in, std::array<Rgba, 16>& block) {
    std::uint64_t low = 0;
    std::uint64_t high = 0;
    for (int i = 0; i < 8; ++i) {
        low |= static_cast<std::uint64_t>(in[i]) << (8 * i);
        high |= static_cast<std::uint64_t>(in[8 + i]) << (8 * i);
    }
    int bitPos = 0;
    const auto getBits = [&](int bits) {
        std::uint32_t value = 0;
        for (int i = 0; i < bits; ++i) {
            const std::uint64_t bit =
                bitPos < 64 ? (low >> bitPos) & 1u : (high >> (bitPos - 64)) & 1u;
            value |= static_cast<std::uint32_t>(bit) << i;
            ++bitPos;
        }
        return value;
    };
    const std::uint32_t modeBits = getBits(7);
    (void)modeBits; // 自前エンコードはモード6のみ
    std::uint32_t raw[2][4] = {};
    for (int ch = 0; ch < 4; ++ch) {
        raw[0][ch] = getBits(7);
        raw[1][ch] = getBits(7);
    }
    const std::uint32_t p0 = getBits(1);
    const std::uint32_t p1 = getBits(1);
    const Rgba e0{Bc7Unquantize7(raw[0][0], p0), Bc7Unquantize7(raw[0][1], p0),
                  Bc7Unquantize7(raw[0][2], p0), Bc7Unquantize7(raw[0][3], p0)};
    const Rgba e1{Bc7Unquantize7(raw[1][0], p1), Bc7Unquantize7(raw[1][1], p1),
                  Bc7Unquantize7(raw[1][2], p1), Bc7Unquantize7(raw[1][3], p1)};
    std::array<std::uint8_t, 16> indices{};
    indices[0] = static_cast<std::uint8_t>(getBits(3));
    for (int i = 1; i < 16; ++i) {
        indices[i] = static_cast<std::uint8_t>(getBits(4));
    }
    for (int i = 0; i < 16; ++i) {
        block[i] = {Bc7Interpolate(e0.r, e1.r, indices[i]),
                    Bc7Interpolate(e0.g, e1.g, indices[i]),
                    Bc7Interpolate(e0.b, e1.b, indices[i]),
                    Bc7Interpolate(e0.a, e1.a, indices[i])};
    }
}

} // namespace bc_detail

// RGBA8画像をBC形式へエンコードする。失敗時は空を返す。
inline std::vector<std::uint8_t> EncodeBc(BcFormat format, const std::uint8_t* rgba,
                                          std::uint32_t width, std::uint32_t height) {
    if (rgba == nullptr || width == 0 || height == 0) {
        return {};
    }
    std::vector<std::uint8_t> out(BcCompressedSize(format, width, height));
    const std::uint32_t blocksX = std::max(1u, (width + 3) / 4);
    const std::uint32_t blocksY = std::max(1u, (height + 3) / 4);
    const std::uint32_t blockBytes = BcBlockBytes(format);
    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            const std::array<bc_detail::Rgba, 16> block =
                bc_detail::GatherBlock(rgba, width, height, bx, by);
            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(by) * blocksX + bx) *
                                                 blockBytes;
            switch (format) {
            case BcFormat::Bc1:
                bc_detail::EncodeBc1ColorBlock(block, true, dst);
                break;
            case BcFormat::Bc3: {
                std::array<float, 16> alpha{};
                for (int i = 0; i < 16; ++i) {
                    alpha[i] = block[i].a;
                }
                bc_detail::EncodeBc4Block(alpha, dst);
                bc_detail::EncodeBc1ColorBlock(block, false, dst + 8);
                break;
            }
            case BcFormat::Bc4: {
                std::array<float, 16> red{};
                for (int i = 0; i < 16; ++i) {
                    red[i] = block[i].r;
                }
                bc_detail::EncodeBc4Block(red, dst);
                break;
            }
            case BcFormat::Bc5: {
                std::array<float, 16> red{};
                std::array<float, 16> green{};
                for (int i = 0; i < 16; ++i) {
                    red[i] = block[i].r;
                    green[i] = block[i].g;
                }
                bc_detail::EncodeBc4Block(red, dst);
                bc_detail::EncodeBc4Block(green, dst + 8);
                break;
            }
            case BcFormat::Bc7:
                bc_detail::EncodeBc7Block(block, dst);
                break;
            }
        }
    }
    return out;
}

// BC形式データをRGBA8へデコードする（テスト・比較用）。
// BC4はR成分のみ（G=B=0、A=255）、BC5はRG成分（B=0、A=255）で返す
// （GPUのサンプル結果と同じ約束）。
inline bool DecodeBc(BcFormat format, const std::uint8_t* data, std::size_t size,
                     std::uint32_t width, std::uint32_t height,
                     std::vector<std::uint8_t>& outRgba) {
    if (data == nullptr || width == 0 || height == 0 ||
        size < BcCompressedSize(format, width, height)) {
        return false;
    }
    outRgba.assign(static_cast<std::size_t>(width) * height * 4, 0);
    const std::uint32_t blocksX = std::max(1u, (width + 3) / 4);
    const std::uint32_t blocksY = std::max(1u, (height + 3) / 4);
    const std::uint32_t blockBytes = BcBlockBytes(format);
    for (std::uint32_t by = 0; by < blocksY; ++by) {
        for (std::uint32_t bx = 0; bx < blocksX; ++bx) {
            const std::uint8_t* src =
                data + (static_cast<std::size_t>(by) * blocksX + bx) * blockBytes;
            std::array<bc_detail::Rgba, 16> block{};
            switch (format) {
            case BcFormat::Bc1:
                bc_detail::DecodeBc1ColorBlock(src, block);
                break;
            case BcFormat::Bc3: {
                std::array<float, 16> alpha{};
                bc_detail::DecodeBc4Block(src, alpha);
                bc_detail::DecodeBc1ColorBlock(src + 8, block);
                for (int i = 0; i < 16; ++i) {
                    block[i].a = alpha[i];
                }
                break;
            }
            case BcFormat::Bc4: {
                std::array<float, 16> red{};
                bc_detail::DecodeBc4Block(src, red);
                for (int i = 0; i < 16; ++i) {
                    block[i] = {red[i], 0.0f, 0.0f, 255.0f};
                }
                break;
            }
            case BcFormat::Bc5: {
                std::array<float, 16> red{};
                std::array<float, 16> green{};
                bc_detail::DecodeBc4Block(src, red);
                bc_detail::DecodeBc4Block(src + 8, green);
                for (int i = 0; i < 16; ++i) {
                    block[i] = {red[i], green[i], 0.0f, 255.0f};
                }
                break;
            }
            case BcFormat::Bc7:
                bc_detail::DecodeBc7Block(src, block);
                break;
            }
            bc_detail::ScatterBlock(outRgba.data(), width, height, bx, by, block);
        }
    }
    return true;
}

} // namespace MuDX::Engine
