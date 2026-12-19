#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "Scene.h"
#include "SkyMath.h"

namespace MuDX::Engine {

// スカイボックスからの環境光（IBL）のCPU側の計算。
// 空（グラデーションまたはパノラマ画像）から環境キューブマップを生成し、
// 拡散用（放射照度）と鏡面用（粗さ別に事前フィルタした反射）の2種を作る。
// SceneRenderer はここで作ったキューブマップをGPUへ送り、シェーダで
// サンプルする。シェーダ側の環境光計算（SceneRenderer.cpp の PSMain）と
// ここの ComputeAmbient は同じ式を保つこと（片方を変えたら合わせる）。
//
// 太陽ディスクは環境マップへ入れない。太陽の直接光は平行光源が担い、
// 環境マップへ入れると影の中でも太陽方向から光が回り込んでしまうため。
// パノラマ画像に焼き込まれた太陽は取り除けないため、そのまま使う。

inline constexpr float kIblPi = 3.14159265f;
// 放射照度キューブマップの1面の解像度（拡散は低周波のため小さくてよい）。
inline constexpr std::uint32_t kIrradianceCubeSize = 32;
// 鏡面反射用キューブマップの1面の解像度とミップ段数（粗さ0〜1に対応）。
inline constexpr std::uint32_t kPrefilteredCubeSize = 128;
inline constexpr std::uint32_t kPrefilteredMipLevels = 6;
// 環境光の積分に使うサンプル数（生成は設定変更時のみのため多めに取る）。
inline constexpr std::uint32_t kIrradianceSampleCount = 128;
inline constexpr std::uint32_t kPrefilterSampleCount = 64;
// 環境マップ生成用に保持するパノラマ画像の上限寸法。
inline constexpr std::uint32_t kPanoramaEnvMaxWidth = 512;
inline constexpr std::uint32_t kPanoramaEnvMaxHeight = 256;

// IBL設定値を有限な範囲へ丸める（壊れた値で描画が NaN にならないようにする）。
inline void ClampIblSettings(IblSettings& settings) {
    settings.intensity = SkyClampFinite(settings.intensity, 0.0f, 4.0f, 1.0f);
}

// パノラマ画像のCPU側ピクセル（RGBA8、sRGB値）。環境マップ生成用に
// 縮小して保持する（GPUテクスチャとは別に持つ）。
struct PanoramaPixels {
    std::vector<std::uint8_t> rgba;
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    bool IsValid() const {
        return width > 0 && height > 0 &&
               rgba.size() >= static_cast<std::size_t>(width) * height * 4;
    }
    void Clear() {
        rgba.clear();
        width = 0;
        height = 0;
    }
};

// sRGBバイト値→リニア変換のLUT。入力が uint8 の256通りしかないため、
// ピクセルごとに pow を呼ぶ代わりに表引きにする（4096x2048 の縮小で
// 3成分x約800万回の pow がメインスレッドを数百ms占有していた）。
// 値は SkySrgbToLinear と同一の式で作るため、pow 方式とビット単位で
// 一致する。生成は初回呼び出し時の関数内 static 初期化であり、
// C++11以降の保証でスレッド安全（呼び出し自体はメインスレッドの
// テクスチャ処理と環境マップ生成からのみ行われる）。
inline const std::array<float, 256>& SrgbByteToLinearLut() {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> table{};
        for (std::size_t i = 0; i < table.size(); ++i) {
            table[i] = SkySrgbToLinear(static_cast<float>(i) / 255.0f);
        }
        return table;
    }();
    return lut;
}

// リニア→sRGB変換のLUT（8192エントリ、線形補間）。補間誤差は sRGB 値で
// 最大でも約 5e-6（8ビット換算で 0.002 未満）のため、丸め境界のごく
// 近傍を除き pow 方式と同一のバイト値になる。境界近傍では最大で
// ±1 ずれる可能性がある（許容誤差としてこの範囲を認める）。
inline constexpr std::size_t kLinearToSrgbLutSize = 8192;
inline const std::array<float, kLinearToSrgbLutSize>& LinearToSrgbLut() {
    static const std::array<float, kLinearToSrgbLutSize> lut = [] {
        std::array<float, kLinearToSrgbLutSize> table{};
        const float denominator = static_cast<float>(kLinearToSrgbLutSize - 1);
        for (std::size_t i = 0; i < table.size(); ++i) {
            table[i] = SkyLinearToSrgb(static_cast<float>(i) / denominator);
        }
        return table;
    }();
    return lut;
}

// リニア値（0〜1）を sRGB バイト値へ変換する（LUT＋線形補間）。
// 範囲外・非有限値の寄せ方は SkyLinearToSrgb と同じ（非有限は0）。
inline std::uint8_t LinearToSrgbByte(float linear) {
    const float c = SkyClampFinite(linear, 0.0f, 1.0f, 0.0f);
    const std::array<float, kLinearToSrgbLutSize>& lut = LinearToSrgbLut();
    const float pos = c * static_cast<float>(kLinearToSrgbLutSize - 1);
    const std::size_t index = static_cast<std::size_t>(pos);
    float srgb = lut.back();
    if (index + 1 < lut.size()) {
        const float fraction = pos - static_cast<float>(index);
        srgb = lut[index] + (lut[index + 1] - lut[index]) * fraction;
    }
    return static_cast<std::uint8_t>(std::clamp(srgb * 255.0f + 0.5f, 0.0f, 255.0f));
}

// RGBA8画像を上限寸法以下へ縮小する（ボックス平均）。元が小さい場合は
// そのまま複写する。入力が不正な場合は空の結果を返す。
inline PanoramaPixels DownscalePanoramaPixels(const std::uint8_t* rgba, std::uint32_t width,
                                              std::uint32_t height,
                                              std::uint32_t maxWidth = kPanoramaEnvMaxWidth,
                                              std::uint32_t maxHeight = kPanoramaEnvMaxHeight) {
    PanoramaPixels out;
    if (rgba == nullptr || width == 0 || height == 0 || maxWidth == 0 || maxHeight == 0) {
        return out;
    }
    const float scale = std::min(1.0f, std::min(static_cast<float>(maxWidth) / width,
                                                static_cast<float>(maxHeight) / height));
    const std::uint32_t outWidth =
        std::max(1u, static_cast<std::uint32_t>(width * scale + 0.5f));
    const std::uint32_t outHeight =
        std::max(1u, static_cast<std::uint32_t>(height * scale + 0.5f));
    out.width = outWidth;
    out.height = outHeight;
    out.rgba.resize(static_cast<std::size_t>(outWidth) * outHeight * 4);
    // 変換はLUT引きにする（入力は uint8 のため pow は不要）。
    const std::array<float, 256>& srgbToLinear = SrgbByteToLinearLut();
    // 出力列ごとの入力範囲を先に求める（出力ピクセルごとの除算を避ける）。
    std::vector<std::uint32_t> srcXStarts(outWidth);
    std::vector<std::uint32_t> srcXEnds(outWidth);
    for (std::uint32_t x = 0; x < outWidth; ++x) {
        srcXStarts[x] = x * width / outWidth;
        srcXEnds[x] = std::max(srcXStarts[x] + 1, (x + 1) * width / outWidth);
    }
    for (std::uint32_t y = 0; y < outHeight; ++y) {
        const std::uint32_t srcY0 = y * height / outHeight;
        const std::uint32_t srcY1 = std::max(srcY0 + 1, (y + 1) * height / outHeight);
        for (std::uint32_t x = 0; x < outWidth; ++x) {
            const std::uint32_t srcX0 = srcXStarts[x];
            const std::uint32_t srcX1 = srcXEnds[x];
            // 色はリニア空間で平均する。sRGB値のまま平均すると明暗の
            // 混ざった領域が暗くなり、環境光の明るさがずれるため。
            float linearSums[3] = {0.0f, 0.0f, 0.0f};
            std::uint32_t alphaSum = 0;
            std::uint32_t count = 0;
            for (std::uint32_t sy = srcY0; sy < srcY1; ++sy) {
                const std::uint8_t* row =
                    rgba + (static_cast<std::size_t>(sy) * width + srcX0) * 4;
                for (std::uint32_t sx = srcX0; sx < srcX1; ++sx) {
                    for (int c = 0; c < 3; ++c) {
                        linearSums[c] += srgbToLinear[row[c]];
                    }
                    alphaSum += row[3];
                    row += 4;
                    ++count;
                }
            }
            std::uint8_t* dst = &out.rgba[(static_cast<std::size_t>(y) * outWidth + x) * 4];
            for (int c = 0; c < 3; ++c) {
                const float averaged = linearSums[c] / static_cast<float>(count);
                dst[c] = LinearToSrgbByte(averaged);
            }
            dst[3] = static_cast<std::uint8_t>((alphaSum + count / 2) / count);
        }
    }
    return out;
}

// パノラマ画像を方向でサンプルする（リニア色）。経度方向は繰り返し、
// 緯度方向は端で止める双線形補間。画像が不正な場合は黒を返す。
inline Core::Vec3 SamplePanoramaLinear(const PanoramaPixels& panorama, Core::Vec3 direction) {
    if (!panorama.IsValid()) {
        return {0.0f, 0.0f, 0.0f};
    }
    const Core::Vec2 uv = SkyPanoramaUv(SkySafeDirection(direction));
    const float fx = uv.x * static_cast<float>(panorama.width) - 0.5f;
    const float fy = uv.y * static_cast<float>(panorama.height) - 0.5f;
    const auto wrapX = [&panorama](std::int32_t x) {
        const std::int32_t w = static_cast<std::int32_t>(panorama.width);
        return ((x % w) + w) % w;
    };
    const auto clampY = [&panorama](std::int32_t y) {
        return std::clamp(y, 0, static_cast<std::int32_t>(panorama.height) - 1);
    };
    const std::int32_t x0 = static_cast<std::int32_t>(std::floor(fx));
    const std::int32_t y0 = static_cast<std::int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    // 変換はLUT引きにする（入力は uint8 のため pow は不要。値は
    // SkySrgbToLinear と同一のため結果は変わらない）。
    const std::array<float, 256>& srgbToLinear = SrgbByteToLinearLut();
    const auto texel = [&panorama, &srgbToLinear](std::int32_t x, std::int32_t y) {
        const std::uint8_t* pixel =
            &panorama.rgba[(static_cast<std::size_t>(y) * panorama.width + x) * 4];
        return Core::Vec3{srgbToLinear[pixel[0]], srgbToLinear[pixel[1]],
                          srgbToLinear[pixel[2]]};
    };
    const Core::Vec3 c00 = texel(wrapX(x0), clampY(y0));
    const Core::Vec3 c10 = texel(wrapX(x0 + 1), clampY(y0));
    const Core::Vec3 c01 = texel(wrapX(x0), clampY(y0 + 1));
    const Core::Vec3 c11 = texel(wrapX(x0 + 1), clampY(y0 + 1));
    const Core::Vec3 top{c00.x + (c10.x - c00.x) * tx, c00.y + (c10.y - c00.y) * tx,
                         c00.z + (c10.z - c00.z) * tx};
    const Core::Vec3 bottom{c01.x + (c11.x - c01.x) * tx, c01.y + (c11.y - c01.y) * tx,
                            c01.z + (c11.z - c01.z) * tx};
    return {top.x + (bottom.x - top.x) * ty, top.y + (bottom.y - top.y) * ty,
            top.z + (bottom.z - top.z) * ty};
}

// 空の色を方向でサンプルする（リニア色）。panorama が有効な場合は
// パノラマ画像、そうでなければグラデーション（太陽なし）を使う。
inline Core::Vec3 SampleEnvironmentLinear(const SkySettings& sky,
                                          const PanoramaPixels* panorama,
                                          Core::Vec3 direction) {
    if (panorama != nullptr && panorama->IsValid()) {
        return SamplePanoramaLinear(*panorama, direction);
    }
    SkySettings gradientSky = sky;
    gradientSky.sunEnabled = false; // 太陽は直接光が担うため環境へ入れない
    const Core::Color color = EvaluateSkyGradientLinear(
        gradientSky, SkySafeDirection(direction), Core::Vec3{0.0f, 1.0f, 0.0f},
        Core::Color{0.0f, 0.0f, 0.0f, 1.0f});
    return {color.r, color.g, color.b};
}

// キューブマップの面とUVから方向を求める。面の並びと向きはD3D11の
// TextureCube サンプリング規約（+X,-X,+Y,-Y,+Z,-Z）に合わせる。
// u/v は 0〜1（v はテクスチャの行方向、0が先頭行）。
inline Core::Vec3 CubeFaceDirection(int face, float u, float v) {
    const float s = 2.0f * u - 1.0f;
    const float t = 2.0f * v - 1.0f;
    Core::Vec3 direction;
    switch (face) {
    case 0: direction = {1.0f, -t, -s}; break;  // +X
    case 1: direction = {-1.0f, -t, s}; break;  // -X
    case 2: direction = {s, 1.0f, t}; break;    // +Y
    case 3: direction = {s, -1.0f, -t}; break;  // -Y
    case 4: direction = {s, -t, 1.0f}; break;   // +Z
    default: direction = {-s, -t, -1.0f}; break; // -Z
    }
    return SkySafeDirection(direction);
}

// 方向からキューブマップの面とUVを求める（CubeFaceDirection の逆変換）。
inline void DirectionToCubeFaceUv(Core::Vec3 direction, int& outFace, float& outU, float& outV) {
    const Core::Vec3 d = SkySafeDirection(direction);
    const float ax = std::abs(d.x);
    const float ay = std::abs(d.y);
    const float az = std::abs(d.z);
    float sc = 0.0f;
    float tc = 0.0f;
    float ma = 1.0f;
    if (ax >= ay && ax >= az) {
        ma = ax;
        if (d.x >= 0.0f) {
            outFace = 0;
            sc = -d.z;
            tc = -d.y;
        } else {
            outFace = 1;
            sc = d.z;
            tc = -d.y;
        }
    } else if (ay >= az) {
        ma = ay;
        if (d.y >= 0.0f) {
            outFace = 2;
            sc = d.x;
            tc = d.z;
        } else {
            outFace = 3;
            sc = d.x;
            tc = -d.z;
        }
    } else {
        ma = az;
        if (d.z >= 0.0f) {
            outFace = 4;
            sc = d.x;
            tc = -d.y;
        } else {
            outFace = 5;
            sc = -d.x;
            tc = -d.y;
        }
    }
    const float invMa = ma > 0.0f ? 1.0f / ma : 0.0f;
    outU = std::clamp((sc * invMa + 1.0f) * 0.5f, 0.0f, 1.0f);
    outV = std::clamp((tc * invMa + 1.0f) * 0.5f, 0.0f, 1.0f);
}

// キューブマップの1ミップ段（6面分、リニア色）。
struct CubeMapLevel {
    std::uint32_t size = 0;
    std::vector<Core::Vec3> texels; // (face * size + y) * size + x

    bool IsValid() const {
        return size > 0 && texels.size() >= static_cast<std::size_t>(size) * size * 6;
    }
    Core::Vec3 Texel(int face, std::uint32_t x, std::uint32_t y) const {
        return texels[(static_cast<std::size_t>(face) * size + y) * size + x];
    }
};

// ミップ段を持つキューブマップ。
struct CubeMapData {
    std::vector<CubeMapLevel> levels;

    bool IsValid() const { return !levels.empty() && levels[0].IsValid(); }
};

// キューブマップの1段を方向でサンプルする（面内双線形補間。面の境界は
// 端のテクセルで止める。生成時の積分で十分ぼけるため境界の段差は目立たない）。
inline Core::Vec3 SampleCubeMapLevel(const CubeMapLevel& level, Core::Vec3 direction) {
    if (!level.IsValid()) {
        return {0.0f, 0.0f, 0.0f};
    }
    int face = 0;
    float u = 0.0f;
    float v = 0.0f;
    DirectionToCubeFaceUv(direction, face, u, v);
    const float sizeF = static_cast<float>(level.size);
    const float fx = u * sizeF - 0.5f;
    const float fy = v * sizeF - 0.5f;
    const auto clampTexel = [&level](std::int32_t c) {
        return static_cast<std::uint32_t>(
            std::clamp(c, 0, static_cast<std::int32_t>(level.size) - 1));
    };
    const std::int32_t x0 = static_cast<std::int32_t>(std::floor(fx));
    const std::int32_t y0 = static_cast<std::int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const Core::Vec3 c00 = level.Texel(face, clampTexel(x0), clampTexel(y0));
    const Core::Vec3 c10 = level.Texel(face, clampTexel(x0 + 1), clampTexel(y0));
    const Core::Vec3 c01 = level.Texel(face, clampTexel(x0), clampTexel(y0 + 1));
    const Core::Vec3 c11 = level.Texel(face, clampTexel(x0 + 1), clampTexel(y0 + 1));
    const Core::Vec3 top{c00.x + (c10.x - c00.x) * tx, c00.y + (c10.y - c00.y) * tx,
                         c00.z + (c10.z - c00.z) * tx};
    const Core::Vec3 bottom{c01.x + (c11.x - c01.x) * tx, c01.y + (c11.y - c01.y) * tx,
                            c01.z + (c11.z - c01.z) * tx};
    return {top.x + (bottom.x - top.x) * ty, top.y + (bottom.y - top.y) * ty,
            top.z + (bottom.z - top.z) * ty};
}

// キューブマップを方向とミップでサンプルする（ミップ間も補間する）。
inline Core::Vec3 SampleCubeMap(const CubeMapData& cube, Core::Vec3 direction, float mip) {
    if (!cube.IsValid()) {
        return {0.0f, 0.0f, 0.0f};
    }
    const float maxMip = static_cast<float>(cube.levels.size() - 1);
    const float clampedMip = std::clamp(std::isfinite(mip) ? mip : 0.0f, 0.0f, maxMip);
    const std::uint32_t level0 = static_cast<std::uint32_t>(std::floor(clampedMip));
    const std::uint32_t level1 = std::min(level0 + 1, static_cast<std::uint32_t>(maxMip));
    const float t = clampedMip - static_cast<float>(level0);
    const Core::Vec3 c0 = SampleCubeMapLevel(cube.levels[level0], direction);
    if (t <= 0.0f || level1 == level0) {
        return c0;
    }
    const Core::Vec3 c1 = SampleCubeMapLevel(cube.levels[level1], direction);
    return {c0.x + (c1.x - c0.x) * t, c0.y + (c1.y - c0.y) * t, c0.z + (c1.z - c0.z) * t};
}

// 空をサンプルして環境キューブマップの元段を作る。
inline CubeMapLevel BuildEnvironmentSourceCube(const SkySettings& sky,
                                               const PanoramaPixels* panorama,
                                               std::uint32_t size = kPrefilteredCubeSize) {
    CubeMapLevel level;
    level.size = size;
    level.texels.resize(static_cast<std::size_t>(size) * size * 6);
    for (int face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                level.texels[(static_cast<std::size_t>(face) * size + y) * size + x] =
                    SampleEnvironmentLinear(sky, panorama, CubeFaceDirection(face, u, v));
            }
        }
    }
    return level;
}

// 法線まわりの直交基底を作る（積分のサンプル方向生成用）。
inline void BuildTangentBasis(Core::Vec3 normal, Core::Vec3& outTangent,
                              Core::Vec3& outBitangent) {
    const Core::Vec3 helper =
        std::abs(normal.y) < 0.99f ? Core::Vec3{0.0f, 1.0f, 0.0f} : Core::Vec3{1.0f, 0.0f, 0.0f};
    outTangent = Core::Vec3Cross(helper, normal).Normalized();
    outBitangent = Core::Vec3Cross(normal, outTangent);
}

// 放射照度キューブマップを作る。各テクセルの法線方向について半球積分し、
// 拡散反射の係数（放射照度 ÷ π）を格納する。コサイン重み付きサンプリング
// の平均がそのまま係数になる（定数環境では環境色そのものになる）。
inline CubeMapData GenerateIrradianceCube(const CubeMapLevel& source,
                                          std::uint32_t size = kIrradianceCubeSize,
                                          std::uint32_t sampleCount = kIrradianceSampleCount) {
    CubeMapData cube;
    CubeMapLevel level;
    level.size = size;
    level.texels.resize(static_cast<std::size_t>(size) * size * 6);
    const float goldenAngle = 2.39996323f;
    for (int face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                const Core::Vec3 normal = CubeFaceDirection(face, u, v);
                Core::Vec3 tangent;
                Core::Vec3 bitangent;
                BuildTangentBasis(normal, tangent, bitangent);
                Core::Vec3 sum{0.0f, 0.0f, 0.0f};
                for (std::uint32_t i = 0; i < sampleCount; ++i) {
                    // コサイン重み付き半球サンプル（黄金角で均等に散らす）。
                    const float t = (static_cast<float>(i) + 0.5f) /
                                    static_cast<float>(sampleCount);
                    const float cosTheta = std::sqrt(std::max(0.0f, 1.0f - t));
                    const float sinTheta = std::sqrt(t);
                    const float phi = static_cast<float>(i) * goldenAngle;
                    const Core::Vec3 dir = tangent * (sinTheta * std::cos(phi)) +
                                           bitangent * (sinTheta * std::sin(phi)) +
                                           normal * cosTheta;
                    const Core::Vec3 sample = SampleCubeMapLevel(source, dir);
                    sum.x += sample.x;
                    sum.y += sample.y;
                    sum.z += sample.z;
                }
                // サンプル数0では積分できないため、法線方向の環境色で代用する
                // （1/0 で NaN を作らない）。
                const Core::Vec3 result =
                    sampleCount > 0
                        ? Core::Vec3{sum.x / static_cast<float>(sampleCount),
                                     sum.y / static_cast<float>(sampleCount),
                                     sum.z / static_cast<float>(sampleCount)}
                        : SampleCubeMapLevel(source, normal);
                level.texels[(static_cast<std::size_t>(face) * size + y) * size + x] = result;
            }
        }
    }
    cube.levels.push_back(std::move(level));
    return cube;
}

// 鏡面反射用に粗さ別へ事前フィルタしたキューブマップを作る。
// ミップ段 l は粗さ l/(段数-1) に対応し、GGXの重要度サンプリングで
// 反射方向まわりの環境を平均する（法線＝視線＝反射方向の近似）。
inline CubeMapData GeneratePrefilteredCube(const CubeMapLevel& source,
                                           std::uint32_t mipLevels = kPrefilteredMipLevels,
                                           std::uint32_t sampleCount = kPrefilterSampleCount) {
    CubeMapData cube;
    cube.levels.push_back(source); // 段0は粗さ0（そのままの環境）
    for (std::uint32_t levelIndex = 1; levelIndex < mipLevels; ++levelIndex) {
        const std::uint32_t size = std::max(1u, source.size >> levelIndex);
        const float roughness =
            static_cast<float>(levelIndex) / static_cast<float>(mipLevels - 1);
        const float alpha = roughness * roughness;
        const float alpha2 = alpha * alpha;
        CubeMapLevel level;
        level.size = size;
        level.texels.resize(static_cast<std::size_t>(size) * size * 6);
        for (int face = 0; face < 6; ++face) {
            for (std::uint32_t y = 0; y < size; ++y) {
                for (std::uint32_t x = 0; x < size; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                    const Core::Vec3 reflectDir = CubeFaceDirection(face, u, v);
                    Core::Vec3 tangent;
                    Core::Vec3 bitangent;
                    BuildTangentBasis(reflectDir, tangent, bitangent);
                    Core::Vec3 sum{0.0f, 0.0f, 0.0f};
                    float totalWeight = 0.0f;
                    for (std::uint32_t i = 0; i < sampleCount; ++i) {
                        // Hammersley列でGGX分布のハーフベクトルを取る。
                        const float xi0 = (static_cast<float>(i) + 0.5f) /
                                          static_cast<float>(sampleCount);
                        std::uint32_t bits = i;
                        bits = (bits << 16) | (bits >> 16);
                        bits = ((bits & 0x55555555u) << 1) | ((bits & 0xAAAAAAAAu) >> 1);
                        bits = ((bits & 0x33333333u) << 2) | ((bits & 0xCCCCCCCCu) >> 2);
                        bits = ((bits & 0x0F0F0F0Fu) << 4) | ((bits & 0xF0F0F0F0u) >> 4);
                        bits = ((bits & 0x00FF00FFu) << 8) | ((bits & 0xFF00FF00u) >> 8);
                        const float xi1 = static_cast<float>(bits) * 2.3283064365386963e-10f;
                        const float phi = 2.0f * kIblPi * xi0;
                        const float cosTheta =
                            std::sqrt((1.0f - xi1) / (1.0f + (alpha2 - 1.0f) * xi1));
                        const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
                        const Core::Vec3 halfVec = tangent * (sinTheta * std::cos(phi)) +
                                                   bitangent * (sinTheta * std::sin(phi)) +
                                                   reflectDir * cosTheta;
                        const float vdh = Core::Vec3Dot(reflectDir, halfVec);
                        const Core::Vec3 lightDir = halfVec * (2.0f * vdh) - reflectDir;
                        const float ndl = Core::Vec3Dot(reflectDir, lightDir);
                        if (ndl <= 0.0f) {
                            continue;
                        }
                        const Core::Vec3 sample = SampleCubeMapLevel(source, lightDir);
                        sum.x += sample.x * ndl;
                        sum.y += sample.y * ndl;
                        sum.z += sample.z * ndl;
                        totalWeight += ndl;
                    }
                    Core::Vec3 result = SampleCubeMapLevel(source, reflectDir);
                    if (totalWeight > 0.0f) {
                        result = {sum.x / totalWeight, sum.y / totalWeight, sum.z / totalWeight};
                    }
                    level.texels[(static_cast<std::size_t>(face) * size + y) * size + x] = result;
                }
            }
        }
        cube.levels.push_back(std::move(level));
    }
    return cube;
}

// 生成済みの環境マップ一式。
struct EnvironmentMaps {
    CubeMapData irradiance;  // 拡散用（法線方向でサンプル）
    CubeMapData prefiltered; // 鏡面用（反射方向と粗さでサンプル）

    bool IsValid() const { return irradiance.IsValid() && prefiltered.IsValid(); }
};

// 空の設定から環境マップ一式を生成する。panorama が有効な場合は
// パノラマ画像、そうでなければグラデーションを環境の源にする。
inline EnvironmentMaps GenerateEnvironmentMaps(const SkySettings& sky,
                                               const PanoramaPixels* panorama) {
    const CubeMapLevel source = BuildEnvironmentSourceCube(sky, panorama);
    EnvironmentMaps maps;
    maps.irradiance = GenerateIrradianceCube(source);
    maps.prefiltered = GeneratePrefilteredCube(source);
    return maps;
}

// 環境マップ生成の要否を決める指紋。スカイ設定のうち環境の見た目に
// 影響するものだけを含める（太陽は環境へ入れないため含めない）。
struct IblFingerprint {
    bool usePanorama = false;
    std::string panoramaPath;
    Core::Color zenithColor{};
    Core::Color horizonColor{};
    Core::Color groundColor{};
    float gradientExponent = 0.6f;

    bool operator==(const IblFingerprint& other) const {
        return usePanorama == other.usePanorama && panoramaPath == other.panoramaPath &&
               zenithColor.r == other.zenithColor.r && zenithColor.g == other.zenithColor.g &&
               zenithColor.b == other.zenithColor.b &&
               horizonColor.r == other.horizonColor.r &&
               horizonColor.g == other.horizonColor.g &&
               horizonColor.b == other.horizonColor.b &&
               groundColor.r == other.groundColor.r && groundColor.g == other.groundColor.g &&
               groundColor.b == other.groundColor.b &&
               gradientExponent == other.gradientExponent;
    }
    bool operator!=(const IblFingerprint& other) const { return !(*this == other); }
};

// 現在のスカイ設定とパノラマ読み込み状態から指紋を作る。
// パノラマ指定でも読み込みが終わっていない間はグラデーションの指紋に
// なり、読み込み完了で指紋が変わって再生成される。
// 色は環境サンプルで実際に効く範囲（SkySrgbToLinear が丸める0〜4）へ
// 先に寄せる。生の値を比べると、非有限成分がある場合に NaN != NaN で
// 同一設定でも毎回不一致になり、毎フレーム再生成してしまう。
inline IblFingerprint MakeIblFingerprint(const SkySettings& sky, bool panoramaReady) {
    IblFingerprint fingerprint;
    fingerprint.usePanorama = sky.useTexture && !sky.texturePath.empty() && panoramaReady;
    if (fingerprint.usePanorama) {
        fingerprint.panoramaPath = sky.texturePath;
        return fingerprint;
    }
    const auto sanitizeColor = [](const Core::Color& color) {
        return Core::Color{SkyClampFinite(color.r, 0.0f, 4.0f, 0.0f),
                           SkyClampFinite(color.g, 0.0f, 4.0f, 0.0f),
                           SkyClampFinite(color.b, 0.0f, 4.0f, 0.0f), color.a};
    };
    fingerprint.zenithColor = sanitizeColor(sky.zenithColor);
    fingerprint.horizonColor = sanitizeColor(sky.horizonColor);
    fingerprint.groundColor = sanitizeColor(sky.groundColor);
    fingerprint.gradientExponent = SkyClampFinite(sky.gradientExponent, 0.05f, 8.0f, 0.6f);
    return fingerprint;
}

// 環境マップ再生成のタイミングを決めるゲート。
// スカイ色のスライダードラッグ中は指紋が毎フレーム変わるため、そのたびに
// 生成するとメインスレッドを数百ms占有して操作が固まってしまう。
// 使えるマップがある間は、指紋が安定するか上限回数に達するまで生成を
// 先送りし、それまでは古いマップで描き続ける。
struct IblRegenerationGate {
    // 指紋がこの回数連続で変わらなければ生成する（Scene/Game両ビューの
    // 呼び出し回数で数えるため、実フレームではその半分程度になる）。
    static constexpr int kStableCalls = 4;
    // 変化し続けてもこの回数で生成する（古い照明のまま止まらないため）。
    static constexpr int kMaxWaitCalls = 120;

    IblFingerprint pending;
    bool hasPending = false;
    int stableCalls = 0;
    int waitCalls = 0;

    // 生成すべきなら true。hasUsableMaps が false の初回は即時生成する。
    bool ShouldRegenerateNow(const IblFingerprint& fingerprint, bool hasUsableMaps) {
        if (!hasUsableMaps) {
            Reset();
            return true;
        }
        if (!hasPending) {
            pending = fingerprint;
            hasPending = true;
            stableCalls = 0;
            waitCalls = 0;
            return false;
        }
        ++waitCalls;
        if (fingerprint == pending) {
            ++stableCalls;
        } else {
            pending = fingerprint;
            stableCalls = 0;
        }
        if (stableCalls >= kStableCalls || waitCalls >= kMaxWaitCalls) {
            Reset();
            return true;
        }
        return false;
    }

    void Reset() {
        hasPending = false;
        stableCalls = 0;
        waitCalls = 0;
    }
};

// 失敗した処理の再試行を遅らせるクールダウン。
// 失敗直後は再試行せず（ログ連発と無駄な確保試行を防ぐ）、回数が
// 経過したら再試行を許す（一時的な確保失敗で恒久無効化しないため）。
struct RetryCooldown {
    int remaining = 0;

    void Arm(int calls) { remaining = calls > 0 ? calls : 0; }
    // 1回進め、再試行してよければ true を返す。
    bool TickAndShouldRetry() {
        if (remaining <= 0) {
            return true;
        }
        return --remaining == 0;
    }
    void Reset() { remaining = 0; }
};

// 従来の半球環境光（シェーダの従来経路と同じ式・定数）。
inline Core::Vec3 LegacyAmbientLight(Core::Vec3 normal, float ambientStrength) {
    const Core::Vec3 skyColor{0.50f, 0.58f, 0.72f};
    const Core::Vec3 groundColor{0.28f, 0.22f, 0.18f};
    const float t = std::clamp(normal.y * 0.5f + 0.5f, 0.0f, 1.0f);
    const float scale = ambientStrength * 0.6f;
    return {(groundColor.x + (skyColor.x - groundColor.x) * t) * scale,
            (groundColor.y + (skyColor.y - groundColor.y) * t) * scale,
            (groundColor.z + (skyColor.z - groundColor.z) * t) * scale};
}

// 従来方式の環境光（拡散＋簡易鏡面）。シェーダの従来経路と同じ式。
// ambientOcclusion はAO係数（1: 遮蔽なし）で、環境光へ乗算される。
inline Core::Vec3 ComputeAmbientLegacy(Core::Vec3 normal, Core::Vec3 albedo, float roughness,
                                       float metallic, float ambientStrength,
                                       float ambientOcclusion = 1.0f) {
    const Core::Vec3 ambientLight = LegacyAmbientLight(normal, ambientStrength);
    const Core::Vec3 f0{0.04f * (1.0f - metallic) + albedo.x * metallic,
                        0.04f * (1.0f - metallic) + albedo.y * metallic,
                        0.04f * (1.0f - metallic) + albedo.z * metallic};
    const float diffuseScale = 1.0f - metallic * 0.7f;
    const float specularScale = (1.0f - roughness) * 0.5f;
    const float ao = std::isfinite(ambientOcclusion)
                         ? std::clamp(ambientOcclusion, 0.0f, 1.0f)
                         : 1.0f;
    return {(albedo.x * ambientLight.x * diffuseScale + f0.x * ambientLight.x * specularScale) * ao,
            (albedo.y * ambientLight.y * diffuseScale + f0.y * ambientLight.y * specularScale) * ao,
            (albedo.z * ambientLight.z * diffuseScale + f0.z * ambientLight.z * specularScale) * ao};
}

// IBL方式の環境光（拡散放射照度＋事前フィルタ済み鏡面反射）。
// シェーダのIBL経路と同じ式。normal / viewDir は正規化済みであること。
inline Core::Vec3 ComputeAmbientIbl(Core::Vec3 normal, Core::Vec3 viewDir, Core::Vec3 albedo,
                                    float roughness, float metallic,
                                    const EnvironmentMaps& maps, float ambientStrength,
                                    float iblIntensity, float ambientOcclusion = 1.0f) {
    const Core::Vec3 irradiance = SampleCubeMap(maps.irradiance, normal, 0.0f);
    const float ndv = std::clamp(Core::Vec3Dot(normal, viewDir), 0.0f, 1.0f);
    const Core::Vec3 reflectDir = normal * (2.0f * ndv) - viewDir;
    const float maxMip = maps.prefiltered.levels.empty()
                             ? 0.0f
                             : static_cast<float>(maps.prefiltered.levels.size() - 1);
    const Core::Vec3 envSpecular =
        SampleCubeMap(maps.prefiltered, reflectDir, roughness * maxMip);
    const Core::Vec3 f0{0.04f * (1.0f - metallic) + albedo.x * metallic,
                        0.04f * (1.0f - metallic) + albedo.y * metallic,
                        0.04f * (1.0f - metallic) + albedo.z * metallic};
    const float fresnelPow = std::pow(1.0f - ndv, 5.0f);
    const Core::Vec3 fresnel{f0.x + (1.0f - f0.x) * fresnelPow,
                             f0.y + (1.0f - f0.y) * fresnelPow,
                             f0.z + (1.0f - f0.z) * fresnelPow};
    // 粗い面ほど環境反射は弱まる（事前フィルタのぼけと合わせた近似）。
    const float specularScale = 1.0f - roughness * 0.35f;
    const float diffuseScale = 1.0f - metallic;
    const float ao = std::isfinite(ambientOcclusion)
                         ? std::clamp(ambientOcclusion, 0.0f, 1.0f)
                         : 1.0f;
    const float scale = ambientStrength * iblIntensity * ao;
    return {(albedo.x * irradiance.x * diffuseScale +
             envSpecular.x * fresnel.x * specularScale) *
                scale,
            (albedo.y * irradiance.y * diffuseScale +
             envSpecular.y * fresnel.y * specularScale) *
                scale,
            (albedo.z * irradiance.z * diffuseScale +
             envSpecular.z * fresnel.z * specularScale) *
                scale};
}

// 環境光の最終値。IBL無効・強さ0・マップ未生成の場合は従来方式になる。
inline Core::Vec3 ComputeAmbient(Core::Vec3 normal, Core::Vec3 viewDir, Core::Vec3 albedo,
                                 float roughness, float metallic, const IblSettings& settings,
                                 const EnvironmentMaps* maps, float ambientStrength,
                                 float ambientOcclusion = 1.0f) {
    IblSettings clamped = settings;
    ClampIblSettings(clamped);
    if (clamped.enabled && clamped.intensity > 0.0f && maps != nullptr && maps->IsValid()) {
        return ComputeAmbientIbl(normal, viewDir, albedo, roughness, metallic, *maps,
                                 ambientStrength, clamped.intensity, ambientOcclusion);
    }
    return ComputeAmbientLegacy(normal, albedo, roughness, metallic, ambientStrength,
                                ambientOcclusion);
}

// float を half（16ビット浮動小数点）へ変換する（GPUアップロード用）。
inline std::uint16_t FloatToHalf(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    std::int32_t exponent = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 112;
    std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent >= 31) {
        // 無限大・NaN・溢れは最大有限値へ寄せる（環境色は有限前提）。
        return static_cast<std::uint16_t>(sign | 0x7BFFu);
    }
    if (exponent <= 0) {
        if (exponent < -10) {
            return static_cast<std::uint16_t>(sign);
        }
        mantissa |= 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t>(14 - exponent);
        std::uint32_t halfMantissa = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u) {
            ++halfMantissa;
        }
        return static_cast<std::uint16_t>(sign | halfMantissa);
    }
    if (mantissa & 0x1000u) {
        mantissa += 0x2000u;
        if (mantissa & 0x800000u) {
            mantissa = 0;
            ++exponent;
            if (exponent >= 31) {
                return static_cast<std::uint16_t>(sign | 0x7BFFu);
            }
        }
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10) |
                                      (mantissa >> 13));
}

// キューブマップのGPUアップロード用 half データ（全ミップ・全面分）。
// アップロード前に確保と変換をすべて済ませるための保持領域であり、
// SceneRenderer はこれを UpdateSubresource で送るだけにする。
struct CubeHalfUploadData {
    struct Subresource {
        std::uint32_t levelIndex = 0;
        std::uint32_t face = 0;
        std::uint32_t size = 0;
        // RGBA half（1テクセル8バイト、行ピッチは size*8）。
        std::vector<std::uint16_t> halfPixels;
    };
    std::vector<Subresource> subresources;

    bool IsValid() const { return !subresources.empty(); }
};

// キューブマップ全段・全面分の half データを先に確保・変換する。
// 変換途中で失敗（確保失敗の例外を含む）しても out は空のままになる
// ため、呼び出し側は「確保がすべて済んでからアップロードする」順序を
// 保てる。アップロードと変換を交互に行うと、後段の確保失敗で
// 新旧が混ざったマップが残ってしまう。
inline bool PrepareCubeHalfUploadData(const CubeMapData& cube, CubeHalfUploadData& out) {
    out = CubeHalfUploadData{};
    if (!cube.IsValid()) {
        return false;
    }
    // 全段の妥当性を変換前に確認する（CubeMapData::IsValid は先頭段しか
    // 見ないため、後段が壊れたデータで途中まで変換しない）。
    for (const CubeMapLevel& level : cube.levels) {
        if (!level.IsValid()) {
            return false;
        }
    }
    CubeHalfUploadData prepared;
    prepared.subresources.reserve(cube.levels.size() * 6);
    const std::uint32_t levelCount = static_cast<std::uint32_t>(cube.levels.size());
    for (std::uint32_t levelIndex = 0; levelIndex < levelCount; ++levelIndex) {
        const CubeMapLevel& level = cube.levels[levelIndex];
        for (std::uint32_t face = 0; face < 6; ++face) {
            CubeHalfUploadData::Subresource subresource;
            subresource.levelIndex = levelIndex;
            subresource.face = face;
            subresource.size = level.size;
            subresource.halfPixels.resize(static_cast<std::size_t>(level.size) * level.size *
                                          4);
            for (std::uint32_t y = 0; y < level.size; ++y) {
                for (std::uint32_t x = 0; x < level.size; ++x) {
                    const Core::Vec3 color =
                        level.Texel(static_cast<int>(face), x, y);
                    std::uint16_t* dst =
                        &subresource.halfPixels[(static_cast<std::size_t>(y) * level.size + x) *
                                                4];
                    dst[0] = FloatToHalf(color.x);
                    dst[1] = FloatToHalf(color.y);
                    dst[2] = FloatToHalf(color.z);
                    dst[3] = FloatToHalf(1.0f);
                }
            }
            prepared.subresources.push_back(std::move(subresource));
        }
    }
    out = std::move(prepared);
    return true;
}

} // namespace MuDX::Engine
