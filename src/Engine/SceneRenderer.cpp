#include "SceneRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <tuple>
#include <vector>

#include "../Core/AssetPath.h"
#include "../Core/Log.h"
#include "../Core/Math.h"
#include "../Core/ThumbnailMath.h"
#include "ModelLoader.h"
#include "PostProcessMath.h"

namespace MuDX::Engine {

namespace {

struct Vertex {
    Core::Vec3 position;
    Core::Vec3 normal;
    Core::Vec2 uv;
    Core::Color color;
    std::uint32_t boneIndices[4] = {0, 0, 0, 0};
    float boneWeights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    Core::Vec3 tangent{1.0f, 0.0f, 0.0f}; // 法線マップ用の接線（UVのU方向）
    float tangentSign = 1.0f;             // 従法線の向き（±1）
};

// ブレンドシェイプのGPU用エントリ（HLSL側の MorphEntry とレイアウト一致）。
struct MorphEntryGpu {
    std::uint32_t channel;
    float positionOffset[3];
    float normalOffset[3];
    float padding;
};

// ブレンドシェイプの頂点ごとの範囲（HLSL側の uint2 と一致）。
struct MorphRangeGpu {
    std::uint32_t start;
    std::uint32_t count;
};

constexpr const char* kShaderSource = R"(
cbuffer Scene : register(b0)
{
    row_major float4x4 mvp;
    row_major float4x4 world;
    row_major float4x4 view;
    row_major float4x4 projection;
    row_major float4x4 shadowViewProjection;
    float4 tint;
    float4 lightDirection;
    float4 lightColor;
    float4 shadowParams; // x: 強さ、y: 1テクセル分のUV、z: 深度バイアス、w: 法線バイアス
    float uvRepeat;
    float alphaCutout;
    float solidColor;
    float outlineThickness;
    float2 viewportSize;
    float2 outlineOffset;
    float skinningEnabled;
    float morphEnabled;
    float2 skinningPadding;
    float4 cameraPosition; // xyz: カメラのワールド位置
    float4 materialParams; // x: 粗さ、y: 金属感、z: 法線マップの強さ、w: 法線マップ有効
    float4 ambientParams;  // x: 半球環境光の強さ、y: リムライトの強さ、z: AOの強さ、w: 法線がBC5（Z再構成）
    float4 morphWeights[128];
    float4 postParams; // x: HDR出力（1でリニア色のまま出す）
    float4 iblParams;  // x: IBL有効、y: IBLの強さ、z: 鏡面用マップの最大ミップ
    float4 emissiveParams;       // rgb: サブメッシュ発光（リニア色×強さ）、w: 発光テクスチャ有効
    float4 entityEmissiveParams; // rgb: エンティティ発光（リニア色×強さ）、w: 発光テクスチャ有効
    float4 fogColor;  // rgb: フォグ色（リニア）、w: フォグ有効（1で有効）
    float4 fogParams; // x: 開始距離、y: 終了距離、z: 密度、w: 方式（0: 線形、1: 指数）
    float4 clusterParams;      // x: タイルX数、y: タイルY数、z: 深度スライス数、w: 平行投影
    float4 clusterDepthParams; // x: 近平面、y: 遠平面、z: 対数分割の倍率、w: 対数分割の偏り
    float4 directionalParams;  // x: 主方向性ライトが影を持つ、y: 追加方向性ライト数、z: 局所ライト数、w: クラスタ評価有効
    float4 shadowDepthParams;  // 深度パス用。x: 深度方式（1で線形深度）、y: range
    float4 shadowLightPosition; // 深度パス用。xyz: ポイントライト位置
};

// Forward+ のライトデータ（SceneRenderer.h の Gpu* 構造体とレイアウト一致）。
struct LocalLight
{
    float4 positionRange;     // xyz: 位置、w: range
    float4 colorType;         // rgb: リニア色×強さ、w: 種類（1: ポイント、2: スポット）
    float4 directionCosOuter; // xyz: スポットの進行方向、w: 外側半角のcos
    float4 spotShadow;        // x: 内側半角のcos、y: 影データ添字（-1: なし）
};
struct DirectionalLight
{
    float4 directionIntensity; // xyz: 光源への方向、w: 強さ
    float4 colorShadow;        // rgb: 色（表示用sRGB）、w: 影を持つ（1で有効）
};
struct ShadowLight
{
    row_major float4x4 viewProjection;
    float4 params;        // x: 影の強さ、y: 1テクセル分のUV、z: 深度バイアス、w: 法線バイアス
    float4 positionRange; // xyz: ライト位置、w: range（ポイント影用）
    float4 kindIndex;     // x: 種類（0: スポット、1: ポイント）、y: テクスチャ添字、z: 解像度
};
StructuredBuffer<LocalLight> localLights : register(t14);
StructuredBuffer<uint2> clusterRanges : register(t15);
StructuredBuffer<uint> clusterLightIndices : register(t16);
Texture2DArray<float> spotShadowMaps : register(t17);
TextureCubeArray<float> pointShadowMaps : register(t18);
StructuredBuffer<ShadowLight> shadowLights : register(t19);
StructuredBuffer<DirectionalLight> directionalLights : register(t20);

Texture2D meshTexture : register(t0);
SamplerState meshSampler : register(s0);
Texture2D<float> shadowMap : register(t5);
SamplerComparisonState shadowSampler : register(s1);
Texture2D normalTexture : register(t6);
Texture2D roughnessTexture : register(t7);
Texture2D metallicTexture : register(t8);
// スカイから生成した環境マップ（IBL用）。
TextureCube irradianceMap : register(t9);
TextureCube prefilteredMap : register(t10);
SamplerState iblSampler : register(s2);
// 発光テクスチャ（sRGBビューで読むためリニア変換済み）。
Texture2D emissiveTexture : register(t11);
Texture2D entityEmissiveTexture : register(t12);
// AO（環境遮蔽）テクスチャ。R成分を使う（未設定時は白で遮蔽なし）。
Texture2D ambientOcclusionTexture : register(t13);

// sRGB（表示用）からリニアへ変換する。拡散テクスチャはsRGBビューで読むため
// ハードウェア変換済みであり、ここでは色定数（頂点色・ティント・ライト色）へ使う。
float3 SrgbToLinear(float3 c)
{
    float3 lo = c / 12.92f;
    float3 hi = pow(max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
    return lerp(hi, lo, step(c, 0.04045f));
}

// リニアからsRGB（表示用）へ変換する。描画先はUNORMのためシェーダで変換する。
float3 LinearToSrgb(float3 c)
{
    c = clamp(c, 0.0f, 1.0f);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return lerp(hi, lo, step(c, 0.0031308f));
}

// ボーン行列は float4 の行として渡す（1ボーン=4行）。
StructuredBuffer<float4> bonePalette : register(t1);
StructuredBuffer<float4> boneNormalPalette : register(t2);
struct MorphEntry
{
    uint channel;
    float3 positionOffset;
    float3 normalOffset;
    float padding;
};
StructuredBuffer<MorphEntry> morphEntries : register(t3);
StructuredBuffer<uint2> morphRanges : register(t4);

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
    uint4 boneIndices : BLENDINDICES;
    float4 boneWeights : BLENDWEIGHT;
    float4 tangent : TANGENT; // xyz: 接線、w: 従法線の向き（±1）
    uint vertexId : SV_VertexID;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
    float3 worldPosition : TEXCOORD1;
    float4 tangent : TANGENT;
};

// ボーンパレットで位置を変形する（行ベクトル方式）。
float3 SkinPosition(float3 pos, uint4 indices, float4 weights)
{
    float3 result = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        uint bone = indices[i] * 4;
        float3 p = pos.x * bonePalette[bone].xyz + pos.y * bonePalette[bone + 1].xyz +
                   pos.z * bonePalette[bone + 2].xyz + bonePalette[bone + 3].xyz;
        result += p * weights[i];
    }
    return result;
}

// 法線用パレットで法線を変形する。
float3 SkinNormal(float3 normal, uint4 indices, float4 weights)
{
    float3 result = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        uint bone = indices[i] * 4;
        float3 n = normal.x * boneNormalPalette[bone].xyz +
                   normal.y * boneNormalPalette[bone + 1].xyz +
                   normal.z * boneNormalPalette[bone + 2].xyz;
        result += n * weights[i];
    }
    return result;
}

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    float3 pos = input.position;
    float3 normal = input.normal;
    if (morphEnabled > 0.5f) {
        // ブレンドシェイプ: 頂点ごとのオフセットをウェイト付きで加算する。
        uint2 range = morphRanges[input.vertexId];
        for (uint i = 0; i < range.y; ++i) {
            MorphEntry entry = morphEntries[range.x + i];
            float w = morphWeights[entry.channel >> 2][entry.channel & 3];
            pos += entry.positionOffset * w;
            normal += entry.normalOffset * w;
        }
    }
    float3 tangent = input.tangent.xyz;
    if (skinningEnabled > 0.5f) {
        float weightSum = dot(input.boneWeights, float4(1.0f, 1.0f, 1.0f, 1.0f));
        if (weightSum > 0.001f) {
            pos = SkinPosition(pos, input.boneIndices, input.boneWeights);
            normal = SkinNormal(normal, input.boneIndices, input.boneWeights);
            tangent = SkinNormal(tangent, input.boneIndices, input.boneWeights);
        }
    }
    output.position = mul(float4(pos, 1.0f), mvp);
    output.worldPosition = mul(float4(pos, 1.0f), world).xyz;
    output.normal = mul(normal, (float3x3)world);
    output.tangent = float4(mul(tangent, (float3x3)world), input.tangent.w);
    if (outlineThickness > 0.0f) {
        // 選択輪郭: 画面上で一定ピクセルだけずらして描く（複数方向に描いて
        // シルエットを膨らませる）。法線方向への膨らませと違い、平面や
        // カメラ正面を向いた面でも輪郭が欠けない。
        output.position.xy += outlineOffset * output.position.w;
    }
    output.uv = input.uv * uvRepeat;
    output.color = input.color;
    return output;
}

// シャドウマップから影係数を求める（1: 影なし、0: 完全に影）。
// PCF 3x3で境界を柔らかくし、法線バイアスと傾きに応じた深度バイアスで
// シャドウアクネを抑える。影の範囲外は影なしとして扱う。
// lightDir は影を持つ方向性ライトへの方向（バイアスの傾き補正用）。
float ComputeShadowFactor(float3 worldPosition, float3 normal, float3 lightDir)
{
    if (shadowParams.x <= 0.0f) {
        return 1.0f;
    }
    float3 biasedPosition = worldPosition + normal * shadowParams.w;
    float4 shadowClip = mul(float4(biasedPosition, 1.0f), shadowViewProjection);
    if (shadowClip.w <= 0.0f) {
        return 1.0f;
    }
    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    float2 shadowUv = float2(shadowNdc.x * 0.5f + 0.5f, 0.5f - shadowNdc.y * 0.5f);
    if (shadowUv.x < 0.0f || shadowUv.x > 1.0f || shadowUv.y < 0.0f || shadowUv.y > 1.0f ||
        shadowNdc.z < 0.0f || shadowNdc.z > 1.0f) {
        return 1.0f;
    }
    float dotNL = saturate(dot(normal, lightDir));
    float bias = shadowParams.z * (1.0f + 3.0f * (1.0f - dotNL));
    float receiverDepth = shadowNdc.z - bias;
    float lit = 0.0f;
    [unroll]
    for (int offsetY = -1; offsetY <= 1; ++offsetY) {
        [unroll]
        for (int offsetX = -1; offsetX <= 1; ++offsetX) {
            lit += shadowMap.SampleCmpLevelZero(
                shadowSampler, shadowUv + float2(offsetX, offsetY) * shadowParams.y,
                receiverDepth);
        }
    }
    lit /= 9.0f;
    return lerp(1.0f, lit, shadowParams.x);
}

// スポットライトの影係数（透視シャドウマップ、PCF 3x3）。
float ComputeSpotShadowFactor(ShadowLight shadow, float3 worldPosition, float3 normal,
                              float3 lightDir)
{
    float3 biasedPosition = worldPosition + normal * shadow.params.w;
    float4 shadowClip = mul(float4(biasedPosition, 1.0f), shadow.viewProjection);
    if (shadowClip.w <= 0.0f) {
        return 1.0f;
    }
    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    float2 shadowUv = float2(shadowNdc.x * 0.5f + 0.5f, 0.5f - shadowNdc.y * 0.5f);
    if (shadowUv.x < 0.0f || shadowUv.x > 1.0f || shadowUv.y < 0.0f || shadowUv.y > 1.0f ||
        shadowNdc.z < 0.0f || shadowNdc.z > 1.0f) {
        return 1.0f;
    }
    float dotNL = saturate(dot(normal, lightDir));
    float bias = shadow.params.z * (1.0f + 3.0f * (1.0f - dotNL));
    float receiverDepth = shadowNdc.z - bias;
    float lit = 0.0f;
    [unroll]
    for (int offsetY = -1; offsetY <= 1; ++offsetY) {
        [unroll]
        for (int offsetX = -1; offsetX <= 1; ++offsetX) {
            lit += spotShadowMaps.SampleCmpLevelZero(
                shadowSampler,
                float3(shadowUv + float2(offsetX, offsetY) * shadow.params.y,
                       shadow.kindIndex.y),
                receiverDepth);
        }
    }
    lit /= 9.0f;
    return lerp(1.0f, lit, shadow.params.x);
}

// ポイントライトの影係数（キューブマップ、線形深度、PCF 3x3）。
// 深度は距離÷rangeで書かれているため、参照深度も同じ式で求める。
float ComputePointShadowFactor(ShadowLight shadow, float3 worldPosition, float3 normal,
                               float3 lightDir)
{
    float3 biasedPosition = worldPosition + normal * shadow.params.w;
    float3 toFragment = biasedPosition - shadow.positionRange.xyz;
    float biasedDist = length(toFragment);
    if (biasedDist <= 1e-4f) {
        return 1.0f;
    }
    float3 dir = toFragment / biasedDist;
    float dotNL = saturate(dot(normal, lightDir));
    float bias = shadow.params.z * (1.0f + 3.0f * (1.0f - dotNL));
    float receiverDepth = biasedDist / max(shadow.positionRange.w, 1e-4f) - bias;
    // 方向に直交する基底でPCFのずらし方向を作る。
    float3 upCandidate = abs(dir.y) > 0.95f ? float3(1.0f, 0.0f, 0.0f)
                                            : float3(0.0f, 1.0f, 0.0f);
    float3 tangent = normalize(cross(upCandidate, dir));
    float3 bitangent = cross(dir, tangent);
    float texel = shadow.params.y * 2.0f; // 面の広がり（-1..1）に対する1テクセル
    float lit = 0.0f;
    [unroll]
    for (int offsetY = -1; offsetY <= 1; ++offsetY) {
        [unroll]
        for (int offsetX = -1; offsetX <= 1; ++offsetX) {
            float3 sampleDir = normalize(dir + (tangent * offsetX + bitangent * offsetY) *
                                               texel);
            lit += pointShadowMaps.SampleCmpLevelZero(
                shadowSampler, float4(sampleDir, shadow.kindIndex.y), receiverDepth);
        }
    }
    lit /= 9.0f;
    return lerp(1.0f, lit, shadow.params.x);
}

// 局所ライトの距離減衰（ShadingMath.h の ComputeDistanceAttenuation と同じ式）。
float ComputeDistanceAttenuation(float distance, float range)
{
    if (range <= 0.0f || distance >= range) {
        return 0.0f;
    }
    float ratio = distance / range;
    float ratio2 = ratio * ratio;
    float window = saturate(1.0f - ratio2 * ratio2);
    return window * window / max(distance * distance, 1.0f);
}

// スポットライトの円錐減衰（ShadingMath.h の ComputeSpotAttenuation と同じ式）。
float ComputeSpotAttenuation(float cosAngle, float cosInner, float cosOuter)
{
    if (cosOuter >= cosInner) {
        return cosAngle >= cosInner ? 1.0f : 0.0f;
    }
    float t = saturate((cosAngle - cosOuter) / (cosInner - cosOuter));
    return t * t * (3.0f - 2.0f * t);
}

// ピクセル位置とワールド座標からクラスタ番号を求める
// （LightMath.h の ClusterIndexForPixel と同じ式）。
uint ComputeClusterIndex(float3 worldPosition, float2 pixelPosition)
{
    float viewZ = mul(float4(worldPosition, 1.0f), view).z;
    uint tilesX = uint(clusterParams.x);
    uint tilesY = uint(clusterParams.y);
    uint tileX = min(uint(max(pixelPosition.x, 0.0f) / 16.0f), tilesX - 1);
    uint tileY = min(uint(max(pixelPosition.y, 0.0f) / 16.0f), tilesY - 1);
    float sliceF;
    if (clusterParams.w > 0.5f) {
        sliceF = (viewZ - clusterDepthParams.x) /
                 max(clusterDepthParams.y - clusterDepthParams.x, 1e-4f) * clusterParams.z;
    } else {
        sliceF = log(max(viewZ, clusterDepthParams.x)) * clusterDepthParams.z +
                 clusterDepthParams.w;
    }
    uint slice = uint(clamp(sliceF, 0.0f, clusterParams.z - 1.0f));
    return (slice * tilesY + tileY) * tilesX + tileX;
}

// GGX鏡面反射（ShadingMath.hのCPU実装と同じ式）。
float3 GgxSpecular(float3 normal, float3 lightDir, float3 viewDir, float roughness,
                   float metallic, float3 albedo, float ndl)
{
    float3 halfVec = normalize(lightDir + viewDir);
    float ndv = saturate(dot(normal, viewDir));
    float ndh = saturate(dot(normal, halfVec));
    float vdh = saturate(dot(viewDir, halfVec));
    float alpha = roughness * roughness;
    float alpha2 = alpha * alpha;
    float denom = ndh * ndh * (alpha2 - 1.0f) + 1.0f;
    float distribution = alpha2 / (3.14159265f * denom * denom + 1e-8f);
    float k = (roughness + 1.0f) * (roughness + 1.0f) * 0.125f;
    float geometryV = ndv / (ndv * (1.0f - k) + k + 1e-8f);
    float geometryL = ndl / (ndl * (1.0f - k) + k + 1e-8f);
    float3 f0 = 0.04f * (1.0f - metallic) + albedo * metallic;
    float3 fresnel = f0 + (1.0f - f0) * pow(1.0f - vdh, 5.0f);
    return fresnel * (distribution * geometryV * geometryL * ndl / (4.0f * ndv * ndl + 1e-4f));
}

// 距離フォグの係数（FogMath.h の ComputeFogFactor と同じ式）。
// 距離はビュー空間のZ（視点深度）を使うため、平行投影でも深度で効く。
float ComputeFogFactor(float viewDepth)
{
    if (fogParams.w > 0.5f) {
        // 指数方式: 1-exp(-密度×深度)
        return saturate(1.0f - exp(-fogParams.z * max(viewDepth, 0.0f)));
    }
    // 線形方式: 開始距離で0、終了距離で1
    float range = max(fogParams.y - fogParams.x, 0.01f);
    return saturate((viewDepth - fogParams.x) / range);
}

float4 PSMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_TARGET
{
    float4 texColor = meshTexture.Sample(meshSampler, input.uv);
    // alphaCutout: 0=切り抜きなし、1=discard方式（MSAA無効時）、
    // 2=AlphaToCoverage方式（MSAA有効時）。方式2ではdiscardせず、
    // 出力アルファをテクスチャアルファのみにして被覆率へ変換する
    // （色アルファを混ぜると髪などが網点化・消失してしまう）。
    if (alphaCutout > 0.5f && alphaCutout < 1.5f && texColor.a < 0.5f) {
        discard; // 輪郭描画でも切り抜きを効かせ、髪カード等の形に合わせる
    }
    if (solidColor > 0.5f) {
        // 輪郭線は単色。方式2では被覆率が本体と一致するよう
        // テクスチャアルファをそのまま出す（方式1ではdiscard済みで不透明）。
        return float4(tint.rgb, alphaCutout > 1.5f ? texColor.a : 1.0f);
    }
    float3 normal = normalize(input.normal);
    if (!isFrontFace) {
        normal = -normal; // 両面描画時に裏面の法線を反転する
    }
    if (materialParams.w > 0.5f) {
        // 法線マップ: 接空間法線でワールド法線を傾ける。
        float3 tangent = normalize(input.tangent.xyz - normal * dot(normal, input.tangent.xyz));
        float3 bitangent = cross(normal, tangent) * input.tangent.w;
        float3 tsNormal = normalTexture.Sample(meshSampler, input.uv).xyz * 2.0f - 1.0f;
        if (ambientParams.w > 0.5f) {
            // BC5法線はXYだけを持つため、Z成分を再構成する。
            tsNormal.z = sqrt(saturate(1.0f - dot(tsNormal.xy, tsNormal.xy)));
        }
        tsNormal.xy *= materialParams.z;
        normal = normalize(tangent * tsNormal.x + bitangent * tsNormal.y + normal * tsNormal.z);
    }
    // PBRテクスチャのチャンネル規約: 粗さはG成分、金属度はB成分、AOはR成分。
    // グレースケール単体でもORMパック（R:AO、G:粗さ、B:金属度）でも働く。
    // ShadingMath.h の ComputeRoughnessFactor 等と同じ式。
    float roughness = clamp(materialParams.x * roughnessTexture.Sample(meshSampler, input.uv).g,
                            0.05f, 1.0f);
    float metallic = clamp(materialParams.y * metallicTexture.Sample(meshSampler, input.uv).b,
                           0.0f, 1.0f);
    // AOは環境光にだけ掛ける（直接光とリムライトには掛けない）。
    float aoFactor = 1.0f - ambientParams.z *
                                (1.0f - ambientOcclusionTexture.Sample(meshSampler, input.uv).r);
    // ライティングはリニア空間で行う。拡散テクスチャはsRGBビューで変換済み。
    float3 albedo = texColor.rgb * SrgbToLinear(input.color.rgb) * SrgbToLinear(tint.rgb);
    float3 lightDir = normalize(lightDirection.xyz);
    float3 viewDir = normalize(cameraPosition.xyz - input.worldPosition);
    float ndl = saturate(dot(normal, lightDir));
    // 方向性ライトの影は影を持つライトの寄与にだけ掛ける
    // （主方向性ライトが影を持つ場合は directionalParams.x が立つ）。
    float shadowFactor = ComputeShadowFactor(input.worldPosition, normal, lightDir);
    float3 lightLinear = SrgbToLinear(lightColor.rgb) * lightDirection.w;
    float3 specular = GgxSpecular(normal, lightDir, viewDir, roughness, metallic, albedo, ndl);
    float primaryShadow = directionalParams.x > 0.5f ? shadowFactor : 1.0f;
    float3 direct =
        lightLinear * (albedo * ndl * (1.0f - metallic) + specular) * primaryShadow;
    // 追加の方向性ライト（主方向性ライト以外）。
    for (uint dirIndex = 0; dirIndex < uint(directionalParams.y); ++dirIndex) {
        DirectionalLight dirLight = directionalLights[dirIndex];
        float3 dirLightDir = normalize(dirLight.directionIntensity.xyz);
        float dirNdl = saturate(dot(normal, dirLightDir));
        if (dirNdl <= 0.0f) {
            continue;
        }
        float dirShadow = dirLight.colorShadow.w > 0.5f
                              ? ComputeShadowFactor(input.worldPosition, normal, dirLightDir)
                              : 1.0f;
        float3 dirSpecular =
            GgxSpecular(normal, dirLightDir, viewDir, roughness, metallic, albedo, dirNdl);
        direct += SrgbToLinear(dirLight.colorShadow.rgb) * dirLight.directionIntensity.w *
                  (albedo * dirNdl * (1.0f - metallic) + dirSpecular) * dirShadow;
    }
    // 局所ライト（Forward+）: 自分のクラスタの一覧だけを評価する。
    if (directionalParams.w > 0.5f) {
        uint clusterIndex = ComputeClusterIndex(input.worldPosition, input.position.xy);
        uint2 clusterRange = clusterRanges[clusterIndex];
        for (uint localIndex = 0; localIndex < clusterRange.y; ++localIndex) {
            LocalLight localLight = localLights[clusterLightIndices[clusterRange.x + localIndex]];
            float3 toLight = localLight.positionRange.xyz - input.worldPosition;
            float dist = length(toLight);
            float attenuation =
                ComputeDistanceAttenuation(dist, localLight.positionRange.w);
            if (attenuation <= 0.0f) {
                continue;
            }
            float3 localDir = dist > 1e-4f ? toLight / dist : float3(0.0f, 1.0f, 0.0f);
            float spotFactor = 1.0f;
            if (localLight.colorType.w > 1.5f) {
                float cosAngle =
                    dot(-localDir, normalize(localLight.directionCosOuter.xyz));
                spotFactor = ComputeSpotAttenuation(cosAngle, localLight.spotShadow.x,
                                                    localLight.directionCosOuter.w);
                if (spotFactor <= 0.0f) {
                    continue;
                }
            }
            float localNdl = saturate(dot(normal, localDir));
            if (localNdl <= 0.0f) {
                continue;
            }
            float localShadow = 1.0f;
            if (localLight.spotShadow.y >= 0.0f) {
                ShadowLight shadowLight = shadowLights[uint(localLight.spotShadow.y)];
                localShadow = shadowLight.kindIndex.x < 0.5f
                                  ? ComputeSpotShadowFactor(shadowLight, input.worldPosition,
                                                            normal, localDir)
                                  : ComputePointShadowFactor(shadowLight, input.worldPosition,
                                                             normal, localDir);
            }
            float3 localSpecular = GgxSpecular(normal, localDir, viewDir, roughness,
                                               metallic, albedo, localNdl);
            direct += localLight.colorType.rgb * attenuation * spotFactor * localShadow *
                      (albedo * localNdl * (1.0f - metallic) + localSpecular);
        }
    }
    float3 f0 = 0.04f * (1.0f - metallic) + albedo * metallic;
    float3 ambient;
    if (iblParams.x > 0.5f) {
        // IBL: 空から生成した環境マップで照らす（IblMath.h の
        // ComputeAmbientIbl と同じ式）。拡散は法線方向の放射照度、
        // 鏡面は反射方向を粗さに応じたミップで読む。
        float3 irradiance = irradianceMap.Sample(iblSampler, normal).rgb;
        float ndv = saturate(dot(normal, viewDir));
        float3 reflectDir = reflect(-viewDir, normal);
        float3 envSpecular = prefilteredMap.SampleLevel(iblSampler, reflectDir,
                                                        roughness * iblParams.z).rgb;
        float3 fresnel = f0 + (1.0f - f0) * pow(1.0f - ndv, 5.0f);
        float3 diffuseIbl = albedo * irradiance * (1.0f - metallic);
        float3 specularIbl = envSpecular * fresnel * (1.0f - roughness * 0.35f);
        ambient = (diffuseIbl + specularIbl) * ambientParams.x * iblParams.y * aoFactor;
    } else {
        // 従来の半球環境光（固定の空と地面の色を法線の上下で混ぜる）。
        float3 skyColor = float3(0.50f, 0.58f, 0.72f);
        float3 groundColor = float3(0.28f, 0.22f, 0.18f);
        float3 ambientLight = lerp(groundColor, skyColor, normal.y * 0.5f + 0.5f) *
                              ambientParams.x * 0.6f;
        ambient = (albedo * ambientLight * (1.0f - metallic * 0.7f) +
                   f0 * ambientLight * (1.0f - roughness) * 0.5f) *
                  aoFactor;
    }
    // リムライト: 輪郭を光の側で際立たせる。
    float rim = pow(1.0f - saturate(dot(normal, viewDir)), 3.0f) * ndl * ambientParams.y;
    float3 color = direct + ambient + lightLinear * rim;
    // 発光（emissive）: 直接光や影の影響を受けず、ライティング結果へ加算する
    // （ShadingMath.h の ComputeEmissive と同じ式。色×強さはCPU側で
    // リニア変換済み）。HDR経路では1を超える値が残りブルームで光る。
    float3 emissive = emissiveParams.rgb;
    if (emissiveParams.w > 0.5f) {
        emissive *= emissiveTexture.Sample(meshSampler, input.uv).rgb;
    }
    float3 entityEmissive = entityEmissiveParams.rgb;
    if (entityEmissiveParams.w > 0.5f) {
        entityEmissive *= entityEmissiveTexture.Sample(meshSampler, input.uv).rgb;
    }
    color += emissive + entityEmissive;
    if (fogColor.w > 0.5f) {
        // 距離フォグ: 発光も含めてフォグ色へ混ぜる（遠くの発光が霧に溶ける）。
        // 混合はリニア空間で行い、HDR経路ではそのまま、非HDR経路では
        // この後の表示変換で表示色になる。輪郭（solidColor）は手前で
        // 返しているためフォグの影響を受けない。
        float viewDepth = mul(float4(input.worldPosition, 1.0f), view).z;
        color = lerp(color, fogColor.rgb, ComputeFogFactor(viewDepth));
    }
    float outAlpha = texColor.a * input.color.a * tint.a;
    if (alphaCutout > 1.5f) {
        outAlpha = texColor.a; // AlphaToCoverage: 被覆率はテクスチャアルファのみで決める
    } else if (alphaCutout > 0.5f) {
        outAlpha = 1.0f; // discard方式: 残ったピクセルは不透明として書く
    }
    if (postParams.x > 0.5f) {
        // HDR描画: 1.0を超える明るさ（鏡面反射のハイライト等）を残すため、
        // sRGB変換とクランプをせずリニア色のまま浮動小数点ターゲットへ出す。
        // 負の値はブルーム抽出とトーンマッピングを壊すため0で止める。
        return float4(max(color, 0.0f), outAlpha);
    }
    return float4(LinearToSrgb(color), outAlpha);
}

// シャドウマップ用ピクセルシェーダ。色は書かず、アルファ切り抜きだけ効かせる
// （髪カード等の影が四角くならないようにする）。
// シャドウマップは1サンプルのため、方式によらずdiscardで切り抜く。
// ポイント影では距離÷rangeの線形深度を書く（キューブ面の継ぎ目で
// 深度の式が変わらないようにするため）。
float PSDepthMain(VSOutput input) : SV_Depth
{
    float4 texColor = meshTexture.Sample(meshSampler, input.uv);
    if (alphaCutout > 0.5f && texColor.a < 0.5f) {
        discard;
    }
    if (shadowDepthParams.x > 0.5f) {
        float dist = length(input.worldPosition - shadowLightPosition.xyz);
        return saturate(dist / max(shadowDepthParams.y, 1e-4f));
    }
    return input.position.z;
}
)";

struct SpriteConstants {
    Core::Mat4 mvp;
    Core::Mat4 world; // フォグの視点深度計算用（パーティクルは単位行列）
    Core::Mat4 view;  // フォグの視点深度計算用
    Core::Color tint;
    // xy: UVスケール（反転時は-1）、zw: UVオフセット（反転時は1）
    float uvScaleX;
    float uvScaleY;
    float uvOffsetX;
    float uvOffsetY;
    // x: HDR出力（1でリニアへ変換して出す）、y: 加算合成のフォグ減衰（1で有効）
    Core::Color postParams{0.0f, 0.0f, 0.0f, 0.0f};
    // rgb: フォグ色（リニア）、w: フォグ有効（1で有効）
    Core::Color fogColor{0.0f, 0.0f, 0.0f, 0.0f};
    // x: 開始距離、y: 終了距離、z: 密度、w: 方式（0: 線形、1: 指数）
    Core::Color fogParams{0.0f, 0.0f, 0.0f, 0.0f};
};

constexpr const char* kSpriteShaderSource = R"(
cbuffer Sprite : register(b0)
{
    row_major float4x4 mvp;
    row_major float4x4 world; // フォグの視点深度計算用
    row_major float4x4 view;  // フォグの視点深度計算用
    float4 tint;
    float4 uvTransform;
    float4 postParams; // x: HDR出力（1でリニアへ変換して出す）、y: 加算合成のフォグ減衰
    float4 fogColor;   // rgb: フォグ色（リニア）、w: フォグ有効（1で有効）
    float4 fogParams;  // x: 開始距離、y: 終了距離、z: 密度、w: 方式（0: 線形、1: 指数）
};

Texture2D spriteTexture : register(t0);
SamplerState spriteSampler : register(s0);

// sRGB（表示用）からリニアへ変換する。本体シェーダと同じ式。
float3 SrgbToLinear(float3 c)
{
    float3 lo = c / 12.92f;
    float3 hi = pow(max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
    return lerp(hi, lo, step(c, 0.04045f));
}

// リニアからsRGB（表示用）へ変換する。本体シェーダと同じ式。
float3 LinearToSrgb(float3 c)
{
    c = clamp(c, 0.0f, 1.0f);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return lerp(hi, lo, step(c, 0.0031308f));
}

// 距離フォグの係数（FogMath.h の ComputeFogFactor と同じ式）。
float ComputeFogFactor(float viewDepth)
{
    if (fogParams.w > 0.5f) {
        return saturate(1.0f - exp(-fogParams.z * max(viewDepth, 0.0f)));
    }
    float range = max(fogParams.y - fogParams.x, 0.01f);
    return saturate((viewDepth - fogParams.x) / range);
}

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
    float fogDepth : TEXCOORD1; // 視点深度（フォグ用）
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 1.0f), mvp);
    output.uv = input.uv * uvTransform.xy + uvTransform.zw;
    output.color = input.color;
    float3 worldPosition = mul(float4(input.position, 1.0f), world).xyz;
    output.fogDepth = mul(float4(worldPosition, 1.0f), view).z;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    float4 texColor = spriteTexture.Sample(spriteSampler, input.uv);
    float4 result = texColor * input.color * tint;
    if (fogColor.w > 0.5f) {
        float fogFactor = ComputeFogFactor(input.fogDepth);
        if (fogFactor > 0.0f) {
            // フォグはリニア空間で混ぜる。加算合成のパーティクルは
            // フォグ色を足すと光ってしまうため、寄与を弱める方向へ倒す。
            float3 linearColor = SrgbToLinear(result.rgb);
            if (postParams.y > 0.5f) {
                linearColor *= 1.0f - fogFactor;
            } else {
                linearColor = lerp(linearColor, fogColor.rgb, fogFactor);
            }
            result.rgb = postParams.x > 0.5f ? linearColor : LinearToSrgb(linearColor);
            return result;
        }
    }
    if (postParams.x > 0.5f) {
        // HDR描画: スプライトの色は表示用（sRGB）値のため、合成後の
        // トーンマッピングと表示変換を通っても色が変わらないよう
        // リニアへ変換して出す。
        result.rgb = SrgbToLinear(result.rgb);
    }
    return result;
}
)";

// スカイボックス用定数（HLSL側の cbuffer Sky とレイアウト一致）。
// 色はリニアで渡す（設定色の変換はCPU側で行う）。
struct SkyConstants {
    Core::Mat4 inverseViewProjection;
    Core::Color zenithColor;
    Core::Color horizonColor;
    Core::Color groundColor;
    Core::Color sunDirection; // xyz: 太陽への方向、w: 太陽有効（1で有効）
    Core::Color sunColor;     // rgb: 太陽の色（リニア、強さ込み）
    // x: グラデーション指数、y: 太陽半径の余弦、z: パノラマ有効（1で有効）、
    // w: HDR出力（1でリニア色のまま出し、太陽ディスクを明るくする）
    Core::Color skyParams;
};

// スカイボックスシェーダ。全画面三角形を最遠深度で描き、視線方向から
// 空の色を求める。計算式は SkyMath.h と同じ（片方を変えたら合わせること）。
constexpr const char* kSkyShaderSource = R"(
cbuffer Sky : register(b0)
{
    row_major float4x4 inverseViewProjection;
    float4 zenithColor;
    float4 horizonColor;
    float4 groundColor;
    float4 sunDirection; // xyz: 太陽への方向、w: 太陽有効（1で有効）
    float4 sunColor;     // rgb: 太陽の色（リニア、強さ込み）
    float4 skyParams;    // x: グラデーション指数、y: 太陽半径の余弦、z: パノラマ有効、w: HDR出力
};

Texture2D skyTexture : register(t0);
SamplerState skySampler : register(s0);

// リニアからsRGB（表示用）へ変換する。本体シェーダと同じ式。
float3 LinearToSrgb(float3 c)
{
    c = clamp(c, 0.0f, 1.0f);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return lerp(hi, lo, step(c, 0.0031308f));
}

struct VSInput
{
    float3 position : POSITION; // 使わない（頂点IDから画面座標を作る）
    uint vertexId : SV_VertexID;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float3 direction : TEXCOORD0;
};

VSOutput VSMain(VSInput input)
{
    // 全画面を覆う三角形のNDC座標を頂点IDから作る。
    float2 ndc = float2((input.vertexId << 1) & 2, input.vertexId & 2) * 2.0f - 1.0f;
    VSOutput output;
    // 深度は最遠（z=w）に固定し、不透明形状の後ろにだけ描かれるようにする。
    output.position = float4(ndc, 1.0f, 1.0f);
    // NDCの奥と手前の2点を逆変換し、その差を視線方向とする。
    // 平行投影でも正しい方向になる（画面全体で同じ方向）。
    float4 farPoint = mul(float4(ndc, 1.0f, 1.0f), inverseViewProjection);
    float4 nearPoint = mul(float4(ndc, 0.0f, 1.0f), inverseViewProjection);
    output.direction = farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    float3 dir = normalize(input.direction);
    float3 color;
    if (skyParams.z > 0.5f)
    {
        // パノラマ画像（正距円筒図法）。経度の継ぎ目は繰り返しサンプラーで繋ぐ。
        float u = 0.5f + atan2(dir.x, dir.z) / 6.2831853f;
        float v = 0.5f - asin(clamp(dir.y, -1.0f, 1.0f)) / 3.14159265f;
        color = skyTexture.Sample(skySampler, float2(u, v)).rgb;
    }
    else
    {
        float exponent = skyParams.x;
        if (dir.y >= 0.0f)
        {
            color = lerp(horizonColor.rgb, zenithColor.rgb,
                         pow(saturate(dir.y), exponent));
        }
        else
        {
            color = lerp(horizonColor.rgb, groundColor.rgb,
                         pow(saturate(-dir.y), exponent));
        }
    }
    if (sunDirection.w > 0.5f)
    {
        float cosAngle = dot(dir, sunDirection.xyz);
        float cosRadius = skyParams.y;
        float soft = max((1.0f - cosRadius) * 0.25f, 0.0002f);
        float disc = smoothstep(cosRadius - soft, cosRadius + soft, cosAngle);
        float c = max(cosAngle, 0.0f);
        float glow = pow(c, 350.0f) * 0.6f + pow(c, 8.0f) * 0.12f;
        // HDR描画では太陽ディスクを明るくし、ブルームで光って見えるようにする
        // （トーンマッピングで白へなだらかに寄る。SkyMath.h のCPU計算は
        // 従来表示用であり、この倍率はHDR経路だけのもの）。
        float discBoost = skyParams.w > 0.5f ? 3.0f : 1.0f;
        color += sunColor.rgb * (disc * discBoost + glow * (1.0f - disc));
    }
    if (skyParams.w > 0.5f)
    {
        // HDR描画: sRGB変換をせずリニア色のまま出す。
        return float4(max(color, 0.0f), 1.0f);
    }
    return float4(LinearToSrgb(color), 1.0f);
}
)";

// ポストプロセス用定数（HLSL側の cbuffer PostProcess とレイアウト一致）。
struct PostProcessConstants {
    // x: ブルームしきい値、y: ソフトニー、z: ブルーム強さ、w: 露出
    Core::Color params0;
    // x: トーンマッピング有効、y: ブルーム有効、zw: 入力テクスチャのテクセル大きさ
    Core::Color params1;
};

// ポストプロセスシェーダ。全画面三角形でHDR画像を処理する。
// 計算式は PostProcessMath.h と同じ（片方を変えたら合わせること）。
constexpr const char* kPostProcessShaderSource = R"(
cbuffer PostProcess : register(b0)
{
    float4 params0; // x: ブルームしきい値、y: ソフトニー、z: ブルーム強さ、w: 露出
    float4 params1; // x: トーンマッピング有効、y: ブルーム有効、zw: 入力テクセルの大きさ
};

Texture2D sourceTexture : register(t0);
Texture2D bloomTexture : register(t1);
SamplerState linearSampler : register(s0);

// リニアからsRGB（表示用）へ変換する。本体シェーダと同じ式。
float3 LinearToSrgb(float3 c)
{
    c = clamp(c, 0.0f, 1.0f);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return lerp(hi, lo, step(c, 0.0031308f));
}

// HDR色を有限な範囲へ寄せる。半精度ターゲットの溢れで入ったInfや、
// ライティング計算のNaNをそのまま通すと、ブルームの縮小で画面全体へ
// 広がってしまうため、合成と抽出の入口で止める（PostProcessMath.h の
// SanitizeHdrColor と同じ寄せ方）。
float3 SanitizeHdrColor(float3 color)
{
    return float3(color.r >= 0.0f ? min(color.r, 65504.0f) : 0.0f,
                  color.g >= 0.0f ? min(color.g, 65504.0f) : 0.0f,
                  color.b >= 0.0f ? min(color.b, 65504.0f) : 0.0f);
}

// ACESフィルミックトーンマッピング（Narkowicz近似）。
float AcesTonemap(float x)
{
    // NaNは0、Infと大きな値は結果が1へ丸まる範囲へ寄せる
    // （大きな入力では分子・分母が溢れてNaNになるため）。
    x = x >= 0.0f ? min(x, 1000.0f) : 0.0f;
    return clamp(x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

// ブルーム用に明るい部分だけを抽出する（ソフトニー付き）。
float3 BloomBrightExtract(float3 color, float threshold, float softKnee)
{
    color = SanitizeHdrColor(color);
    float luminance = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    float knee = threshold * softKnee;
    float soft = clamp(luminance - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee + 1e-5f);
    float contribution = max(soft, luminance - threshold) / max(luminance, 1e-5f);
    return color * contribution;
}

struct VSInput
{
    float3 position : POSITION; // 使わない（頂点IDから画面座標を作る）
    uint vertexId : SV_VertexID;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOutput VSMain(VSInput input)
{
    // 全画面を覆う三角形のNDC座標を頂点IDから作る（スカイと同じ方式）。
    float2 ndc = float2((input.vertexId << 1) & 2, input.vertexId & 2) * 2.0f - 1.0f;
    VSOutput output;
    output.position = float4(ndc, 0.0f, 1.0f);
    output.uv = ndc * 0.5f + 0.5f;
    output.uv.y = 1.0f - output.uv.y; // NDCの+y上向きをテクスチャの+y下向きへ合わせる
    return output;
}

// 明るさ抽出（ブルーム初段。半分の大きさのターゲットへ描く）。
float4 PSBright(VSOutput input) : SV_TARGET
{
    float3 color = sourceTexture.Sample(linearSampler, input.uv).rgb;
    return float4(BloomBrightExtract(color, params0.x, params0.y), 1.0f);
}

// 4点平均の縮小（ブルームのダウンサンプル段）。
float4 PSDownsample(VSOutput input) : SV_TARGET
{
    float2 texel = params1.zw;
    float3 sum = sourceTexture.Sample(linearSampler, input.uv + float2(-0.5f, -0.5f) * texel).rgb;
    sum += sourceTexture.Sample(linearSampler, input.uv + float2(0.5f, -0.5f) * texel).rgb;
    sum += sourceTexture.Sample(linearSampler, input.uv + float2(-0.5f, 0.5f) * texel).rgb;
    sum += sourceTexture.Sample(linearSampler, input.uv + float2(0.5f, 0.5f) * texel).rgb;
    return float4(sum * 0.25f, 1.0f);
}

// テントフィルタ（3x3）の拡大（ブルームのアップサンプル段。加算合成で重ねる）。
float4 PSUpsample(VSOutput input) : SV_TARGET
{
    float2 texel = params1.zw;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int offsetY = -1; offsetY <= 1; ++offsetY) {
        [unroll]
        for (int offsetX = -1; offsetX <= 1; ++offsetX) {
            float weight = float((2 - abs(offsetX)) * (2 - abs(offsetY)));
            sum += sourceTexture.Sample(linearSampler,
                                        input.uv + float2(offsetX, offsetY) * texel).rgb *
                   (weight / 16.0f);
        }
    }
    return float4(sum, 1.0f);
}

// 最終合成: ブルーム加算 → 露出 → トーンマッピング → sRGB変換。
float4 PSComposite(VSOutput input) : SV_TARGET
{
    float3 color = SanitizeHdrColor(sourceTexture.Sample(linearSampler, input.uv).rgb);
    if (params1.y > 0.5f) {
        color += SanitizeHdrColor(bloomTexture.Sample(linearSampler, input.uv).rgb) * params0.z;
    }
    color *= params0.w; // 露出
    if (params1.x > 0.5f) {
        color = float3(AcesTonemap(color.r), AcesTonemap(color.g), AcesTonemap(color.b));
    }
    return float4(LinearToSrgb(color), 1.0f);
}
)";

bool CreateMesh(Graphics::GraphicsDevice& graphics, const std::vector<Vertex>& vertices,
                const std::vector<std::uint32_t>& indices,
                Graphics::VertexBuffer& outVertexBuffer, Graphics::IndexBuffer& outIndexBuffer) {
    ID3D11Device* device = graphics.GetDevice();
    if (!outVertexBuffer.Create(device, vertices.data(), sizeof(Vertex),
                                static_cast<std::uint32_t>(vertices.size()))) {
        return false;
    }
    return outIndexBuffer.Create(device, indices.data(),
                                 static_cast<std::uint32_t>(indices.size()));
}

const Core::Color kWhite{1.0f, 1.0f, 1.0f, 1.0f};

// 単位立方体（面ごとに法線とUVを持つ）。
bool CreateCubeMesh(Graphics::GraphicsDevice& graphics,
                    Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    struct Face {
        Core::Vec3 normal;
        Core::Vec3 corners[4];
    };
    const float h = 0.5f;
    const Face faces[] = {
        {{0.0f, 0.0f, -1.0f}, {{-h, h, -h}, {h, h, -h}, {h, -h, -h}, {-h, -h, -h}}},
        {{0.0f, 0.0f, 1.0f}, {{h, h, h}, {-h, h, h}, {-h, -h, h}, {h, -h, h}}},
        {{1.0f, 0.0f, 0.0f}, {{h, h, -h}, {h, h, h}, {h, -h, h}, {h, -h, -h}}},
        {{-1.0f, 0.0f, 0.0f}, {{-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-h, -h, h}}},
        {{0.0f, 1.0f, 0.0f}, {{-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}}},
        {{0.0f, -1.0f, 0.0f}, {{-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}}},
    };
    const Core::Vec2 uvs[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    for (const Face& face : faces) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < 4; ++i) {
            vertices.push_back({face.corners[i], face.normal, uvs[i], kWhite});
        }
        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// XZ平面の1x1四角形（上向き）。
bool CreatePlaneMesh(Graphics::GraphicsDevice& graphics,
                     Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    const float h = 0.5f;
    const std::vector<Vertex> vertices = {
        {{-h, 0.0f, h}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}, kWhite},
        {{h, 0.0f, h}, {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}, kWhite},
        {{h, 0.0f, -h}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}, kWhite},
        {{-h, 0.0f, -h}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite},
    };
    const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// 円柱（半径0.5、高さ1、Y軸方向）。
bool CreateCylinderMesh(Graphics::GraphicsDevice& graphics,
                        Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    constexpr int kSegments = 20;
    constexpr float kRadius = 0.5f;
    constexpr float kHalfHeight = 0.5f;

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    const auto point = [](float angle, float y) {
        return Core::Vec3{kRadius * std::cos(angle), y, kRadius * std::sin(angle)};
    };

    for (int i = 0; i < kSegments; ++i) {
        const float a0 = static_cast<float>(i) / kSegments * 6.2831853f;
        const float a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
        const Core::Vec3 n0{std::cos(a0), 0.0f, std::sin(a0)};
        const Core::Vec3 n1{std::cos(a1), 0.0f, std::sin(a1)};

        const std::uint32_t sideBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({point(a0, kHalfHeight), n0, {0.0f, 0.0f}, kWhite});
        vertices.push_back({point(a1, kHalfHeight), n1, {1.0f, 0.0f}, kWhite});
        vertices.push_back({point(a1, -kHalfHeight), n1, {1.0f, 1.0f}, kWhite});
        vertices.push_back({point(a0, -kHalfHeight), n0, {0.0f, 1.0f}, kWhite});
        indices.insert(indices.end(),
                       {sideBase, sideBase + 1, sideBase + 2, sideBase, sideBase + 2, sideBase + 3});

        const std::uint32_t topBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({{0.0f, kHalfHeight, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, kWhite});
        vertices.push_back({point(a1, kHalfHeight), {0.0f, 1.0f, 0.0f}, {0.5f, 0.0f}, kWhite});
        vertices.push_back({point(a0, kHalfHeight), {0.0f, 1.0f, 0.0f}, {0.0f, 0.5f}, kWhite});
        indices.insert(indices.end(), {topBase, topBase + 1, topBase + 2});

        const std::uint32_t bottomBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({{0.0f, -kHalfHeight, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.5f, 0.5f}, kWhite});
        vertices.push_back({point(a0, -kHalfHeight), {0.0f, -1.0f, 0.0f}, {0.0f, 0.5f}, kWhite});
        vertices.push_back({point(a1, -kHalfHeight), {0.0f, -1.0f, 0.0f}, {0.5f, 0.0f}, kWhite});
        indices.insert(indices.end(), {bottomBase, bottomBase + 1, bottomBase + 2});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// 球（半径0.5）。三角形は外側から見て時計回りになるよう並べる
// （逆向きだと裏面カリングで表側が消え、裏返って見える）。
bool CreateSphereMesh(Graphics::GraphicsDevice& graphics,
                      Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    constexpr int kLatSegments = 12;
    constexpr int kLonSegments = 16;
    constexpr float kRadius = 0.5f;
    constexpr float kPi = 3.14159265f;

    const auto point = [](float lat, float lon) {
        return Core::Vec3{kRadius * std::cos(lat) * std::cos(lon),
                          kRadius * std::sin(lat),
                          kRadius * std::cos(lat) * std::sin(lon)};
    };

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    for (int latIndex = 0; latIndex < kLatSegments; ++latIndex) {
        const float lat0 = -kPi * 0.5f + kPi * latIndex / kLatSegments;
        const float lat1 = -kPi * 0.5f + kPi * (latIndex + 1) / kLatSegments;
        for (int lonIndex = 0; lonIndex < kLonSegments; ++lonIndex) {
            const float lon0 = 2.0f * kPi * lonIndex / kLonSegments;
            const float lon1 = 2.0f * kPi * (lonIndex + 1) / kLonSegments;
            const Core::Vec3 a = point(lat0, lon0);
            const Core::Vec3 b = point(lat0, lon1);
            const Core::Vec3 c = point(lat1, lon1);
            const Core::Vec3 d = point(lat1, lon0);
            const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
            vertices.push_back({a, a.Normalized(), {0.0f, 1.0f}, kWhite});
            vertices.push_back({b, b.Normalized(), {1.0f, 1.0f}, kWhite});
            vertices.push_back({c, c.Normalized(), {1.0f, 0.0f}, kWhite});
            vertices.push_back({d, d.Normalized(), {0.0f, 0.0f}, kWhite});
            indices.insert(indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        }
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// 選択枠用のワイヤーフレーム立方体（線リスト用）。
bool CreateWireCubeMesh(Graphics::GraphicsDevice& graphics,
                        Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    const float h = 0.5f;
    const Core::Vec3 corners[8] = {
        {-h, -h, -h}, {h, -h, -h}, {h, h, -h}, {-h, h, -h},
        {-h, -h, h},  {h, -h, h},  {h, h, h},  {-h, h, h},
    };
    std::vector<Vertex> vertices;
    for (const Core::Vec3& corner : corners) {
        vertices.push_back({corner, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite});
    }
    const std::vector<std::uint32_t> indices = {
        0, 1, 1, 2, 2, 3, 3, 0, // 前面
        4, 5, 5, 6, 6, 7, 7, 4, // 背面
        0, 4, 1, 5, 2, 6, 3, 7, // 接続辺
    };
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// コライダ表示用のワイヤーフレーム球（3つの大円、線リスト用）。
bool CreateWireSphereMesh(Graphics::GraphicsDevice& graphics,
                          Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    constexpr int kSegments = 24;
    constexpr float kRadius = 0.5f;
    constexpr float kPi = 3.14159265f;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    const auto addCircle = [&vertices, &indices](int plane) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < kSegments; ++i) {
            const float angle = 2.0f * kPi * static_cast<float>(i) / kSegments;
            const float c = kRadius * std::cos(angle);
            const float s = kRadius * std::sin(angle);
            Core::Vec3 point{};
            if (plane == 0) point = {c, s, 0.0f};       // XY
            if (plane == 1) point = {c, 0.0f, s};       // XZ
            if (plane == 2) point = {0.0f, c, s};       // YZ
            vertices.push_back({point, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite});
        }
        for (int i = 0; i < kSegments; ++i) {
            indices.push_back(base + static_cast<std::uint32_t>(i));
            indices.push_back(base + static_cast<std::uint32_t>((i + 1) % kSegments));
        }
    };
    addCircle(0);
    addCircle(1);
    addCircle(2);
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// スポットライト表示用のワイヤーフレーム円錐（頂点が原点、+Z方向へ
// 半径1・長さ1で開く。線リスト用）。
bool CreateWireConeMesh(Graphics::GraphicsDevice& graphics,
                        Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    constexpr int kSegments = 24;
    constexpr float kPi = 3.14159265f;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.push_back({{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite});
    const auto addCircle = [&vertices, &indices](float z, float radius) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < kSegments; ++i) {
            const float angle = 2.0f * kPi * static_cast<float>(i) / kSegments;
            vertices.push_back({{radius * std::cos(angle), radius * std::sin(angle), z},
                                {0.0f, 1.0f, 0.0f},
                                {0.0f, 0.0f},
                                kWhite});
        }
        for (int i = 0; i < kSegments; ++i) {
            indices.push_back(base + static_cast<std::uint32_t>(i));
            indices.push_back(base + static_cast<std::uint32_t>((i + 1) % kSegments));
        }
        return base;
    };
    const std::uint32_t midBase = addCircle(0.5f, 0.5f);
    const std::uint32_t baseBase = addCircle(1.0f, 1.0f);
    for (int i = 0; i < kSegments; i += 3) {
        indices.push_back(0);
        indices.push_back(midBase + static_cast<std::uint32_t>(i));
        indices.push_back(midBase + static_cast<std::uint32_t>(i));
        indices.push_back(baseBase + static_cast<std::uint32_t>(i));
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// 地面グリッド（±10、1間隔の線）。
bool CreateGridMesh(Graphics::GraphicsDevice& graphics,
                    Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    const auto addLine = [&vertices, &indices](Core::Vec3 a, Core::Vec3 b) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({a, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite});
        vertices.push_back({b, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, kWhite});
        indices.push_back(base);
        indices.push_back(base + 1);
    };
    for (int i = -10; i <= 10; ++i) {
        const float f = static_cast<float>(i);
        addLine({f, 0.0f, -10.0f}, {f, 0.0f, 10.0f});
        addLine({-10.0f, 0.0f, f}, {10.0f, 0.0f, f});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// XY平面のグリッド（2D表示モード用、±10、1間隔の線）。
bool CreateGridXYMesh(Graphics::GraphicsDevice& graphics,
                      Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    const auto addLine = [&vertices, &indices](Core::Vec3 a, Core::Vec3 b) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({a, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}, kWhite});
        vertices.push_back({b, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}, kWhite});
        indices.push_back(base);
        indices.push_back(base + 1);
    };
    for (int i = -10; i <= 10; ++i) {
        const float f = static_cast<float>(i);
        addLine({f, -10.0f, 0.0f}, {f, 10.0f, 0.0f});
        addLine({-10.0f, f, 0.0f}, {10.0f, f, 0.0f});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// スプライト用四角形（XY平面、1x1、-Z向きが正面）。
bool CreateSpriteQuadMesh(Graphics::GraphicsDevice& graphics,
                          Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    const float h = 0.5f;
    const Core::Vec3 normal{0.0f, 0.0f, -1.0f};
    const std::vector<Vertex> vertices = {
        {{-h, h, 0.0f}, normal, {0.0f, 0.0f}, kWhite},
        {{h, h, 0.0f}, normal, {1.0f, 0.0f}, kWhite},
        {{h, -h, 0.0f}, normal, {1.0f, 1.0f}, kWhite},
        {{-h, -h, 0.0f}, normal, {0.0f, 1.0f}, kWhite},
    };
    const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

bool CreateParticleTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 64;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) / kSize * 2.0f - 1.0f;
            const float dy = (static_cast<float>(y) + 0.5f) / kSize * 2.0f - 1.0f;
            const float distance = std::sqrt(dx * dx + dy * dy);
            const float alpha = std::clamp(1.0f - distance, 0.0f, 1.0f);
            std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
            pixel[0] = 255;
            pixel[1] = 255;
            pixel[2] = 255;
            pixel[3] = static_cast<std::uint8_t>(alpha * alpha * 255.0f);
        }
    }
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize);
}

bool CreateCheckerTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 128;
    constexpr std::uint32_t kCell = 64;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const bool isLight = ((x / kCell) + (y / kCell)) % 2 == 0;
            const std::uint8_t value = isLight ? 120 : 85;
            std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
            pixel[0] = value;
            pixel[1] = value + 15;
            pixel[2] = value + 35;
            pixel[3] = 255;
        }
    }
    // モデル用テクスチャとしてsRGBで作る（ライティングはリニア空間で行う）。
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize, true);
}

bool CreateWhiteTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    const std::uint8_t pixel[] = {255, 255, 255, 255};
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixel, 1, 1);
}

// 法線マップ未設定時の平坦な法線テクスチャ（接空間で真上を向く）。
bool CreateFlatNormalTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    const std::uint8_t pixel[] = {128, 128, 255, 255};
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixel, 1, 1);
}

// サムネイル描画の前後で描画状態を退避・復元するための保持領域。
// 出力先・ビューポート・シザー・ブレンド/深度/ラスタライザ状態・
// シェーダとバインド（定数バッファ・SRV・サンプラー・頂点/インデックス）を戻す。
struct SavedRenderState {
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTarget;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthStencil;
    UINT viewportCount = 0;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT scissorCount = 0;
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendState;
    float blendFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    UINT sampleMask = 0xFFFFFFFF;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthStencilState;
    UINT stencilRef = 0;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizerState;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;
    UINT vertexStride = 0;
    UINT vertexOffset = 0;
    Microsoft::WRL::ComPtr<ID3D11Buffer> indexBuffer;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_UNKNOWN;
    UINT indexOffset = 0;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexConstantBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> pixelConstantBuffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pixelViews[13]; // t12（エンティティ発光）まで退避する
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> vertexViews[5];
    Microsoft::WRL::ComPtr<ID3D11SamplerState> pixelSamplers[3];

    void Save(ID3D11DeviceContext* context) {
        context->OMGetRenderTargets(1, renderTarget.GetAddressOf(), depthStencil.GetAddressOf());
        viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        context->RSGetViewports(&viewportCount, viewports);
        scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        context->RSGetScissorRects(&scissorCount, scissors);
        context->OMGetBlendState(blendState.GetAddressOf(), blendFactor, &sampleMask);
        context->OMGetDepthStencilState(depthStencilState.GetAddressOf(), &stencilRef);
        context->RSGetState(rasterizerState.GetAddressOf());
        context->IAGetPrimitiveTopology(&topology);
        context->IAGetInputLayout(inputLayout.GetAddressOf());
        context->IAGetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &vertexStride,
                                    &vertexOffset);
        context->IAGetIndexBuffer(indexBuffer.GetAddressOf(), &indexFormat, &indexOffset);
        context->VSGetShader(vertexShader.GetAddressOf(), nullptr, nullptr);
        context->PSGetShader(pixelShader.GetAddressOf(), nullptr, nullptr);
        context->VSGetConstantBuffers(0, 1, vertexConstantBuffer.GetAddressOf());
        context->PSGetConstantBuffers(0, 1, pixelConstantBuffer.GetAddressOf());
        ID3D11ShaderResourceView* rawPixelViews[13] = {};
        context->PSGetShaderResources(0, 13, rawPixelViews);
        for (int i = 0; i < 13; ++i) {
            pixelViews[i].Attach(rawPixelViews[i]);
        }
        ID3D11ShaderResourceView* rawVertexViews[5] = {};
        context->VSGetShaderResources(0, 5, rawVertexViews);
        for (int i = 0; i < 5; ++i) {
            vertexViews[i].Attach(rawVertexViews[i]);
        }
        ID3D11SamplerState* rawSamplers[3] = {};
        context->PSGetSamplers(0, 3, rawSamplers);
        for (int i = 0; i < 3; ++i) {
            pixelSamplers[i].Attach(rawSamplers[i]);
        }
    }

    void Restore(ID3D11DeviceContext* context) {
        if (renderTarget) {
            context->OMSetRenderTargets(1, renderTarget.GetAddressOf(), depthStencil.Get());
        } else {
            context->OMSetRenderTargets(0, nullptr, depthStencil.Get());
        }
        if (viewportCount > 0) {
            context->RSSetViewports(viewportCount, viewports);
        }
        if (scissorCount > 0) {
            context->RSSetScissorRects(scissorCount, scissors);
        }
        context->OMSetBlendState(blendState.Get(), blendFactor, sampleMask);
        context->OMSetDepthStencilState(depthStencilState.Get(), stencilRef);
        context->RSSetState(rasterizerState.Get());
        context->IASetPrimitiveTopology(topology);
        context->IASetInputLayout(inputLayout.Get());
        context->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &vertexStride,
                                    &vertexOffset);
        context->IASetIndexBuffer(indexBuffer.Get(), indexFormat, indexOffset);
        context->VSSetShader(vertexShader.Get(), nullptr, 0);
        context->PSSetShader(pixelShader.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, vertexConstantBuffer.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, pixelConstantBuffer.GetAddressOf());
        ID3D11ShaderResourceView* rawPixelViews[13] = {};
        for (int i = 0; i < 13; ++i) {
            rawPixelViews[i] = pixelViews[i].Get();
        }
        context->PSSetShaderResources(0, 13, rawPixelViews);
        ID3D11ShaderResourceView* rawVertexViews[5] = {};
        for (int i = 0; i < 5; ++i) {
            rawVertexViews[i] = vertexViews[i].Get();
        }
        context->VSSetShaderResources(0, 5, rawVertexViews);
        ID3D11SamplerState* rawSamplers[3] = {pixelSamplers[0].Get(), pixelSamplers[1].Get(),
                                              pixelSamplers[2].Get()};
        context->PSSetSamplers(0, 3, rawSamplers);
    }
};

} // namespace

SceneRenderer::~SceneRenderer() {
    {
        std::lock_guard<std::mutex> lock(m_lodMutex);
        m_lodThreadStop = true;
    }
    m_lodCondition.notify_all();
    if (m_lodThread.joinable()) {
        m_lodThread.join();
    }
}

void SceneRenderer::RequestLodGeneration(const std::string& relativePath,
                                         std::vector<ModelVertex> vertices,
                                         std::vector<std::uint32_t> indices,
                                         std::vector<ModelSubMesh> subMeshes,
                                         ModelSkeleton skeleton,
                                         std::vector<char> morphReferenced,
                                         const ModelImportSettings& settings,
                                         std::uint64_t contentHash,
                                         std::uint64_t fingerprint) {
    LodJob job;
    job.path = relativePath;
    job.vertices = std::move(vertices);
    job.indices = std::move(indices);
    job.subMeshes = std::move(subMeshes);
    job.skeleton = std::move(skeleton);
    job.morphReferenced = std::move(morphReferenced);
    job.settings = settings;
    job.contentHash = contentHash;
    job.fingerprint = fingerprint;
    {
        std::lock_guard<std::mutex> lock(m_lodMutex);
        job.generation = ++m_lodGenerationByPath[relativePath];
        m_lodJobs.push_back(std::move(job));
        if (!m_lodThreadStarted) {
            m_lodThreadStarted = true;
            m_lodThread = std::thread(&SceneRenderer::LodWorkerLoop, this);
        }
    }
    m_lodCondition.notify_one();
}

void SceneRenderer::LodWorkerLoop() {
    for (;;) {
        LodJob job;
        {
            std::unique_lock<std::mutex> lock(m_lodMutex);
            m_lodCondition.wait(lock, [this] {
                return m_lodThreadStop || !m_lodJobs.empty();
            });
            if (m_lodThreadStop) {
                return;
            }
            job = std::move(m_lodJobs.front());
            m_lodJobs.pop_front();
        }
        LodResult result;
        result.path = job.path;
        result.generation = job.generation;
        try {
            result.lods = GenerateMeshLods(job.vertices, job.indices, job.subMeshes,
                                           job.settings, job.morphReferenced);
            // クック済みモデルを書き出す（次回から高速読み込み）。
            if (m_lodCacheWriteEnabled && !result.lods.empty()) {
                CookedModelData cooked;
                cooked.vertices = job.vertices;
                cooked.indices = job.indices;
                cooked.subMeshes = job.subMeshes;
                cooked.skeleton = job.skeleton;
                cooked.lods = result.lods;
                const std::vector<std::uint8_t> bytes =
                    SerializeCookedModel(cooked, job.contentHash, job.fingerprint);
                if (!bytes.empty()) {
                    WriteFileBytesAtomically(
                        ModelCacheFilePath(m_assetBaseDirectory, job.path, job.contentHash,
                                           job.fingerprint),
                        bytes);
                }
            }
        } catch (const std::exception&) {
            result.lods.clear(); // 生成失敗時はLOD0のみで描く
        }
        {
            std::lock_guard<std::mutex> lock(m_lodMutex);
            m_lodResults.push_back(std::move(result));
        }
    }
}

int SceneRenderer::UploadLodLevels(Mesh& mesh, const std::vector<LodMeshData>& lods) {
    int uploaded = 0;
    for (const LodMeshData& lod : lods) {
        if (!lod.IsValid()) {
            break;
        }
        // サブメッシュ範囲は本体と同数であること（生成側の前提）。
        if (!mesh.subMeshes.empty() &&
            lod.subMeshOffsets.size() != mesh.subMeshes.size()) {
            break;
        }
        Mesh::LodLevel level;
        if (!level.indexBuffer.Create(m_graphics->GetDevice(), lod.indices.data(),
                                      static_cast<std::uint32_t>(lod.indices.size()))) {
            break;
        }
        level.subMeshOffsets = lod.subMeshOffsets;
        level.subMeshCounts = lod.subMeshCounts;
        level.triangleCount = lod.triangleCount;
        mesh.lodLevels.push_back(std::move(level));
        ++uploaded;
    }
    return uploaded;
}

void SceneRenderer::ProcessLodResults() {
    std::deque<LodResult> results;
    {
        std::lock_guard<std::mutex> lock(m_lodMutex);
        results.swap(m_lodResults);
    }
    for (LodResult& result : results) {
        const auto generationIt = m_lodGenerationByPath.find(result.path);
        if (generationIt == m_lodGenerationByPath.end() ||
            generationIt->second != result.generation) {
            continue; // ForgetAsset等で古くなった結果は捨てる
        }
        const auto meshIt = m_modelCache.find(result.path);
        if (meshIt == m_modelCache.end()) {
            continue;
        }
        if (UploadLodLevels(meshIt->second, result.lods) > 0) {
            Core::LogInfo("LOD generated: " + result.path);
        }
    }
}

int SceneRenderer::SelectEntityLod(const Entity& entity, const Mesh& mesh,
                                   const Core::Mat4& world,
                                   const Core::Mat4& projection) {
    const int available = mesh.AvailableLodLevels();
    if (available <= 1 || !entity.meshRenderer) {
        return 0;
    }
    // ワールド空間のバウンディング球（中心と最大スケール）。
    const Core::Vec3 center = Core::Mat4TransformPoint(world, mesh.boundsCenter);
    const float scaleX = Core::Vec3{world.m[0][0], world.m[0][1], world.m[0][2]}.Length();
    const float scaleY = Core::Vec3{world.m[1][0], world.m[1][1], world.m[1][2]}.Length();
    const float scaleZ = Core::Vec3{world.m[2][0], world.m[2][1], world.m[2][2]}.Length();
    const float worldRadius =
        mesh.boundsRadius * std::max(scaleX, std::max(scaleY, scaleZ));
    const float distance = (center - m_cameraPosition).Length();
    const bool perspective = projection.m[3][3] == 0.0f;
    const float fraction =
        ComputeScreenFraction(worldRadius, distance, projection.m[1][1], perspective);
    const int current = m_lodStateByEntity[entity.id];
    const int selected = SelectLodLevel(fraction, current, entity.meshRenderer->lodBias,
                                        entity.meshRenderer->forcedLod, available);
    m_lodStateByEntity[entity.id] = selected;
    return selected;
}

bool SceneRenderer::Initialize(Graphics::GraphicsDevice& graphics) {
    m_graphics = &graphics;
    ID3D11Device* device = graphics.GetDevice();

    // BC圧縮形式のGPU対応を調べる（使えない形式はインポート側で下位形式へ落とす）。
    m_formatSupport.bc7 =
        Graphics::IsDxgiTextureFormatSupported(device, DXGI_FORMAT_BC7_UNORM);
    m_formatSupport.bc5 =
        Graphics::IsDxgiTextureFormatSupported(device, DXGI_FORMAT_BC5_UNORM);
    m_formatSupport.bc4 =
        Graphics::IsDxgiTextureFormatSupported(device, DXGI_FORMAT_BC4_UNORM);
    m_formatSupport.bc3 =
        Graphics::IsDxgiTextureFormatSupported(device, DXGI_FORMAT_BC3_UNORM);
    m_formatSupport.bc1 =
        Graphics::IsDxgiTextureFormatSupported(device, DXGI_FORMAT_BC1_UNORM);

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    // スプライトシェーダはボーン属性を使わないため、先頭4要素だけのレイアウトを使う。
    const D3D11_INPUT_ELEMENT_DESC spriteLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    if (!m_vertexShader.Create(device, kShaderSource, "VSMain", layout,
                               static_cast<UINT>(std::size(layout)))) {
        return false;
    }
    if (!m_pixelShader.Create(device, kShaderSource, "PSMain")) {
        return false;
    }
    if (!m_shadowPixelShader.Create(device, kShaderSource, "PSDepthMain")) {
        return false;
    }
    if (!m_constantBuffer.Create(device, sizeof(SceneConstants))) {
        return false;
    }
    // スキニング用バッファ（ボーンパレットは毎フレーム書き換える動的バッファ）。
    if (!m_bonePaletteBuffer.CreateDynamic(device, sizeof(float) * 4, 8192) ||
        !m_boneNormalPaletteBuffer.CreateDynamic(device, sizeof(float) * 4, 8192)) {
        return false;
    }
    {
        // モーフを持たないメッシュでもSRVが有効になるよう、ダミーを用意する。
        const MorphEntryGpu dummyEntry{};
        const MorphRangeGpu dummyRange{};
        if (!m_dummyMorphEntries.Create(device, &dummyEntry, sizeof(MorphEntryGpu), 1) ||
            !m_dummyMorphRanges.Create(device, &dummyRange, sizeof(MorphRangeGpu), 1)) {
            return false;
        }
    }
    if (!CreateCubeMesh(graphics, m_cubeMesh.vertexBuffer, m_cubeMesh.indexBuffer)) {
        return false;
    }
    if (!CreatePlaneMesh(graphics, m_planeMesh.vertexBuffer, m_planeMesh.indexBuffer)) {
        return false;
    }
    if (!CreateCylinderMesh(graphics, m_cylinderMesh.vertexBuffer, m_cylinderMesh.indexBuffer)) {
        return false;
    }
    if (!CreateSphereMesh(graphics, m_sphereMesh.vertexBuffer, m_sphereMesh.indexBuffer)) {
        return false;
    }
    if (!CreateWireCubeMesh(graphics, m_wireCubeMesh.vertexBuffer, m_wireCubeMesh.indexBuffer)) {
        return false;
    }
    if (!CreateWireSphereMesh(graphics, m_wireSphereMesh.vertexBuffer,
                              m_wireSphereMesh.indexBuffer)) {
        return false;
    }
    if (!CreateWireConeMesh(graphics, m_wireConeMesh.vertexBuffer,
                            m_wireConeMesh.indexBuffer)) {
        return false;
    }
    // マルチライト用バッファ。作成に失敗しても主方向性ライトの従来描画は
    // 続けられるため、初期化失敗にはしない（クラスタ評価だけ無効になる）。
    m_lightBuffersReady =
        m_localLightBuffer.CreateDynamic(device, sizeof(GpuLocalLight), kMaxLocalLights) &&
        m_directionalLightBuffer.CreateDynamic(device, sizeof(GpuDirectionalLight),
                                               kMaxDirectionalLights) &&
        m_shadowLightBuffer.CreateDynamic(device, sizeof(GpuShadowLight),
                                          kMaxSpotShadows + kMaxPointShadows) &&
        m_clusterRangeBuffer.CreateDynamic(device, sizeof(GpuClusterRange), 65536) &&
        m_clusterIndexBuffer.CreateDynamic(device, sizeof(std::uint32_t), 262144);
    if (!m_lightBuffersReady) {
        Core::LogWarning("Light buffers creation failed; clustered lighting disabled");
    }
    if (!CreateGridMesh(graphics, m_gridMesh.vertexBuffer, m_gridMesh.indexBuffer)) {
        return false;
    }
    if (!CreateGridXYMesh(graphics, m_gridXYMesh.vertexBuffer, m_gridXYMesh.indexBuffer)) {
        return false;
    }
    if (!CreateSpriteQuadMesh(graphics, m_spriteQuadMesh.vertexBuffer,
                              m_spriteQuadMesh.indexBuffer)) {
        return false;
    }
    if (!m_spriteVertexShader.Create(device, kSpriteShaderSource, "VSMain", spriteLayout,
                                     static_cast<UINT>(std::size(spriteLayout)))) {
        return false;
    }
    if (!m_spritePixelShader.Create(device, kSpriteShaderSource, "PSMain")) {
        return false;
    }
    if (!m_spriteConstantBuffer.Create(device, sizeof(SpriteConstants))) {
        return false;
    }
    // スカイボックスシェーダ（頂点はIDから作るため、レイアウトはスプライト用を流用）。
    if (!m_skyVertexShader.Create(device, kSkyShaderSource, "VSMain", spriteLayout,
                                  static_cast<UINT>(std::size(spriteLayout)))) {
        return false;
    }
    if (!m_skyPixelShader.Create(device, kSkyShaderSource, "PSMain")) {
        return false;
    }
    if (!m_skyConstantBuffer.Create(device, sizeof(SkyConstants))) {
        return false;
    }
    // ポストプロセスシェーダ（頂点はIDから作るため、レイアウトはスプライト用を流用）。
    // 作成に失敗した場合はポストプロセスだけを無効にし、従来経路で描画を続ける。
    m_postProcessAvailable =
        m_postVertexShader.Create(device, kPostProcessShaderSource, "VSMain", spriteLayout,
                                  static_cast<UINT>(std::size(spriteLayout))) &&
        m_postBrightPixelShader.Create(device, kPostProcessShaderSource, "PSBright") &&
        m_postDownsamplePixelShader.Create(device, kPostProcessShaderSource, "PSDownsample") &&
        m_postUpsamplePixelShader.Create(device, kPostProcessShaderSource, "PSUpsample") &&
        m_postCompositePixelShader.Create(device, kPostProcessShaderSource, "PSComposite") &&
        m_postConstantBuffer.Create(device, sizeof(PostProcessConstants));
    if (!m_postProcessAvailable) {
        Core::LogError("Post process shader creation failed; post processing disabled");
    } else {
        // ポストプロセス用サンプラー（リニア・クランプ。画面端で色が回り込まないようにする）。
        D3D11_SAMPLER_DESC postSamplerDesc{};
        postSamplerDesc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        postSamplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        postSamplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        postSamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        postSamplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&postSamplerDesc, &m_postSamplerState))) {
            Core::LogError("CreateSamplerState (post process) failed");
            m_postProcessAvailable = false;
        }
        // ブルームのアップサンプル用加算合成（ONE/ONE）。
        D3D11_BLEND_DESC postBlendDesc{};
        postBlendDesc.RenderTarget[0].BlendEnable = TRUE;
        postBlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        postBlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        postBlendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        postBlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        postBlendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        postBlendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        postBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&postBlendDesc, &m_postAdditiveBlendState))) {
            Core::LogError("CreateBlendState (post process) failed");
            m_postProcessAvailable = false;
        }
    }
    {
        // アルファブレンド（通常の半透明合成）。
        D3D11_BLEND_DESC blendDesc{};
        blendDesc.RenderTarget[0].BlendEnable = TRUE;
        blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&blendDesc, &m_spriteBlendState))) {
            Core::LogError("CreateBlendState (sprite) failed");
            return false;
        }
        // 加算合成（パーティクル用）。
        D3D11_BLEND_DESC additiveDesc{};
        additiveDesc.RenderTarget[0].BlendEnable = TRUE;
        additiveDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        additiveDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        additiveDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        additiveDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        additiveDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        additiveDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        additiveDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&additiveDesc, &m_additiveBlendState))) {
            Core::LogError("CreateBlendState (additive) failed");
            return false;
        }
        // 深度テストは有効、深度書き込みは無効（重なったスプライト同士で消し合わない）。
        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthDesc.DepthEnable = TRUE;
        depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(device->CreateDepthStencilState(&depthDesc, &m_spriteDepthState))) {
            Core::LogError("CreateDepthStencilState (sprite) failed");
            return false;
        }
        // 画面固定UIは深度テストなし（3D形状に隠されず常に最前面）。
        D3D11_DEPTH_STENCIL_DESC uiDepthDesc{};
        uiDepthDesc.DepthEnable = FALSE;
        uiDepthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(device->CreateDepthStencilState(&uiDepthDesc, &m_uiDepthState))) {
            Core::LogError("CreateDepthStencilState (screen ui) failed");
            return false;
        }
        // 裏面からも見えるようカリングしない。
        D3D11_RASTERIZER_DESC rasterizerDesc{};
        rasterizerDesc.FillMode = D3D11_FILL_SOLID;
        rasterizerDesc.CullMode = D3D11_CULL_NONE;
        rasterizerDesc.DepthClipEnable = TRUE;
        rasterizerDesc.MultisampleEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&rasterizerDesc, &m_spriteRasterizerState))) {
            Core::LogError("CreateRasterizerState (sprite) failed");
            return false;
        }
        // 既定のラスタライザ（不透明メッシュ・グリッド・ワイヤーフレーム用）。
        // Feature Level 10.0 では MultisampleEnable が無効だとMSAA描画先でも
        // アンチエイリアスが掛からないため、既定状態の代わりに使う。
        D3D11_RASTERIZER_DESC defaultRasterizerDesc{};
        defaultRasterizerDesc.FillMode = D3D11_FILL_SOLID;
        defaultRasterizerDesc.CullMode = D3D11_CULL_BACK;
        defaultRasterizerDesc.FrontCounterClockwise = FALSE;
        defaultRasterizerDesc.DepthClipEnable = TRUE;
        defaultRasterizerDesc.MultisampleEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&defaultRasterizerDesc,
                                                 &m_defaultRasterizerState))) {
            Core::LogError("CreateRasterizerState (default) failed");
            return false;
        }
        // 選択輪郭のステンシル: マスク（本体の場所に1を書く）と輪郭（1以外に描く）。
        D3D11_DEPTH_STENCIL_DESC stencilDesc{};
        stencilDesc.DepthEnable = TRUE;
        stencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        stencilDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        stencilDesc.StencilEnable = TRUE;
        stencilDesc.StencilReadMask = 0xFF;
        stencilDesc.StencilWriteMask = 0xFF;
        stencilDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
        stencilDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
        stencilDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
        stencilDesc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
        stencilDesc.BackFace = stencilDesc.FrontFace;
        if (FAILED(device->CreateDepthStencilState(&stencilDesc, &m_stencilMaskState))) {
            Core::LogError("CreateDepthStencilState (stencil mask) failed");
            return false;
        }
        stencilDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        stencilDesc.FrontFace.StencilFunc = D3D11_COMPARISON_NOT_EQUAL;
        stencilDesc.BackFace = stencilDesc.FrontFace;
        if (FAILED(device->CreateDepthStencilState(&stencilDesc, &m_stencilOutlineState))) {
            Core::LogError("CreateDepthStencilState (stencil outline) failed");
            return false;
        }
        // マスク描画で色を書かないためのブレンドステート。
        D3D11_BLEND_DESC noColorBlendDesc{};
        noColorBlendDesc.RenderTarget[0].RenderTargetWriteMask = 0;
        if (FAILED(device->CreateBlendState(&noColorBlendDesc, &m_noColorBlendState))) {
            Core::LogError("CreateBlendState (no color) failed");
            return false;
        }
        // アルファ切り抜き用: アルファ値をMSAAカバレッジへ変換する。
        // MSAA有効時（描画先サンプル数2以上）のみ使い、シェーダ側は
        // discardせずテクスチャアルファをそのまま被覆率にする。
        // 1サンプルの描画先ではdiscard方式を使い、このステートは使わない。
        D3D11_BLEND_DESC coverageBlendDesc{};
        coverageBlendDesc.AlphaToCoverageEnable = TRUE;
        coverageBlendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&coverageBlendDesc, &m_alphaToCoverageBlendState))) {
            Core::LogError("CreateBlendState (alpha to coverage) failed");
            return false;
        }
        // 選択輪郭のステンシルマスク用: AlphaToCoverage有効＋色書き込みなし。
        // 本体と同じ被覆率でステンシルを書き、輪郭と本体の被覆を一致させる。
        D3D11_BLEND_DESC coverageNoColorBlendDesc{};
        coverageNoColorBlendDesc.AlphaToCoverageEnable = TRUE;
        coverageNoColorBlendDesc.RenderTarget[0].RenderTargetWriteMask = 0;
        if (FAILED(device->CreateBlendState(&coverageNoColorBlendDesc,
                                            &m_alphaToCoverageNoColorBlendState))) {
            Core::LogError("CreateBlendState (alpha to coverage, no color) failed");
            return false;
        }
    }
    if (!CreateCheckerTexture(graphics, m_checkerTexture)) {
        return false;
    }
    if (!CreateWhiteTexture(graphics, m_whiteTexture)) {
        return false;
    }
    if (!CreateFlatNormalTexture(graphics, m_flatNormalTexture)) {
        return false;
    }
    if (!CreateParticleTexture(graphics, m_particleTexture)) {
        return false;
    }
    {
        // パーティクル用バッファ（最大10000個ぶんの四角形）。
        constexpr std::uint32_t kMaxQuads = 10000;
        if (!m_particleVertexBuffer.CreateDynamic(device, sizeof(Vertex), kMaxQuads * 4)) {
            return false;
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(kMaxQuads * 6);
        for (std::uint32_t i = 0; i < kMaxQuads; ++i) {
            const std::uint32_t base = i * 4;
            indices.push_back(base + 0);
            indices.push_back(base + 1);
            indices.push_back(base + 2);
            indices.push_back(base + 0);
            indices.push_back(base + 2);
            indices.push_back(base + 3);
        }
        if (!m_particleIndexBuffer.Create(device, indices.data(),
                                          static_cast<std::uint32_t>(indices.size()))) {
            return false;
        }
    }

    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

    const HRESULT hr = device->CreateSamplerState(&samplerDesc, &m_samplerState);
    if (FAILED(hr)) {
        Core::LogError("CreateSamplerState (scene) failed");
        return false;
    }

    {
        // IBL用サンプラー（キューブマップをミップ補間付きで読む）。
        // 作成に失敗してもIBLだけ無効化して描画は続ける。
        D3D11_SAMPLER_DESC iblSamplerDesc{};
        iblSamplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        iblSamplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        iblSamplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        iblSamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        iblSamplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        iblSamplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&iblSamplerDesc, &m_iblSamplerState))) {
            Core::LogError("CreateSamplerState (ibl) failed");
        }
    }

    {
        // シャドウマップ用の比較サンプラー（PCF）。範囲外は境界色1.0（影なし）になる。
        D3D11_SAMPLER_DESC shadowSamplerDesc{};
        shadowSamplerDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        shadowSamplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
        shadowSamplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
        shadowSamplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        shadowSamplerDesc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        shadowSamplerDesc.BorderColor[0] = 1.0f;
        shadowSamplerDesc.BorderColor[1] = 1.0f;
        shadowSamplerDesc.BorderColor[2] = 1.0f;
        shadowSamplerDesc.BorderColor[3] = 1.0f;
        shadowSamplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&shadowSamplerDesc, &m_shadowSampler))) {
            Core::LogError("CreateSamplerState (shadow) failed");
            return false;
        }
        // 深度パス用ラスタライザ。平面や髪カードも影を落とせるよう両面描画する。
        // バイアスはシェーダ側（法線バイアス＋傾き比例の深度バイアス）で付ける。
        D3D11_RASTERIZER_DESC shadowRasterizerDesc{};
        shadowRasterizerDesc.FillMode = D3D11_FILL_SOLID;
        shadowRasterizerDesc.CullMode = D3D11_CULL_NONE;
        shadowRasterizerDesc.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&shadowRasterizerDesc,
                                                 &m_shadowRasterizerState))) {
            Core::LogError("CreateRasterizerState (shadow) failed");
            return false;
        }
    }

    Core::LogInfo("SceneRenderer initialized");
    return true;
}

int SceneRenderer::SubMeshAlphaMode(Mesh::SubMesh& subMesh, Graphics::Texture& fallbackTexture) {
    Graphics::Texture* texture = &fallbackTexture;
    if (subMesh.hasEmbeddedTexture) {
        texture = &subMesh.embeddedTexture;
    } else if (!subMesh.texturePath.empty()) {
        texture = &GetModelTexture(subMesh.texturePath);
    }
    if (!texture->HasAlpha()) {
        return subMesh.alphaCutout ? 1 : 0;
    }
    // 中間アルファが多いテクスチャは半透明ブレンド、ほぼ2値なら切り抜き。
    return texture->MidAlphaRatio() > 0.02f ? 2 : 1;
}

float SceneRenderer::CutoutConstant(bool cutoutLike) const {
    if (!cutoutLike) {
        return 0.0f;
    }
    // 実効サンプル数が2以上の描画先でのみAlphaToCoverage方式を使う。
    // 1サンプルではdiscard方式にし、色アルファが被覆率へ漏れないようにする。
    const int sampleCount = m_graphics ? m_graphics->GetBoundSampleCount() : 1;
    return sampleCount > 1 ? 2.0f : 1.0f;
}


bool SceneRenderer::PrepareSkinning(const Entity& entity, const Mesh& mesh,
                                    const Core::Mat4& entityWorld,
                                    const AnimationSystem* animation,
                                    SkinningData& out, const Scene* scene) const {
    if (!mesh.skinned) {
        return false;
    }
    // Animatorが無い場合はバインドポーズ（既定モーフウェイトのみ）で描く。
    AnimatorComponent animator;
    animator.idleEnabled = false;
    animator.blinkEnabled = false;
    float time = 0.0f;
    float blinkWeight = 0.0f;
    const std::map<std::string, float>* scriptWeights = nullptr;
    if (entity.animator) {
        animator = *entity.animator;
    }
    if (animation) {
        time = animation->GetTime(entity.id);
        blinkWeight = animation->GetBlinkWeight(entity.id);
        scriptWeights = animation->GetBlendWeights(entity.id);
        // クリップ再生・クロスフェード・IK込みのパレット計算。
        animation->ComputePalettes(entity, mesh.skeleton, entityWorld, out.palettes,
                                   out.normalPalettes, scene);
    } else {
        ComputeBonePalettes(mesh.skeleton, animator, time, out.palettes, out.normalPalettes);
    }
    ComputeMorphWeights(mesh.skeleton, animator, blinkWeight, scriptWeights, out.morphWeights);
    return true;
}

void SceneRenderer::FillFogConstants(Core::Color& fogColor, Core::Color& fogParams,
                                     bool apply) const {
    fogColor = {m_fogColorLinear.x, m_fogColorLinear.y, m_fogColorLinear.z,
                (apply && m_fogActive) ? 1.0f : 0.0f};
    fogParams = {m_fogSettings.startDistance, m_fogSettings.endDistance,
                 m_fogSettings.density,
                 m_fogSettings.mode == FogMode::Exponential ? 1.0f : 0.0f};
}

void SceneRenderer::BindSkinning(const Mesh& mesh, const SkinningData* skinning,
                                 SceneConstants& constants) {
    ID3D11DeviceContext* context = m_graphics->GetContext();
    constants.skinningEnabled = 0.0f;
    constants.morphEnabled = 0.0f;
    constants.skinningPadding[0] = 0.0f;
    constants.skinningPadding[1] = 0.0f;
    for (Core::Color& weight : constants.morphWeights) {
        weight = {0.0f, 0.0f, 0.0f, 0.0f};
    }
    // SRVは常に有効なバッファをバインドしておく（シェーダ側で分岐して読まない）。
    m_bonePaletteBuffer.BindVertexShader(context, 1);
    m_boneNormalPaletteBuffer.BindVertexShader(context, 2);
    if (mesh.morphEntryCount > 0) {
        mesh.morphEntries.BindVertexShader(context, 3);
        mesh.morphRanges.BindVertexShader(context, 4);
    } else {
        m_dummyMorphEntries.BindVertexShader(context, 3);
        m_dummyMorphRanges.BindVertexShader(context, 4);
    }
    if (!skinning || !mesh.skinned) {
        return;
    }
    // ボーンパレットを行（float4×4）としてアップロードする。
    std::vector<float> paletteRows;
    paletteRows.reserve(skinning->palettes.size() * 16);
    for (const Core::Mat4& palette : skinning->palettes) {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                paletteRows.push_back(palette.m[r][c]);
            }
        }
    }
    m_bonePaletteBuffer.Update(context, paletteRows.data(),
                               static_cast<std::uint32_t>(paletteRows.size() / 4));
    paletteRows.clear();
    for (const Core::Mat4& palette : skinning->normalPalettes) {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                paletteRows.push_back(palette.m[r][c]);
            }
        }
    }
    m_boneNormalPaletteBuffer.Update(context, paletteRows.data(),
                                     static_cast<std::uint32_t>(paletteRows.size() / 4));
    constants.skinningEnabled = 1.0f;
    constants.morphEnabled = mesh.morphEntryCount > 0 ? 1.0f : 0.0f;
    const std::size_t weightCount = std::min<std::size_t>(skinning->morphWeights.size(), 512);
    for (std::size_t i = 0; i < weightCount; ++i) {
        float* components = &constants.morphWeights[i / 4].r;
        components[i % 4] = skinning->morphWeights[i];
    }
}

bool SceneRenderer::EnsureShadowMap(std::uint32_t mapSize) {
    mapSize = NormalizeShadowMapSize(static_cast<int>(mapSize));
    if (m_shadowTexture && m_shadowMapSize == mapSize) {
        return true;
    }
    if (m_shadowFailedSize == mapSize) {
        return false; // 同じ解像度での再試行とログ連発を防ぐ
    }
    ID3D11Device* device = m_graphics->GetDevice();

    // 深度テクスチャ: DSV（書き込み）とSRV（影サンプリング）の両方に使うため
    // 型なし形式で作り、ビューごとに形式を指定する。
    D3D11_TEXTURE2D_DESC shadowDesc{};
    shadowDesc.Width = mapSize;
    shadowDesc.Height = mapSize;
    shadowDesc.MipLevels = 1;
    shadowDesc.ArraySize = 1;
    shadowDesc.Format = DXGI_FORMAT_R32_TYPELESS;
    shadowDesc.SampleDesc.Count = 1;
    shadowDesc.SampleDesc.Quality = 0;
    shadowDesc.Usage = D3D11_USAGE_DEFAULT;
    shadowDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&shadowDesc, nullptr, &texture))) {
        Core::LogError("CreateTexture2D (shadow map) failed");
        m_shadowFailedSize = mapSize;
        return false;
    }
    D3D11_DEPTH_STENCIL_VIEW_DESC depthViewDesc{};
    depthViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
    if (FAILED(device->CreateDepthStencilView(texture.Get(), &depthViewDesc, &depthView))) {
        Core::LogError("CreateDepthStencilView (shadow map) failed");
        m_shadowFailedSize = mapSize;
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC resourceViewDesc{};
    resourceViewDesc.Format = DXGI_FORMAT_R32_FLOAT;
    resourceViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    resourceViewDesc.Texture2D.MipLevels = 1;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resourceView;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), &resourceViewDesc,
                                                &resourceView))) {
        Core::LogError("CreateShaderResourceView (shadow map) failed");
        m_shadowFailedSize = mapSize;
        return false;
    }

    m_shadowTexture = texture;
    m_shadowDepthView = depthView;
    m_shadowView = resourceView;
    m_shadowMapSize = mapSize;
    m_shadowFailedSize = 0;
    Core::LogInfo("Shadow map created: " + std::to_string(mapSize) + "x" +
                  std::to_string(mapSize));
    return true;
}

bool SceneRenderer::EnsureSpotShadowMaps(std::uint32_t mapSize) {
    mapSize = std::clamp(NormalizeShadowMapSize(static_cast<int>(mapSize)), 1024u,
                         kMaxSpotShadowMapSize);
    if (m_spotShadowTexture && m_spotShadowMapSize == mapSize) {
        return true;
    }
    if (m_spotShadowFailedSize == mapSize) {
        return false;
    }
    ID3D11Device* device = m_graphics->GetDevice();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = mapSize;
    desc.Height = mapSize;
    desc.MipLevels = 1;
    desc.ArraySize = kMaxSpotShadows;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
        Core::LogError("CreateTexture2D (spot shadow maps) failed");
        m_spotShadowFailedSize = mapSize;
        return false;
    }
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> depthViews;
    for (std::uint32_t i = 0; i < kMaxSpotShadows; ++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC depthViewDesc{};
        depthViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
        depthViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        depthViewDesc.Texture2DArray.FirstArraySlice = i;
        depthViewDesc.Texture2DArray.ArraySize = 1;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
        if (FAILED(device->CreateDepthStencilView(texture.Get(), &depthViewDesc,
                                                  &depthView))) {
            Core::LogError("CreateDepthStencilView (spot shadow maps) failed");
            m_spotShadowFailedSize = mapSize;
            return false;
        }
        depthViews.push_back(depthView);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC resourceViewDesc{};
    resourceViewDesc.Format = DXGI_FORMAT_R32_FLOAT;
    resourceViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    resourceViewDesc.Texture2DArray.MostDetailedMip = 0;
    resourceViewDesc.Texture2DArray.MipLevels = 1;
    resourceViewDesc.Texture2DArray.FirstArraySlice = 0;
    resourceViewDesc.Texture2DArray.ArraySize = kMaxSpotShadows;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resourceView;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), &resourceViewDesc,
                                                &resourceView))) {
        Core::LogError("CreateShaderResourceView (spot shadow maps) failed");
        m_spotShadowFailedSize = mapSize;
        return false;
    }
    m_spotShadowTexture = texture;
    m_spotShadowView = resourceView;
    m_spotShadowDepthViews = std::move(depthViews);
    m_spotShadowMapSize = mapSize;
    m_spotShadowFailedSize = 0;
    Core::LogInfo("Spot shadow maps created: " + std::to_string(mapSize) + "x" +
                  std::to_string(mapSize) + " x" + std::to_string(kMaxSpotShadows));
    return true;
}

bool SceneRenderer::EnsurePointShadowMaps(std::uint32_t mapSize) {
    mapSize = std::clamp(NormalizeShadowMapSize(static_cast<int>(mapSize)), 512u,
                         kMaxPointShadowMapSize);
    if (m_pointShadowTexture && m_pointShadowMapSize == mapSize) {
        return true;
    }
    if (m_pointShadowFailedSize == mapSize) {
        return false;
    }
    ID3D11Device* device = m_graphics->GetDevice();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = mapSize;
    desc.Height = mapSize;
    desc.MipLevels = 1;
    desc.ArraySize = kMaxPointShadows * 6;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
        Core::LogError("CreateTexture2D (point shadow maps) failed");
        m_pointShadowFailedSize = mapSize;
        return false;
    }
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> depthViews;
    for (std::uint32_t i = 0; i < kMaxPointShadows * 6; ++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC depthViewDesc{};
        depthViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
        depthViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        depthViewDesc.Texture2DArray.FirstArraySlice = i;
        depthViewDesc.Texture2DArray.ArraySize = 1;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
        if (FAILED(device->CreateDepthStencilView(texture.Get(), &depthViewDesc,
                                                  &depthView))) {
            Core::LogError("CreateDepthStencilView (point shadow maps) failed");
            m_pointShadowFailedSize = mapSize;
            return false;
        }
        depthViews.push_back(depthView);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC resourceViewDesc{};
    resourceViewDesc.Format = DXGI_FORMAT_R32_FLOAT;
    resourceViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
    resourceViewDesc.TextureCubeArray.MostDetailedMip = 0;
    resourceViewDesc.TextureCubeArray.MipLevels = 1;
    resourceViewDesc.TextureCubeArray.First2DArrayFace = 0;
    resourceViewDesc.TextureCubeArray.NumCubes = kMaxPointShadows;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resourceView;
    if (FAILED(device->CreateShaderResourceView(texture.Get(), &resourceViewDesc,
                                                &resourceView))) {
        Core::LogError("CreateShaderResourceView (point shadow maps) failed");
        m_pointShadowFailedSize = mapSize;
        return false;
    }
    m_pointShadowTexture = texture;
    m_pointShadowView = resourceView;
    m_pointShadowDepthViews = std::move(depthViews);
    m_pointShadowMapSize = mapSize;
    m_pointShadowFailedSize = 0;
    Core::LogInfo("Point shadow maps created: " + std::to_string(mapSize) + "x" +
                  std::to_string(mapSize) + " x" +
                  std::to_string(kMaxPointShadows * 6));
    return true;
}

void SceneRenderer::DrawShadowMesh(RenderItem& item, const ShadowPassParams& params) {
    ID3D11DeviceContext* context = m_graphics->GetContext();
    Mesh& mesh = *item.mesh;

    SceneConstants constants;
    constants.world = item.world;
    constants.view = params.view;
    constants.projection = params.projection;
    constants.shadowViewProjection = params.viewProjection;
    constants.mvp = Core::Mat4Multiply(item.world, params.viewProjection);
    constants.shadowDepthParams = {params.depthMode, params.range, 0.0f, 0.0f};
    constants.shadowLightPosition = {params.lightPosition.x, params.lightPosition.y,
                                     params.lightPosition.z, 0.0f};
    constants.tint = {1.0f, 1.0f, 1.0f, 1.0f};
    constants.lightDirection = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.lightColor = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.shadowParams = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.uvRepeat = item.uvRepeat;
    constants.alphaCutout = 0.0f;
    constants.solidColor = 0.0f;
    constants.outlineThickness = 0.0f;
    constants.viewportSize = {1.0f, 1.0f};
    constants.outlineOffset = {0.0f, 0.0f};
    constants.postParams = {0.0f, 0.0f, 0.0f, 0.0f}; // 深度パスでは使わない
    // スキニング＋モーフは本体描画と同じ頂点シェーダで適用され、
    // 変形後の形で影を落とす。
    BindSkinning(mesh, item.hasSkinning ? &item.skinning : nullptr, constants);

    mesh.vertexBuffer.Bind(context);
    mesh.indexBuffer.Bind(context);
    if (item.useSubMeshTextures && !mesh.subMeshes.empty()) {
        for (Mesh::SubMesh& subMesh : mesh.subMeshes) {
            const int alphaMode = SubMeshAlphaMode(subMesh, *item.texture);
            if (alphaMode == 2) {
                continue; // 半透明サブメッシュは影を落とさない
            }
            Graphics::Texture* subTexture = item.texture;
            if (subMesh.hasEmbeddedTexture) {
                subTexture = &subMesh.embeddedTexture;
            } else if (!subMesh.texturePath.empty()) {
                subTexture = &GetModelTexture(subMesh.texturePath);
            }
            ID3D11ShaderResourceView* view = subTexture->GetView();
            context->PSSetShaderResources(0, 1, &view);
            constants.alphaCutout = alphaMode == 1 ? 1.0f : 0.0f;
            m_constantBuffer.Update(context, &constants, sizeof(constants));
            context->DrawIndexed(subMesh.indexCount, subMesh.indexOffset, 0);
            CountDrawCall(DrawCallKind::Shadow);
        }
        return;
    }
    ID3D11ShaderResourceView* view = item.texture->GetView();
    context->PSSetShaderResources(0, 1, &view);
    constants.alphaCutout = 0.0f;
    m_constantBuffer.Update(context, &constants, sizeof(constants));
    context->DrawIndexed(mesh.indexBuffer.GetCount(), 0, 0);
    CountDrawCall(DrawCallKind::Shadow);
}

void SceneRenderer::DrawShadowPass(std::vector<RenderItem>& items,
                                   const ShadowPassParams& params) {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    // 現在の出力先（バックバッファ／エディタのViewportターゲット）を退避する。
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> savedRenderTarget;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> savedDepthStencil;
    context->OMGetRenderTargets(1, savedRenderTarget.GetAddressOf(),
                                savedDepthStencil.GetAddressOf());
    D3D11_VIEWPORT savedViewport{};
    UINT savedViewportCount = 1;
    context->RSGetViewports(&savedViewportCount, &savedViewport);

    // シャドウマップをSRVとして使っている間はDSVにできないため、先に外す。
    ID3D11ShaderResourceView* nullViews[3] = {nullptr, nullptr, nullptr};
    context->PSSetShaderResources(5, 1, &nullViews[0]);
    context->PSSetShaderResources(17, 2, &nullViews[1]);

    context->OMSetRenderTargets(0, nullptr, params.depthView);
    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(params.mapSize);
    viewport.Height = static_cast<float>(params.mapSize);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    context->RSSetViewports(1, &viewport);
    context->ClearDepthStencilView(params.depthView, D3D11_CLEAR_DEPTH, 1.0f, 0);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->RSSetState(m_shadowRasterizerState.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    m_vertexShader.Bind(context);
    m_shadowPixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());

    for (RenderItem& item : items) {
        DrawShadowMesh(item, params);
    }

    // 出力先とビューポートを元へ戻す（後続の本体描画で状態は設定し直される）。
    if (savedRenderTarget) {
        context->OMSetRenderTargets(1, savedRenderTarget.GetAddressOf(),
                                    savedDepthStencil.Get());
    } else {
        context->OMSetRenderTargets(0, nullptr, savedDepthStencil.Get());
    }
    if (savedViewportCount > 0) {
        context->RSSetViewports(1, &savedViewport);
    }
    context->RSSetState(m_defaultRasterizerState.Get());
}

bool SceneRenderer::EnsureStructuredCapacity(Graphics::StructuredBuffer& buffer,
                                             std::uint32_t slot, std::uint32_t stride,
                                             std::uint32_t needed) {
    if (needed == 0) {
        needed = 1;
    }
    if (buffer.GetCapacity() >= needed) {
        return true;
    }
    ID3D11DeviceContext* context = m_graphics->GetContext();
    // 作り直す前にバインドを外す（古いビューが残らないようにする）。
    ID3D11ShaderResourceView* nullView = nullptr;
    context->PSSetShaderResources(slot, 1, &nullView);
    const std::uint32_t capacity =
        std::max(needed, buffer.GetCapacity() > 0 ? buffer.GetCapacity() * 2 : needed);
    return buffer.CreateDynamic(m_graphics->GetDevice(), stride, capacity);
}

void SceneRenderer::BindLightingBuffers(ID3D11DeviceContext* context) {
    if (!m_lightBuffersReady) {
        return;
    }
    m_localLightBuffer.BindPixelShader(context, 14);
    m_clusterRangeBuffer.BindPixelShader(context, 15);
    m_clusterIndexBuffer.BindPixelShader(context, 16);
    ID3D11ShaderResourceView* spotView =
        m_spotShadowView ? m_spotShadowView.Get() : nullptr;
    context->PSSetShaderResources(17, 1, &spotView);
    ID3D11ShaderResourceView* pointView =
        m_pointShadowView ? m_pointShadowView.Get() : nullptr;
    context->PSSetShaderResources(18, 1, &pointView);
    m_shadowLightBuffer.BindPixelShader(context, 19);
    m_directionalLightBuffer.BindPixelShader(context, 20);
}

void SceneRenderer::PrepareLights(const Scene& scene, const Core::Mat4& view,
                                  const Core::Mat4& projection,
                                  std::uint32_t viewportWidth,
                                  std::uint32_t viewportHeight) {
    ID3D11DeviceContext* context = m_graphics->GetContext();
    m_preparedLights = PreparedLights{};
    m_lightFrameStats = LightFrameStats{};
    m_clustersReady = false;
    m_primaryHasShadow = false;
    m_clusterParams = {0.0f, 0.0f, 0.0f, 0.0f};
    m_clusterDepthParams = {0.0f, 0.0f, 0.0f, 0.0f};
    m_directionalParams = {0.0f, 0.0f, 0.0f, 0.0f};

    // カメラ位置（優先順位の距離計算用）。
    const Core::Mat4 inverseView = Core::Mat4Inverse(view);
    const Core::Vec3 cameraPosition{inverseView.m[3][0], inverseView.m[3][1],
                                    inverseView.m[3][2]};
    m_cameraPosition = cameraPosition;

    struct GatheredLight {
        const Entity* entity = nullptr;
        LightComponent light; // 丸め済み
        Core::Vec3 position{};
        Core::Vec3 forward{0.0f, 0.0f, 1.0f}; // 光の進行方向
    };
    std::vector<GatheredLight> directionals;
    std::vector<GatheredLight> locals;
    std::vector<ShadowCandidate> shadowCandidates;
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.light) {
            continue;
        }
        GatheredLight gathered;
        gathered.entity = &entity;
        gathered.light = SanitizeLightComponent(*entity.light);
        const Core::Mat4 world = WorldMatrixOf(scene, entity);
        gathered.position = {world.m[3][0], world.m[3][1], world.m[3][2]};
        Core::Vec3 forward =
            Core::Mat4TransformDirection(world, {0.0f, 0.0f, 1.0f}).Normalized();
        if (forward.Length() <= 0.0f) {
            forward = {0.0f, 0.0f, 1.0f};
        }
        gathered.forward = forward;
        shadowCandidates.push_back(ShadowCandidate{entity.id, gathered.light.type,
                                                   gathered.light.castShadow,
                                                   gathered.light.shadowStrength,
                                                   LightImportance(gathered.light)});
        if (gathered.light.type == LightType::Directional) {
            directionals.push_back(gathered);
        } else {
            locals.push_back(gathered);
        }
    }
    const auto byEntityId = [](const GatheredLight& a, const GatheredLight& b) {
        return a.entity->id < b.entity->id;
    };
    std::sort(directionals.begin(), directionals.end(), byEntityId);
    m_lightFrameStats.totalLights =
        static_cast<std::uint32_t>(directionals.size() + locals.size());
    m_lightFrameStats.directionalLights = static_cast<std::uint32_t>(directionals.size());

    // 方向性ライトの上限（主方向性ライトを含む）。ID順で先頭を残す。
    std::uint32_t droppedDirectionals = 0;
    if (directionals.size() > kMaxDirectionalLights) {
        droppedDirectionals =
            static_cast<std::uint32_t>(directionals.size()) - kMaxDirectionalLights;
        directionals.resize(kMaxDirectionalLights);
    }
    m_lightFrameStats.droppedDirectionalLights = droppedDirectionals;

    // 主方向性ライト（最小ID）。無い場合は従来の既定光で照らす。
    const GatheredLight* primary = directionals.empty() ? nullptr : &directionals[0];
    if (primary != nullptr) {
        m_preparedLights.hasPrimaryDirectional = true;
        m_preparedLights.primaryDirectionalId = primary->entity->id;
        m_lightDirection = {-primary->forward.x, -primary->forward.y, -primary->forward.z,
                            primary->light.intensity};
        m_lightColor = primary->light.color;
        m_ambientStrength = primary->light.ambientStrength;
    } else {
        m_lightDirection = {0.4f, 0.8f, -0.3f, 1.0f};
        m_lightColor = kWhite;
        // 方向性ライトが無い場合、環境光の強さは最初のライトから取る。
        const Entity* anyLight = scene.FindLight();
        m_ambientStrength =
            anyLight != nullptr
                ? SanitizeLightComponent(*anyLight->light).ambientStrength
                : 1.0f;
    }

    // 影の選択（方向性1灯＋スポット4灯＋ポイント4灯）。
    ShadowSelection shadowSelection = SelectShadowLights(shadowCandidates);
    m_lightFrameStats.droppedShadowLights = shadowSelection.droppedCount;
    m_lightFrameStats.shadowStatusByEntity = shadowSelection.statusByEntity;
    if (shadowSelection.hasDirectional) {
        for (const GatheredLight& dir : directionals) {
            if (dir.entity->id == shadowSelection.directionalEntityId) {
                m_preparedLights.hasShadowDirectional = true;
                m_preparedLights.shadowDirectionalId = dir.entity->id;
                m_preparedLights.shadowDirectionalToLight = dir.forward * -1.0f;
                m_preparedLights.shadowDirectionalStrength = dir.light.shadowStrength;
                m_preparedLights.shadowDirectionalMapSize =
                    NormalizeShadowMapSize(dir.light.shadowMapSize);
                m_preparedLights.shadowDirectionalDistance = dir.light.shadowDistance;
                break;
            }
        }
        // 上限で落とした方向性ライトの中に影選択が含まれていた場合は無効化する。
        if (!m_preparedLights.hasShadowDirectional) {
            m_lightFrameStats.shadowStatusByEntity[shadowSelection.directionalEntityId] =
                ShadowLightStatus::OverCap;
            ++m_lightFrameStats.droppedShadowLights;
        }
    }

    // 局所ライトの選択（優先順位の高い順に上限まで）。
    std::vector<ClusterLightInput> clusterInputs;
    clusterInputs.reserve(locals.size());
    for (const GatheredLight& local : locals) {
        const float distance = (local.position - cameraPosition).Length();
        clusterInputs.push_back(ClusterLightInput{
            local.entity->id, local.light.type, local.position, local.forward,
            local.light.range, LocalLightPriority(local.light, distance)});
    }
    const LocalLightSelection localSelection = SelectLocalLights(clusterInputs);
    m_lightFrameStats.localLights =
        static_cast<std::uint32_t>(localSelection.selectedIndices.size());
    m_lightFrameStats.droppedLocalLights = localSelection.droppedCount;
    {
        std::unordered_set<std::uint32_t> selectedIds;
        for (std::uint32_t index : localSelection.selectedIndices) {
            selectedIds.insert(locals[index].entity->id);
        }
        for (const GatheredLight& local : locals) {
            if (selectedIds.count(local.entity->id) == 0) {
                m_lightFrameStats.droppedLocalLightIds.insert(local.entity->id);
            }
        }
    }
    // 選択済みライト（優先順位順）と対応する入力を作る。
    std::vector<const GatheredLight*> selectedLocals;
    std::vector<ClusterLightInput> selectedInputs;
    for (std::uint32_t index : localSelection.selectedIndices) {
        selectedLocals.push_back(&locals[index]);
        selectedInputs.push_back(clusterInputs[index]);
    }

    // 影テクスチャの用意。失敗した種類は影なしとして扱う。
    bool spotShadowsReady = false;
    bool pointShadowsReady = false;
    if (!shadowSelection.spotIndexByEntity.empty()) {
        std::uint32_t desiredSize = 1024;
        for (const GatheredLight& local : locals) {
            if (shadowSelection.spotIndexByEntity.count(local.entity->id) > 0) {
                desiredSize = std::max(
                    desiredSize, NormalizeShadowMapSize(local.light.shadowMapSize));
            }
        }
        spotShadowsReady = EnsureSpotShadowMaps(desiredSize);
        if (!spotShadowsReady) {
            for (const auto& [entityId, index] : shadowSelection.spotIndexByEntity) {
                (void)index;
                m_lightFrameStats.shadowStatusByEntity[entityId] =
                    ShadowLightStatus::ResourceFailed;
            }
        }
    }
    if (!shadowSelection.pointIndexByEntity.empty()) {
        std::uint32_t desiredSize = 512;
        for (const GatheredLight& local : locals) {
            if (shadowSelection.pointIndexByEntity.count(local.entity->id) > 0) {
                desiredSize = std::max(
                    desiredSize, NormalizeShadowMapSize(local.light.shadowMapSize));
            }
        }
        pointShadowsReady = EnsurePointShadowMaps(desiredSize);
        if (!pointShadowsReady) {
            for (const auto& [entityId, index] : shadowSelection.pointIndexByEntity) {
                (void)index;
                m_lightFrameStats.shadowStatusByEntity[entityId] =
                    ShadowLightStatus::ResourceFailed;
            }
        }
    }

    // GPU用データを作る。影データはスポット→ポイントの順に並べる。
    std::vector<GpuShadowLight> gpuShadows;
    std::map<std::uint32_t, std::int32_t> shadowIndexByEntity;
    if (spotShadowsReady) {
        std::vector<const GatheredLight*> spotsByIndex(kMaxSpotShadows, nullptr);
        for (const GatheredLight& local : locals) {
            const auto it = shadowSelection.spotIndexByEntity.find(local.entity->id);
            if (it != shadowSelection.spotIndexByEntity.end()) {
                spotsByIndex[it->second] = &local;
            }
        }
        for (std::uint32_t i = 0; i < kMaxSpotShadows; ++i) {
            const GatheredLight* spot = spotsByIndex[i];
            if (spot == nullptr) {
                continue;
            }
            const SpotShadowCamera camera = ComputeSpotShadowCamera(
                spot->position, spot->forward, spot->light.spotOuterAngle,
                spot->light.range, m_spotShadowMapSize);
            m_preparedLights.spotCameras.push_back(camera);
            GpuShadowLight gpu{};
            gpu.viewProjection = camera.viewProjection;
            gpu.params = {spot->light.shadowStrength,
                          1.0f / static_cast<float>(m_spotShadowMapSize), 0.0005f,
                          camera.texelWorldSize};
            gpu.positionRange = {spot->position.x, spot->position.y, spot->position.z,
                                 spot->light.range};
            gpu.kindIndex = {0.0f, static_cast<float>(i),
                             static_cast<float>(m_spotShadowMapSize), 0.0f};
            shadowIndexByEntity[spot->entity->id] =
                static_cast<std::int32_t>(gpuShadows.size());
            gpuShadows.push_back(gpu);
        }
        m_lightFrameStats.spotShadowCount =
            static_cast<std::uint32_t>(m_preparedLights.spotCameras.size());
    }
    if (pointShadowsReady) {
        std::vector<const GatheredLight*> pointsByIndex(kMaxPointShadows, nullptr);
        for (const GatheredLight& local : locals) {
            const auto it = shadowSelection.pointIndexByEntity.find(local.entity->id);
            if (it != shadowSelection.pointIndexByEntity.end()) {
                pointsByIndex[it->second] = &local;
            }
        }
        for (std::uint32_t i = 0; i < kMaxPointShadows; ++i) {
            const GatheredLight* point = pointsByIndex[i];
            if (point == nullptr) {
                continue;
            }
            PreparedLights::PointShadowEntry entry;
            entry.position = point->position;
            entry.range = point->light.range;
            entry.mapSize = m_pointShadowMapSize;
            m_preparedLights.pointEntries.push_back(entry);
            GpuShadowLight gpu{};
            gpu.viewProjection = Core::Mat4Identity(); // ポイント影では使わない
            gpu.params = {point->light.shadowStrength,
                          1.0f / static_cast<float>(m_pointShadowMapSize), 0.002f,
                          2.0f * point->light.range /
                              static_cast<float>(m_pointShadowMapSize)};
            gpu.positionRange = {point->position.x, point->position.y,
                                 point->position.z, point->light.range};
            gpu.kindIndex = {1.0f, static_cast<float>(i),
                             static_cast<float>(m_pointShadowMapSize), 0.0f};
            shadowIndexByEntity[point->entity->id] =
                static_cast<std::int32_t>(gpuShadows.size());
            gpuShadows.push_back(gpu);
        }
        m_lightFrameStats.pointShadowCount =
            static_cast<std::uint32_t>(m_preparedLights.pointEntries.size());
    }
    m_lightFrameStats.directionalShadowCount =
        m_preparedLights.hasShadowDirectional ? 1u : 0u;

    std::vector<GpuLocalLight> gpuLocals;
    gpuLocals.reserve(selectedLocals.size());
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    for (const GatheredLight* local : selectedLocals) {
        GpuLocalLight gpu{};
        gpu.positionRange = {local->position.x, local->position.y, local->position.z,
                             local->light.range};
        const Core::Vec3 linear = SrgbToLinearVec3(
            {local->light.color.r, local->light.color.g, local->light.color.b});
        gpu.colorType = {linear.x * local->light.intensity,
                         linear.y * local->light.intensity,
                         linear.z * local->light.intensity,
                         local->light.type == LightType::Spot ? 2.0f : 1.0f};
        gpu.directionCosOuter = {local->forward.x, local->forward.y, local->forward.z,
                                 std::cos(local->light.spotOuterAngle * kDegToRad)};
        const auto shadowIt = shadowIndexByEntity.find(local->entity->id);
        gpu.spotShadow = {std::cos(local->light.spotInnerAngle * kDegToRad),
                          shadowIt != shadowIndexByEntity.end()
                              ? static_cast<float>(shadowIt->second)
                              : -1.0f,
                          0.0f, 0.0f};
        gpuLocals.push_back(gpu);
    }
    std::vector<GpuDirectionalLight> gpuDirectionals;
    for (std::size_t i = 1; i < directionals.size(); ++i) {
        const GatheredLight& dir = directionals[i];
        GpuDirectionalLight gpu{};
        gpu.directionIntensity = {-dir.forward.x, -dir.forward.y, -dir.forward.z,
                                  dir.light.intensity};
        gpu.colorShadow = {dir.light.color.r, dir.light.color.g, dir.light.color.b,
                           (m_preparedLights.hasShadowDirectional &&
                            dir.entity->id == m_preparedLights.shadowDirectionalId)
                               ? 1.0f
                               : 0.0f};
        gpuDirectionals.push_back(gpu);
    }

    // クラスタ割り当てを作る。
    const ClusterBuildResult clusters =
        BuildClusters(selectedInputs, view, projection, viewportWidth, viewportHeight);
    m_lightFrameStats.clusterCount = clusters.stats.clusterCount;
    m_lightFrameStats.activeClusters = clusters.stats.activeClusters;
    m_lightFrameStats.maxLightsPerCluster = clusters.stats.maxLightsPerCluster;
    m_lightFrameStats.clusterAssignments = clusters.stats.totalAssignments;
    m_lightFrameStats.truncatedClusterAssignments = clusters.stats.truncatedAssignments;

    // 上限で落としたライトがある場合は、内容が変わったときだけログへ出す。
    const std::uint64_t dropSignature =
        (static_cast<std::uint64_t>(m_lightFrameStats.droppedLocalLights) << 32) |
        (static_cast<std::uint64_t>(m_lightFrameStats.droppedDirectionalLights) << 16) |
        m_lightFrameStats.droppedShadowLights;
    if (dropSignature != m_lastLightDropSignature) {
        m_lastLightDropSignature = dropSignature;
        if (m_lightFrameStats.droppedLocalLights > 0 ||
            m_lightFrameStats.droppedDirectionalLights > 0 ||
            m_lightFrameStats.droppedShadowLights > 0) {
            Core::LogWarning(
                "Light limits reached: dropped local=" +
                std::to_string(m_lightFrameStats.droppedLocalLights) +
                " directional=" +
                std::to_string(m_lightFrameStats.droppedDirectionalLights) +
                " shadow=" + std::to_string(m_lightFrameStats.droppedShadowLights));
        }
    }

    if (!m_lightBuffersReady) {
        return;
    }
    // GPUバッファへ送る。容量が足りなければ作り直す。
    const bool rangesReady = EnsureStructuredCapacity(
        m_clusterRangeBuffer, 15, sizeof(GpuClusterRange),
        static_cast<std::uint32_t>(clusters.ranges.size()));
    const bool indicesReady = EnsureStructuredCapacity(
        m_clusterIndexBuffer, 16, sizeof(std::uint32_t),
        static_cast<std::uint32_t>(clusters.lightIndices.size()));
    if (!rangesReady || !indicesReady) {
        Core::LogWarning("Cluster buffer creation failed; clustered lighting disabled");
        return;
    }
    if (!gpuLocals.empty()) {
        m_localLightBuffer.Update(context, gpuLocals.data(),
                                  static_cast<std::uint32_t>(gpuLocals.size()));
    }
    if (!gpuDirectionals.empty()) {
        m_directionalLightBuffer.Update(
            context, gpuDirectionals.data(),
            static_cast<std::uint32_t>(gpuDirectionals.size()));
    }
    if (!gpuShadows.empty()) {
        m_shadowLightBuffer.Update(context, gpuShadows.data(),
                                   static_cast<std::uint32_t>(gpuShadows.size()));
    }
    std::vector<GpuClusterRange> gpuRanges;
    gpuRanges.reserve(clusters.ranges.size());
    for (const ClusterRange& range : clusters.ranges) {
        gpuRanges.push_back(GpuClusterRange{range.offset, range.count});
    }
    if (!gpuRanges.empty()) {
        m_clusterRangeBuffer.Update(context, gpuRanges.data(),
                                    static_cast<std::uint32_t>(gpuRanges.size()));
    }
    if (!clusters.lightIndices.empty()) {
        m_clusterIndexBuffer.Update(
            context, clusters.lightIndices.data(),
            static_cast<std::uint32_t>(clusters.lightIndices.size()));
    }
    m_clustersReady = true;
    m_clusterParams = {static_cast<float>(clusters.tilesX),
                       static_cast<float>(clusters.tilesY),
                       static_cast<float>(clusters.slices),
                       clusters.orthographic ? 1.0f : 0.0f};
    const float logScale = clusters.orthographic
                               ? 0.0f
                               : static_cast<float>(clusters.slices) /
                                     std::log(clusters.farZ / clusters.nearZ);
    const float logBias = clusters.orthographic ? 0.0f : -std::log(clusters.nearZ) * logScale;
    m_clusterDepthParams = {clusters.nearZ, clusters.farZ, logScale, logBias};
    m_directionalParams = {0.0f, static_cast<float>(gpuDirectionals.size()),
                           static_cast<float>(gpuLocals.size()), 1.0f};
}

void SceneRenderer::DrawSelectionOutline(const std::vector<RenderItem*>& items,
                                         const Core::Mat4& viewProjection,
                                         const Core::Color& color) {
    if (items.empty()) {
        return;
    }
    ID3D11DeviceContext* context = m_graphics->GetContext();
    D3D11_VIEWPORT viewport{};
    UINT viewportCount = 1;
    context->RSGetViewports(&viewportCount, &viewport);
    if (!std::isfinite(viewport.Width) || !std::isfinite(viewport.Height) ||
        viewport.Width <= 0.0f || viewport.Height <= 0.0f) {
        return;
    }

    SceneConstants constants;
    constants.view = m_currentView;
    constants.projection = m_currentProjection;
    constants.shadowViewProjection = m_shadowViewProjection;
    constants.tint = color;
    constants.lightDirection = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.lightColor = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.shadowParams = {0.0f, 0.0f, 0.0f, 0.0f}; // 輪郭は影を受けない
    constants.uvRepeat = 1.0f;
    constants.alphaCutout = 0.0f;
    constants.solidColor = 1.0f;
    constants.outlineThickness = 0.0f;
    constants.viewportSize = {viewport.Width, viewport.Height};
    constants.outlineOffset = {0.0f, 0.0f};
    constants.postParams = {0.0f, 0.0f, 0.0f, 0.0f}; // 輪郭は合成後の表示用ターゲットへ描く

    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // 平面のような片面メッシュや、カメラが中に入った場合でも正しく扱えるよう両面描画する。
    context->RSSetState(m_spriteRasterizerState.Get());

    // 対象1件を描く。アルファ切り抜き・半透明のサブメッシュは本体と同じ
    // 被覆（MSAA有効時はAlphaToCoverage、無効時はdiscard）で描き、
    // 実際の見た目のシルエットに合わせる（マスクと輪郭の両方で使う）。
    // maskPass が true のときは色を書かずステンシルだけを書く。
    const auto drawItem = [&](RenderItem* item, bool maskPass) {
        Mesh& mesh = *item->mesh;
        constants.world = item->world;
        constants.mvp = Core::Mat4Multiply(item->world, viewProjection);
        BindSkinning(mesh, item->hasSkinning ? &item->skinning : nullptr, constants);
        // 輪郭は本体と同じLODで描く（シルエットを一致させる）。
        const Mesh::LodLevel* lod =
            (item->lodLevel > 0 &&
             item->lodLevel <= static_cast<int>(mesh.lodLevels.size()))
                ? &mesh.lodLevels[static_cast<std::size_t>(item->lodLevel - 1)]
                : nullptr;
        mesh.vertexBuffer.Bind(context);
        if (lod != nullptr) {
            lod->indexBuffer.Bind(context);
        } else {
            mesh.indexBuffer.Bind(context);
        }
        if (item->useSubMeshTextures && !mesh.subMeshes.empty()) {
            for (std::size_t subIndex = 0; subIndex < mesh.subMeshes.size(); ++subIndex) {
                Mesh::SubMesh& subMesh = mesh.subMeshes[subIndex];
                Graphics::Texture* subTexture = item->texture;
                if (subMesh.hasEmbeddedTexture) {
                    subTexture = &subMesh.embeddedTexture;
                } else if (!subMesh.texturePath.empty()) {
                    subTexture = &GetModelTexture(subMesh.texturePath);
                }
                ID3D11ShaderResourceView* view = subTexture->GetView();
                context->PSSetShaderResources(0, 1, &view);
                constants.alphaCutout =
                    CutoutConstant(SubMeshAlphaMode(subMesh, *item->texture) != 0);
                const bool useAlphaToCoverage = constants.alphaCutout > 1.5f;
                // マスクでは本体と同じ被覆率でステンシルを書き（色は書かない）、
                // 輪郭では同じ被覆率で色を書く。これで輪郭と本体の被覆が一致する。
                ID3D11BlendState* blendState = nullptr;
                if (maskPass) {
                    blendState = useAlphaToCoverage
                                     ? m_alphaToCoverageNoColorBlendState.Get()
                                     : m_noColorBlendState.Get();
                } else if (useAlphaToCoverage) {
                    blendState = m_alphaToCoverageBlendState.Get();
                }
                context->OMSetBlendState(blendState, nullptr, 0xFFFFFFFF);
                m_constantBuffer.Update(context, &constants, sizeof(constants));
                const std::uint32_t drawCount =
                    lod != nullptr ? lod->subMeshCounts[subIndex] : subMesh.indexCount;
                const std::uint32_t drawOffset =
                    lod != nullptr ? lod->subMeshOffsets[subIndex] : subMesh.indexOffset;
                if (drawCount > 0) {
                    context->DrawIndexed(drawCount, drawOffset, 0);
                    CountDrawCall(DrawCallKind::Outline);
                }
            }
        } else {
            ID3D11ShaderResourceView* view = item->texture->GetView();
            context->PSSetShaderResources(0, 1, &view);
            constants.alphaCutout = 0.0f;
            context->OMSetBlendState(maskPass ? m_noColorBlendState.Get() : nullptr, nullptr,
                                     0xFFFFFFFF);
            m_constantBuffer.Update(context, &constants, sizeof(constants));
            context->DrawIndexed(lod != nullptr ? lod->indexBuffer.GetCount()
                                                : mesh.indexBuffer.GetCount(),
                                 0, 0);
            CountDrawCall(DrawCallKind::Outline);
        }
    };

    // 1) マスク: 本体が描かれたピクセルのステンシルに1を書く（色は書かない）。
    //    選択エンティティと子孫のシルエットをまとめて書く。
    m_graphics->ClearStencil();
    context->OMSetDepthStencilState(m_stencilMaskState.Get(), 1);
    for (RenderItem* item : items) {
        drawItem(item, true);
    }

    // 2) 輪郭: メッシュを画面上で8方向へ少しずらして描き、ステンシルが
    //    1でない場所にだけ色を付ける。法線方向への膨らませと違い、平面や
    //    正面を向いた面でも全方向に一定の太さの輪郭になる。
    constexpr float kOutlineThicknessPixels = 2.5f;
    constants.outlineThickness = kOutlineThicknessPixels;
    context->OMSetDepthStencilState(m_stencilOutlineState.Get(), 1);
    for (int dirY = -1; dirY <= 1; ++dirY) {
        for (int dirX = -1; dirX <= 1; ++dirX) {
            if (dirX == 0 && dirY == 0) {
                continue;
            }
            constants.outlineOffset = {
                static_cast<float>(dirX) * kOutlineThicknessPixels * 2.0f / viewport.Width,
                static_cast<float>(dirY) * kOutlineThicknessPixels * 2.0f / viewport.Height};
            for (RenderItem* item : items) {
                drawItem(item, false);
            }
        }
    }

    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
}

void SceneRenderer::DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                             Graphics::Texture& texture, const Core::Color& tint, float uvRepeat,
                             D3D11_PRIMITIVE_TOPOLOGY topology, bool useSubMeshTextures,
                             bool transparentPass, const SkinningData* skinning,
                             bool receiveShadow, const MeshMaterialParams& material,
                             DrawCallKind drawCallKind, int lodLevel) {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    SceneConstants constants;
    constants.world = world;
    constants.view = m_currentView;
    constants.projection = m_currentProjection;
    constants.shadowViewProjection = m_shadowViewProjection;
    constants.mvp = Core::Mat4Multiply(world, viewProjection);
    constants.tint = tint;
    constants.uvRepeat = uvRepeat;
    constants.alphaCutout = 0.0f;
    constants.solidColor = 0.0f;
    constants.outlineThickness = 0.0f;
    constants.viewportSize = {1.0f, 1.0f};
    constants.outlineOffset = {0.0f, 0.0f};
    // ライト定数は Render() がシーンから設定した現在値を使う。
    constants.lightDirection = m_lightDirection;
    constants.lightColor = m_lightColor;
    constants.shadowParams = receiveShadow ? m_shadowParams : Core::Color{0.0f, 0.0f, 0.0f, 0.0f};
    // マルチライト定数。グリッドや枠などのエディタ表示（receiveShadow=false）は
    // 主方向性ライトだけの従来の明るさに保ち、追加ライトの影響を受けない。
    constants.clusterParams = m_clusterParams;
    constants.clusterDepthParams = m_clusterDepthParams;
    constants.directionalParams = {
        (receiveShadow && m_primaryHasShadow) ? 1.0f : 0.0f,
        receiveShadow ? m_directionalParams.g : 0.0f,
        receiveShadow ? m_directionalParams.b : 0.0f,
        (receiveShadow && m_clustersReady) ? 1.0f : 0.0f};
    constants.shadowDepthParams = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.shadowLightPosition = {0.0f, 0.0f, 0.0f, 0.0f};
    constants.cameraPosition = {m_cameraPosition.x, m_cameraPosition.y, m_cameraPosition.z, 0.0f};
    // z（AOの強さ）はマテリアル解決で描画ごとに設定する。
    constants.ambientParams = {m_ambientStrength, 0.35f, 1.0f, 0.0f};
    constants.postParams = {m_hdrOutput ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    // フォグも影を受ける通常メッシュだけに効かせる（グリッドや枠などの
    // エディタ表示はフォグで薄まらないようにする）。
    FillFogConstants(constants.fogColor, constants.fogParams, receiveShadow);
    // IBLは影を受ける通常メッシュだけに効かせる（グリッドや枠などの
    // エディタ表示は従来の環境光のままにして色を安定させる）。
    constants.iblParams = {(m_iblActive && receiveShadow) ? 1.0f : 0.0f, m_iblIntensity,
                           static_cast<float>(kPrefilteredMipLevels - 1), 0.0f};
    // エンティティ側の発光（色×強さをリニアへ変換して渡す。テクスチャは
    // シェーダ側で掛ける）。マテリアルアセット割り当て時はアセットの
    // 発光を使う。サブメッシュ側の発光は描画ループで設定する。
    const Core::Color entityEmissiveColor =
        material.asset != nullptr ? material.asset->emissiveColor : material.emissiveColor;
    const float entityEmissiveIntensity = material.asset != nullptr
                                              ? material.asset->emissiveIntensity
                                              : material.emissiveIntensity;
    const std::string& entityEmissiveTexturePath =
        material.asset != nullptr ? material.asset->emissiveTexturePath
                                  : material.emissiveTexturePath;
    {
        const Core::Vec3 entityEmissive = ComputeEmissive(
            {entityEmissiveColor.r, entityEmissiveColor.g, entityEmissiveColor.b},
            entityEmissiveIntensity, {1.0f, 1.0f, 1.0f});
        constants.entityEmissiveParams = {entityEmissive.x, entityEmissive.y, entityEmissive.z,
                                          entityEmissiveTexturePath.empty() ? 0.0f : 1.0f};
        ID3D11ShaderResourceView* entityEmissiveView =
            entityEmissiveTexturePath.empty()
                ? m_whiteTexture.GetView()
                : GetModelTexture(entityEmissiveTexturePath).GetView();
        context->PSSetShaderResources(12, 1, &entityEmissiveView);
    }
    BindSkinning(mesh, skinning, constants);

    // PBRテクスチャの上書きパス（アセット割り当て時はアセット側、
    // それ以外はインライン側）。空ならサブメッシュ側のテクスチャを使う。
    const std::string& normalOverridePath =
        material.asset != nullptr ? material.asset->normalTexturePath
                                  : material.normalTexturePath;
    const std::string& roughnessOverridePath =
        material.asset != nullptr ? material.asset->roughnessTexturePath
                                  : material.roughnessTexturePath;
    const std::string& metallicOverridePath =
        material.asset != nullptr ? material.asset->metallicTexturePath
                                  : material.metallicTexturePath;
    const std::string& ambientOcclusionOverridePath =
        material.asset != nullptr ? material.asset->ambientOcclusionTexturePath
                                  : material.ambientOcclusionTexturePath;

    // マテリアル用テクスチャ（法線・粗さ・金属感・AO・発光）をバインドする。
    // スロットごとに上書き指定があればそれを使い、無ければサブメッシュ側、
    // それも無ければ平坦な法線・白テクスチャを使い値だけで質感が決まる。
    // 法線テクスチャがBC5形式か（シェーダでZ成分を再構成するために使う）。
    bool normalIsBc5 = false;
    const auto bindMaterialTextures = [this, context, &normalOverridePath,
                                       &roughnessOverridePath, &metallicOverridePath,
                                       &ambientOcclusionOverridePath,
                                       &normalIsBc5](Mesh::SubMesh* subMesh) {
        ID3D11ShaderResourceView* normalView = m_flatNormalTexture.GetView();
        ID3D11ShaderResourceView* roughnessView = m_whiteTexture.GetView();
        ID3D11ShaderResourceView* metallicView = m_whiteTexture.GetView();
        ID3D11ShaderResourceView* ambientOcclusionView = m_whiteTexture.GetView();
        ID3D11ShaderResourceView* emissiveView = m_whiteTexture.GetView();
        normalIsBc5 = false;
        const auto setNormal = [&normalView, &normalIsBc5](Graphics::Texture& texture) {
            normalView = texture.GetView();
            normalIsBc5 = texture.GetDxgiFormat() == DXGI_FORMAT_BC5_UNORM;
        };
        if (!normalOverridePath.empty()) {
            setNormal(GetTexture(normalOverridePath, TextureUsage::Normal));
        } else if (subMesh != nullptr && subMesh->hasEmbeddedNormalTexture) {
            setNormal(subMesh->embeddedNormalTexture);
        } else if (subMesh != nullptr && !subMesh->normalTexturePath.empty()) {
            setNormal(GetTexture(subMesh->normalTexturePath, TextureUsage::Normal));
        }
        if (!roughnessOverridePath.empty()) {
            roughnessView = GetTexture(roughnessOverridePath, TextureUsage::Data).GetView();
        } else if (subMesh != nullptr && subMesh->hasEmbeddedRoughnessTexture) {
            roughnessView = subMesh->embeddedRoughnessTexture.GetView();
        } else if (subMesh != nullptr && !subMesh->roughnessTexturePath.empty()) {
            roughnessView =
                GetTexture(subMesh->roughnessTexturePath, TextureUsage::Data).GetView();
        }
        if (!metallicOverridePath.empty()) {
            metallicView = GetTexture(metallicOverridePath, TextureUsage::Data).GetView();
        } else if (subMesh != nullptr && subMesh->hasEmbeddedMetallicTexture) {
            metallicView = subMesh->embeddedMetallicTexture.GetView();
        } else if (subMesh != nullptr && !subMesh->metallicTexturePath.empty()) {
            metallicView =
                GetTexture(subMesh->metallicTexturePath, TextureUsage::Data).GetView();
        }
        if (!ambientOcclusionOverridePath.empty()) {
            ambientOcclusionView =
                GetTexture(ambientOcclusionOverridePath, TextureUsage::Data).GetView();
        } else if (subMesh != nullptr && subMesh->hasEmbeddedAmbientOcclusionTexture) {
            ambientOcclusionView = subMesh->embeddedAmbientOcclusionTexture.GetView();
        } else if (subMesh != nullptr && !subMesh->ambientOcclusionTexturePath.empty()) {
            ambientOcclusionView =
                GetTexture(subMesh->ambientOcclusionTexturePath, TextureUsage::Data).GetView();
        }
        if (subMesh != nullptr) {
            if (subMesh->hasEmbeddedEmissiveTexture) {
                emissiveView = subMesh->embeddedEmissiveTexture.GetView();
            } else if (!subMesh->emissiveTexturePath.empty()) {
                emissiveView = GetModelTexture(subMesh->emissiveTexturePath).GetView();
            }
        }
        context->PSSetShaderResources(6, 1, &normalView);
        context->PSSetShaderResources(7, 1, &roughnessView);
        context->PSSetShaderResources(8, 1, &metallicView);
        context->PSSetShaderResources(11, 1, &emissiveView);
        context->PSSetShaderResources(13, 1, &ambientOcclusionView);
    };
    // サブメッシュ側の発光定数（色×強さをリニアへ変換し、テクスチャ有無を添える）。
    const auto emissiveParamsOf = [](Mesh::SubMesh* subMesh) {
        if (subMesh == nullptr || subMesh->emissiveIntensity <= 0.0f) {
            return Core::Color{0.0f, 0.0f, 0.0f, 0.0f};
        }
        const Core::Vec3 emissive = ComputeEmissive(
            {subMesh->emissiveColor.r, subMesh->emissiveColor.g, subMesh->emissiveColor.b},
            subMesh->emissiveIntensity, {1.0f, 1.0f, 1.0f});
        const bool hasTexture =
            subMesh->hasEmbeddedEmissiveTexture || !subMesh->emissiveTexturePath.empty();
        return Core::Color{emissive.x, emissive.y, emissive.z, hasTexture ? 1.0f : 0.0f};
    };
    // マテリアルのスカラー値を解決する。アセット割り当て時はアセット値、
    // インライン時は上書き値（-1 ならサブメッシュ値、無ければ既定値）。
    // 戻り値は materialParams（x: 粗さ、y: 金属度、z: 法線スケール、
    // w: 法線マップ有効）で、AOの強さは aoStrength へ書く。
    const auto materialParamsOf = [&material, &normalOverridePath](Mesh::SubMesh* subMesh,
                                                                   float& aoStrength) {
        float roughness = 0.5f;
        float metallic = 0.0f;
        float normalScale = 1.0f;
        aoStrength = 1.0f;
        if (material.asset != nullptr) {
            roughness = material.asset->roughness;
            metallic = material.asset->metallic;
            normalScale = material.asset->normalScale;
            aoStrength = material.asset->ambientOcclusion;
        } else {
            roughness = material.roughnessOverride >= 0.0f
                            ? material.roughnessOverride
                            : (subMesh != nullptr ? subMesh->roughness : 0.5f);
            metallic = material.metallicOverride >= 0.0f
                           ? material.metallicOverride
                           : (subMesh != nullptr ? subMesh->metallic : 0.0f);
            normalScale = material.normalScaleOverride >= 0.0f
                              ? material.normalScaleOverride
                              : (subMesh != nullptr ? subMesh->normalScale : 1.0f);
            aoStrength = material.ambientOcclusionOverride >= 0.0f
                             ? material.ambientOcclusionOverride
                             : (subMesh != nullptr ? subMesh->ambientOcclusion : 1.0f);
        }
        const bool hasNormalMap =
            !normalOverridePath.empty() ||
            (subMesh != nullptr && (subMesh->hasEmbeddedNormalTexture ||
                                    !subMesh->normalTexturePath.empty()));
        aoStrength = ClampMaterialScalar(aoStrength, 0.0f, 1.0f, 1.0f);
        return Core::Color{ClampMaterialScalar(roughness, 0.0f, 1.0f, 0.5f),
                           ClampMaterialScalar(metallic, 0.0f, 1.0f, 0.0f),
                           ClampMaterialScalar(normalScale, 0.0f, 4.0f, 1.0f),
                           hasNormalMap ? 1.0f : 0.0f};
    };

    // LOD段のインデックスバッファを選ぶ（範囲外はLOD0）。
    const Mesh::LodLevel* lod =
        (lodLevel > 0 && lodLevel <= static_cast<int>(mesh.lodLevels.size()))
            ? &mesh.lodLevels[static_cast<std::size_t>(lodLevel - 1)]
            : nullptr;
    mesh.vertexBuffer.Bind(context);
    if (lod != nullptr) {
        lod->indexBuffer.Bind(context);
    } else {
        mesh.indexBuffer.Bind(context);
    }
    context->IASetPrimitiveTopology(topology);
    if (useSubMeshTextures && !mesh.subMeshes.empty()) {
        // 呼び出し側が設定したブレンドステート（半透明パスの合成など）を
        // 退避し、切り抜き描画の後でその設定へ戻す。
        Microsoft::WRL::ComPtr<ID3D11BlendState> savedBlendState;
        float savedBlendFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        UINT savedSampleMask = 0xFFFFFFFF;
        context->OMGetBlendState(savedBlendState.GetAddressOf(), savedBlendFactor,
                                 &savedSampleMask);
        // サブメッシュごとにテクスチャを切り替えて描く。
        for (std::size_t subIndex = 0; subIndex < mesh.subMeshes.size(); ++subIndex) {
            Mesh::SubMesh& subMesh = mesh.subMeshes[subIndex];
            const int alphaMode = SubMeshAlphaMode(subMesh, texture);
            const bool isTransparent = alphaMode == 2;
            if (isTransparent != transparentPass) {
                continue; // 不透明パスと半透明パスで分ける
            }
            Graphics::Texture* subTexture = &texture;
            if (subMesh.hasEmbeddedTexture) {
                subTexture = &subMesh.embeddedTexture;
            } else if (!subMesh.texturePath.empty()) {
                subTexture = &GetModelTexture(subMesh.texturePath);
            }
            ID3D11ShaderResourceView* view = subTexture->GetView();
            context->PSSetShaderResources(0, 1, &view);
            bindMaterialTextures(&subMesh);
            float aoStrength = 1.0f;
            constants.materialParams = materialParamsOf(&subMesh, aoStrength);
            constants.ambientParams.b = aoStrength;
            constants.ambientParams.a = normalIsBc5 ? 1.0f : 0.0f;
            constants.emissiveParams = emissiveParamsOf(&subMesh);
            // 切り抜きはMSAA有効時のみAlphaToCoverage、無効時はdiscard。
            // 半透明はブレンド（呼び出し側の設定をそのまま使う）。どちらも両面描画する。
            constants.alphaCutout = CutoutConstant(alphaMode == 1);
            const bool useAlphaToCoverage = constants.alphaCutout > 1.5f;
            m_constantBuffer.Update(context, &constants, sizeof(constants));
            context->RSSetState(alphaMode != 0 ? m_spriteRasterizerState.Get()
                                                   : m_defaultRasterizerState.Get());
            if (useAlphaToCoverage) {
                context->OMSetBlendState(m_alphaToCoverageBlendState.Get(), nullptr, 0xFFFFFFFF);
            }
            // LOD使用時は段ごとのサブメッシュ範囲で描く。
            const std::uint32_t drawCount =
                lod != nullptr ? lod->subMeshCounts[subIndex] : subMesh.indexCount;
            const std::uint32_t drawOffset =
                lod != nullptr ? lod->subMeshOffsets[subIndex] : subMesh.indexOffset;
            if (drawCount > 0) {
                context->DrawIndexed(drawCount, drawOffset, 0);
                CountDrawCall(drawCallKind);
            }
            if (useAlphaToCoverage) {
                context->OMSetBlendState(savedBlendState.Get(), savedBlendFactor,
                                         savedSampleMask);
            }
        }
        context->RSSetState(m_defaultRasterizerState.Get());
        return;
    }
    if (transparentPass) {
        return; // サブメッシュを持たないメッシュは不透明パスでのみ描く
    }
    // 不透明メッシュ・グリッド・ワイヤーフレームは既定ラスタライザで描く
    // （MultisampleEnable有効。FL10.0でもMSAAが効く）。
    context->RSSetState(m_defaultRasterizerState.Get());
    bindMaterialTextures(nullptr);
    float aoStrength = 1.0f;
    constants.materialParams = materialParamsOf(nullptr, aoStrength);
    constants.ambientParams.b = aoStrength;
    constants.ambientParams.a = normalIsBc5 ? 1.0f : 0.0f;
    constants.emissiveParams = emissiveParamsOf(nullptr);
    m_constantBuffer.Update(context, &constants, sizeof(constants));
    ID3D11ShaderResourceView* view = texture.GetView();
    context->PSSetShaderResources(0, 1, &view);
    context->DrawIndexed(lod != nullptr ? lod->indexBuffer.GetCount()
                                        : mesh.indexBuffer.GetCount(),
                         0, 0);
    CountDrawCall(drawCallKind);
}

void SceneRenderer::DrawSprites(const Scene& scene, const Core::Mat4& view,
                                const Core::Mat4& viewProjection) {
    struct Draw {
        const Entity* entity;
        Core::Mat4 world;
        float viewZ;
        int sortingOrder;
        bool isText;
    };
    std::vector<Draw> draws;
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.spriteRenderer && !entity.textRenderer) {
            continue;
        }
        const Core::Mat4 world = WorldMatrixOf(scene, entity);
        const Core::Vec3 worldPosition{world.m[3][0], world.m[3][1], world.m[3][2]};
        const Core::Vec3 viewPosition = Core::Mat4TransformPoint(view, worldPosition);
        if (entity.spriteRenderer) {
            draws.push_back({&entity, world, viewPosition.z,
                             entity.spriteRenderer->sortingOrder, false});
        }
        if (entity.textRenderer) {
            draws.push_back({&entity, world, viewPosition.z,
                             entity.textRenderer->sortingOrder, true});
        }
    }
    if (draws.empty()) {
        return;
    }
    // sortingOrder の小さい順、同順位は奥（viewZが大きい）から描く。
    std::sort(draws.begin(), draws.end(), [](const Draw& a, const Draw& b) {
        if (a.sortingOrder != b.sortingOrder) {
            return a.sortingOrder < b.sortingOrder;
        }
        return a.viewZ > b.viewZ;
    });

    ID3D11DeviceContext* context = m_graphics->GetContext();
    m_spriteVertexShader.Bind(context);
    m_spritePixelShader.Bind(context);
    m_spriteConstantBuffer.BindVertexShader(context, 0);
    m_spriteConstantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    context->OMSetBlendState(m_spriteBlendState.Get(), nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(m_spriteDepthState.Get(), 0);
    context->RSSetState(m_spriteRasterizerState.Get());
    m_spriteQuadMesh.vertexBuffer.Bind(context);
    m_spriteQuadMesh.indexBuffer.Bind(context);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    const Core::Mat4& viewMatrix = view; // ラムダの引数 view（SRV）と名前が重なるため別名で捕捉する
    const auto drawQuad = [this, context, &viewMatrix](const Core::Mat4& model,
                                                       const Core::Mat4& viewProjection,
                                                       const Core::Color& tint, float uvScaleX,
                                                       float uvScaleY, float uvOffsetX,
                                                       float uvOffsetY,
                                                       ID3D11ShaderResourceView* view) {
        SpriteConstants constants;
        constants.mvp = Core::Mat4Multiply(model, viewProjection);
        constants.world = model;
        constants.view = viewMatrix;
        constants.tint = tint;
        constants.uvScaleX = uvScaleX;
        constants.uvScaleY = uvScaleY;
        constants.uvOffsetX = uvOffsetX;
        constants.uvOffsetY = uvOffsetY;
        constants.postParams = {m_hdrOutput ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        FillFogConstants(constants.fogColor, constants.fogParams, true);
        m_spriteConstantBuffer.Update(context, &constants, sizeof(constants));
        context->PSSetShaderResources(0, 1, &view);
        context->DrawIndexed(m_spriteQuadMesh.indexBuffer.GetCount(), 0, 0);
        CountDrawCall(DrawCallKind::Main);
    };

    for (const Draw& draw : draws) {
        if (!draw.isText) {
            const SpriteRendererComponent& sprite = *draw.entity->spriteRenderer;
            const Core::Mat4 model = Core::Mat4Multiply(
                Core::Mat4Scaling(sprite.size.x, sprite.size.y, 1.0f), draw.world);
            Graphics::Texture& texture = sprite.texturePath.empty()
                                             ? m_whiteTexture
                                             : GetTexture(sprite.texturePath, TextureUsage::Sprite);
            drawQuad(model, viewProjection, sprite.color, sprite.flipX ? -1.0f : 1.0f,
                     sprite.flipY ? -1.0f : 1.0f, sprite.flipX ? 1.0f : 0.0f,
                     sprite.flipY ? 1.0f : 0.0f, texture.GetView());
            continue;
        }

        // テキスト: グリフごとにアトラスの部分矩形を描く。
        const TextRendererComponent& text = *draw.entity->textRenderer;
        FontEntry& fontEntry = GetFont(text.fontPath);
        if (fontEntry.loadFailed) {
            continue;
        }
        const auto alignment = text.alignment == TextAlignment::Center
                                   ? Font::Alignment::Center
                                   : text.alignment == TextAlignment::Right
                                         ? Font::Alignment::Right
                                         : Font::Alignment::Left;
        const std::vector<Font::Quad> quads =
            fontEntry.font.LayoutText(text.text, text.size, alignment);
        if (quads.empty()) {
            continue;
        }
        if (fontEntry.font.ConsumeAtlasDirty()) {
            fontEntry.atlasTexture.CreateFromPixels(
                m_graphics->GetDevice(), fontEntry.font.GetAtlasPixels().data(),
                Font::kAtlasSize, Font::kAtlasSize);
        }
        for (const Font::Quad& quad : quads) {
            const float width = quad.x1 - quad.x0;
            const float height = quad.y1 - quad.y0;
            const Core::Mat4 model = Core::Mat4Multiply(
                Core::Mat4Multiply(Core::Mat4Scaling(width, height, 1.0f),
                                   Core::Mat4Translation((quad.x0 + quad.x1) * 0.5f,
                                                         (quad.y0 + quad.y1) * 0.5f, 0.0f)),
                draw.world);
            drawQuad(model, viewProjection, text.color, quad.u1 - quad.u0, quad.v1 - quad.v0,
                     quad.u0, quad.v0, fontEntry.atlasTexture.GetView());
        }
    }

    // 後続の描画（選択枠など）のために既定状態へ戻す。
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
}

void SceneRenderer::DrawParticles(const Scene& scene, const ParticleSystem& particles,
                                  const Core::Mat4& view, const Core::Mat4& viewProjection) {
    struct EmitterDraw {
        const Entity* entity;
        const std::vector<Particle>* list;
        int sortingOrder;
    };
    std::vector<EmitterDraw> draws;
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.particleEmitter) {
            continue;
        }
        const std::vector<Particle>* list = particles.GetParticles(entity.id);
        if (list && !list->empty()) {
            draws.push_back({&entity, list, entity.particleEmitter->sortingOrder});
        }
    }
    if (draws.empty()) {
        return;
    }
    std::sort(draws.begin(), draws.end(),
              [](const EmitterDraw& a, const EmitterDraw& b) {
                  return a.sortingOrder < b.sortingOrder;
              });

    ID3D11DeviceContext* context = m_graphics->GetContext();
    m_spriteVertexShader.Bind(context);
    m_spritePixelShader.Bind(context);
    m_spriteConstantBuffer.BindVertexShader(context, 0);
    m_spriteConstantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    context->OMSetDepthStencilState(m_spriteDepthState.Get(), 0);
    context->RSSetState(m_spriteRasterizerState.Get());
    m_particleVertexBuffer.Bind(context);
    m_particleIndexBuffer.Bind(context);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 頂点はワールド座標で作るため、定数バッファのMVPは ViewProjection のみ。
    // フォグの視点深度もワールド座標からそのまま求める（world は単位行列）。
    SpriteConstants constants;
    constants.mvp = viewProjection;
    constants.view = view;
    constants.tint = kWhite;
    constants.uvScaleX = 1.0f;
    constants.uvScaleY = 1.0f;
    constants.uvOffsetX = 0.0f;
    constants.uvOffsetY = 0.0f;
    constants.postParams = {m_hdrOutput ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    FillFogConstants(constants.fogColor, constants.fogParams, true);
    m_spriteConstantBuffer.Update(context, &constants, sizeof(constants));

    // カメラの右・上ベクトル（ビルボード用）。行ベクトル方式ではビューの列が基底になる。
    const Core::Vec3 cameraRight{view.m[0][0], view.m[1][0], view.m[2][0]};
    const Core::Vec3 cameraUp{view.m[0][1], view.m[1][1], view.m[2][1]};
    const Core::Vec3 normal{0.0f, 0.0f, -1.0f};

    std::vector<Vertex> vertices;
    for (const EmitterDraw& draw : draws) {
        const ParticleEmitterComponent& emitter = *draw.entity->particleEmitter;
        const Core::Mat4 world = WorldMatrixOf(scene, *draw.entity);
        const float worldScale =
            Core::Mat4TransformDirection(world, {1.0f, 0.0f, 0.0f}).Length();

        vertices.clear();
        vertices.reserve(draw.list->size() * 4);
        for (const Particle& particle : *draw.list) {
            const Core::Vec3 center = emitter.worldSpace
                                          ? particle.position
                                          : Core::Mat4TransformPoint(world, particle.position);
            const float size = ParticleSystem::EvaluateSize(emitter, particle) *
                               (emitter.worldSpace ? 1.0f : worldScale) * 0.5f;
            if (size <= 0.0f) {
                continue;
            }
            const float cosR = std::cos(particle.rotation);
            const float sinR = std::sin(particle.rotation);
            const Core::Vec3 right = (cameraRight * cosR + cameraUp * sinR) * size;
            const Core::Vec3 up = (cameraUp * cosR - cameraRight * sinR) * size;
            const Core::Color color = ParticleSystem::EvaluateColor(emitter, particle);
            vertices.push_back({center - right + up, normal, {0.0f, 0.0f}, color});
            vertices.push_back({center + right + up, normal, {1.0f, 0.0f}, color});
            vertices.push_back({center + right - up, normal, {1.0f, 1.0f}, color});
            vertices.push_back({center - right - up, normal, {0.0f, 1.0f}, color});
        }
        if (vertices.empty()) {
            continue;
        }
        const bool additive = emitter.blendMode == ParticleBlendMode::Additive;
        context->OMSetBlendState(additive ? m_additiveBlendState.Get()
                                          : m_spriteBlendState.Get(),
                                 nullptr, 0xFFFFFFFF);
        // 加算合成ではフォグ色を足さず寄与を弱める（シェーダ側で切り替える）。
        constants.postParams.g = additive ? 1.0f : 0.0f; // y成分（加算合成のフォグ減衰）
        m_spriteConstantBuffer.Update(context, &constants, sizeof(constants));
        Graphics::Texture& texture = emitter.texturePath.empty()
                                         ? m_particleTexture
                                         : GetTexture(emitter.texturePath, TextureUsage::Sprite);
        ID3D11ShaderResourceView* view2 = texture.GetView();
        context->PSSetShaderResources(0, 1, &view2);
        m_particleVertexBuffer.Update(context, vertices.data(),
                                      static_cast<std::uint32_t>(vertices.size()));
        const std::uint32_t quadCount = m_particleVertexBuffer.GetCount() / 4;
        context->DrawIndexed(quadCount * 6, 0, 0);
        CountDrawCall(DrawCallKind::Main);
    }

    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
}

void SceneRenderer::DrawSky(const Scene& scene, const Core::Mat4& viewProjection) {
    const SkySettings& sky = scene.sky;
    if (!sky.enabled) {
        return;
    }
    ID3D11DeviceContext* context = m_graphics->GetContext();

    SkyConstants constants;
    constants.inverseViewProjection = Core::Mat4Inverse(viewProjection);
    constants.zenithColor = SkyColorToLinear(sky.zenithColor);
    constants.horizonColor = SkyColorToLinear(sky.horizonColor);
    constants.groundColor = SkyColorToLinear(sky.groundColor);

    // 太陽は平行光源の向き（ライトへの方向）に置く。ライトが無い場合は
    // Render() が設定した既定の向きを使う。
    Core::Vec3 sunDirection{m_lightDirection.r, m_lightDirection.g, m_lightDirection.b};
    sunDirection = sunDirection.Normalized();
    if (sunDirection.Length() <= 0.0f) {
        sunDirection = Core::Vec3{0.4f, 0.8f, -0.3f}.Normalized();
    }
    constants.sunDirection = {sunDirection.x, sunDirection.y, sunDirection.z,
                              sky.sunEnabled ? 1.0f : 0.0f};
    const Core::Color sunLinear = SkyColorToLinear(m_lightColor);
    // 非有限のライト強さ・太陽倍率で定数が NaN にならないようにする。
    const float lightIntensity = SkyClampFinite(m_lightDirection.a, 0.0f, 10000.0f, 0.0f);
    const float sunScale =
        lightIntensity * SkyClampFinite(sky.sunIntensity, 0.0f, 10.0f, 1.0f);
    constants.sunColor = {sunLinear.r * sunScale, sunLinear.g * sunScale,
                          sunLinear.b * sunScale, 1.0f};

    // パノラマ画像が読めない場合はグラデーションへフォールバックする。
    bool useTexture = false;
    Graphics::Texture* skyTexture = &m_whiteTexture;
    if (sky.useTexture && !sky.texturePath.empty()) {
        if (Graphics::Texture* loaded = GetSkyTexture(sky.texturePath)) {
            skyTexture = loaded;
            useTexture = true;
        }
    }
    const float cosRadius = std::cos(
        SkyClampFinite(sky.sunSizeDegrees, 0.1f, 30.0f, 1.5f) * kSkyPi / 180.0f);
    constants.skyParams = {SkyClampFinite(sky.gradientExponent, 0.05f, 8.0f, 0.6f),
                           cosRadius, useTexture ? 1.0f : 0.0f,
                           m_hdrOutput ? 1.0f : 0.0f};

    m_skyVertexShader.Bind(context);
    m_skyPixelShader.Bind(context);
    m_skyConstantBuffer.BindVertexShader(context, 0);
    m_skyConstantBuffer.BindPixelShader(context, 0);
    m_skyConstantBuffer.Update(context, &constants, sizeof(constants));
    // サンプラーは繰り返し（Wrap）であり、パノラマの経度の継ぎ目が繋がる。
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    ID3D11ShaderResourceView* skyView = skyTexture->GetView();
    context->PSSetShaderResources(0, 1, &skyView);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    // 深度テストのみ（書き込みなし）で最遠深度に描くため、不透明形状の
    // 後ろにだけ現れる。ステンシルは使わない（選択輪郭へ影響しない）。
    context->OMSetDepthStencilState(m_spriteDepthState.Get(), 0);
    context->RSSetState(m_spriteRasterizerState.Get());
    m_spriteQuadMesh.vertexBuffer.Bind(context);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->Draw(3, 0);
    CountDrawCall(DrawCallKind::Main);

    // 後続のメッシュ描画のために本体シェーダのバインドへ戻す。
    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    {
        ID3D11ShaderResourceView* shadowView = m_shadowEnabled ? m_shadowView.Get() : nullptr;
        context->PSSetShaderResources(5, 1, &shadowView);
        context->PSSetSamplers(1, 1, m_shadowSampler.GetAddressOf());
    }
    BindLightingBuffers(context);
    {
        // 環境マップ（IBL用）をバインドする。無効時はSRVを外し、
        // シェーダ側の分岐で従来の半球環境光になる。
        ID3D11ShaderResourceView* iblViews[2] = {
            m_iblActive ? m_irradianceView.Get() : nullptr,
            m_iblActive ? m_prefilteredView.Get() : nullptr};
        context->PSSetShaderResources(9, 2, iblViews);
        context->PSSetSamplers(2, 1, m_iblSamplerState.GetAddressOf());
    }
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
}

bool SceneRenderer::EnsureCubeTexture(
    std::uint32_t baseSize, std::uint32_t mipLevels,
    Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view) {
    if (!m_graphics || baseSize == 0 || mipLevels == 0) {
        return false;
    }
    ID3D11Device* device = m_graphics->GetDevice();
    if (!texture) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = baseSize;
        desc.Height = baseSize;
        desc.MipLevels = mipLevels;
        desc.ArraySize = 6;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
            Core::LogError("CreateTexture2D (environment cube map) failed");
            return false;
        }
    }
    if (!view) {
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        viewDesc.TextureCube.MostDetailedMip = 0;
        viewDesc.TextureCube.MipLevels = mipLevels;
        if (FAILED(device->CreateShaderResourceView(texture.Get(), &viewDesc, &view))) {
            Core::LogError("CreateShaderResourceView (environment cube map) failed");
            texture.Reset();
            return false;
        }
    }
    return true;
}

void SceneRenderer::UploadPreparedCubeMap(const CubeHalfUploadData& data,
                                          ID3D11Texture2D* texture,
                                          std::uint32_t mipLevels) {
    // 準備済みデータを送るだけであり、確保を伴わないため途中で失敗しない
    // （サブリソース番号は 面 * ミップ数 + ミップ）。
    ID3D11DeviceContext* context = m_graphics->GetContext();
    for (const CubeHalfUploadData::Subresource& subresource : data.subresources) {
        const UINT subresourceIndex = D3D11CalcSubresource(
            subresource.levelIndex, static_cast<UINT>(subresource.face), mipLevels);
        context->UpdateSubresource(texture, subresourceIndex, nullptr,
                                   subresource.halfPixels.data(), subresource.size * 8, 0);
    }
}

bool SceneRenderer::EnsureEnvironmentMaps(const Scene& scene) {
    if (!m_graphics || !m_iblSamplerState) {
        return false;
    }
    // パノラマ指定時は読み込みを進める（完了まではグラデーションの環境で描く）。
    bool panoramaReady = false;
    if (scene.sky.useTexture && !scene.sky.texturePath.empty()) {
        GetSkyTexture(scene.sky.texturePath);
        panoramaReady = m_skyTextureReady && m_skyTexturePath == scene.sky.texturePath &&
                        m_skyPanoramaPixels.IsValid();
    }
    const IblFingerprint fingerprint = MakeIblFingerprint(scene.sky, panoramaReady);
    if (m_envMapsReady && fingerprint == m_envFingerprint) {
        // 指紋が生成済みの値へ戻った。ゲートに残った待ち回数を捨てないと、
        // 次のドラッグで上限より早く生成が走ってしまう。
        m_envRegenerationGate.Reset();
        return true;
    }
    if (m_envFailed && fingerprint == m_envFailedFingerprint) {
        // 同じ条件で失敗済み。クールダウン中は再試行しないが、経過したら
        // 再試行を許す（一時的な確保失敗で恒久無効化しないため）。
        // 古いマップが使える間はそれで描き続ける。
        if (!m_envRetryCooldown.TickAndShouldRetry()) {
            return m_envMapsReady;
        }
        m_envFailed = false;
    }
    // スカイ色のドラッグ中など指紋が連続変化する間は生成を先送りし、
    // 古いマップで描く（生成はメインスレッドを数百ms占有するため）。
    if (!m_envRegenerationGate.ShouldRegenerateNow(fingerprint, m_envMapsReady)) {
        return m_envMapsReady;
    }

    // 生成に失敗したときの扱い: 古いマップがあればそれを使い続け、
    // 無ければ従来の半球環境光へ落とす。失敗指紋と再試行間隔を記録する。
    const auto failGeneration = [this, &fingerprint]() {
        m_envFailedFingerprint = fingerprint;
        m_envFailed = true;
        m_envRetryCooldown.Arm(600);
        m_envRegenerationGate.Reset();
        // 両方のビューが揃った古いマップがある場合だけ使い続ける
        // （下の順序により片方だけ更新された状態は生じないが、
        // 初回生成の途中失敗でも未完成マップを使わないための保険）。
        m_envMapsReady = m_envMapsReady && m_irradianceView && m_prefilteredView;
        return m_envMapsReady;
    };

    // 環境マップ生成の失敗（確保失敗等）で描画全体を落とさない。
    // 順序は「両マップ分の確保と変換 → 両テクスチャの確保 →
    // アップロード」とし、失敗しうる処理をすべてアップロードより前に
    // 済ませる。変換とアップロードを交互に行うと、後段の確保失敗で
    // 新旧が混ざったマップが使われ続けてしまうため。
    try {
        const EnvironmentMaps maps = GenerateEnvironmentMaps(
            scene.sky, panoramaReady ? &m_skyPanoramaPixels : nullptr);
        CubeHalfUploadData irradianceData;
        CubeHalfUploadData prefilteredData;
        if (!maps.IsValid() ||
            !PrepareCubeHalfUploadData(maps.irradiance, irradianceData) ||
            !PrepareCubeHalfUploadData(maps.prefiltered, prefilteredData)) {
            return failGeneration();
        }
        const std::uint32_t irradianceMips =
            static_cast<std::uint32_t>(maps.irradiance.levels.size());
        const std::uint32_t prefilteredMips =
            static_cast<std::uint32_t>(maps.prefiltered.levels.size());
        if (!EnsureCubeTexture(maps.irradiance.levels[0].size, irradianceMips,
                               m_irradianceTexture, m_irradianceView) ||
            !EnsureCubeTexture(maps.prefiltered.levels[0].size, prefilteredMips,
                               m_prefilteredTexture, m_prefilteredView)) {
            return failGeneration();
        }
        // アップロード先テクスチャをSRVとしてバインドしたまま更新しない
        // （前フレームのバインドが残っている場合に備える）。
        ID3D11ShaderResourceView* nullIblViews[2] = {nullptr, nullptr};
        m_graphics->GetContext()->PSSetShaderResources(9, 2, nullIblViews);
        // ここからは確保を伴わない送信のみであり、途中で失敗しない。
        UploadPreparedCubeMap(irradianceData, m_irradianceTexture.Get(), irradianceMips);
        UploadPreparedCubeMap(prefilteredData, m_prefilteredTexture.Get(), prefilteredMips);
    } catch (const std::exception& error) {
        Core::LogError(std::string("Environment map generation failed: ") + error.what());
        return failGeneration();
    } catch (...) {
        Core::LogError("Environment map generation failed: unknown error");
        return failGeneration();
    }
    m_envFingerprint = fingerprint;
    m_envMapsReady = true;
    m_envFailed = false;
    m_envRetryCooldown.Reset();
    return true;
}

bool SceneRenderer::EnsurePostProcessTargets(std::uint32_t width, std::uint32_t height,
                                             int samples) {
    if (!m_postProcessAvailable || width == 0 || height == 0 || samples < 1) {
        return false;
    }
    // 同じ条件の組があればそれを使い、無ければ古い方の組を作り直す。
    for (int i = 0; i < 2; ++i) {
        const HdrTarget& candidate = m_postTargetSets[i].hdr;
        if (candidate.width == width && candidate.height == height &&
            candidate.samples == samples && candidate.renderView &&
            candidate.resolvedView && candidate.depthView) {
            m_activePostTargetSet = i;
            return true;
        }
    }
    if (m_postFailedWidth == width && m_postFailedHeight == height &&
        m_postFailedSamples == samples) {
        // 同じ条件で失敗済み。クールダウン中は再試行しないが、経過したら
        // 再試行を許す（一時的な確保失敗で恒久無効化しないため）。
        if (!m_postRetryCooldown.TickAndShouldRetry()) {
            return false;
        }
        m_postFailedWidth = 0;
        m_postFailedHeight = 0;
        m_postFailedSamples = 0;
    }
    const int targetSetIndex = 1 - m_activePostTargetSet;

    ID3D11Device* device = m_graphics->GetDevice();
    const auto fail = [this, width, height, samples, targetSetIndex]() {
        m_postTargetSets[targetSetIndex] = PostTargetSet{};
        m_postFailedWidth = width;
        m_postFailedHeight = height;
        m_postFailedSamples = samples;
        m_postRetryCooldown.Arm(600);
        Core::LogError("Post process target creation failed; falling back to direct rendering");
        return false;
    };

    // 浮動小数点ターゲットが描画先・サンプル数として使えるか確認する。
    // MSAAのサンプル数は表示用ターゲットと一致させる（深度バッファを
    // 共有して輪郭描画の遮蔽を従来どおりにするため）。対応しない場合は
    // 従来経路へフォールバックする。
    UINT formatSupport = 0;
    if (FAILED(device->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT, &formatSupport)) ||
        (formatSupport & D3D11_FORMAT_SUPPORT_RENDER_TARGET) == 0 ||
        (formatSupport & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) == 0) {
        return fail();
    }
    if (samples > 1) {
        UINT qualityLevels = 0;
        if ((formatSupport & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET) == 0 ||
            FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT,
                                                         static_cast<UINT>(samples),
                                                         &qualityLevels)) ||
            qualityLevels == 0 ||
            FAILED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT,
                                                         static_cast<UINT>(samples),
                                                         &qualityLevels)) ||
            qualityLevels == 0) {
            return fail();
        }
    }

    HdrTarget fresh;
    fresh.width = width;
    fresh.height = height;
    fresh.samples = samples;
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = static_cast<UINT>(samples);
        desc.SampleDesc.Quality = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        // 1サンプル時は解決先を兼ねるためSRVとしても使えるようにする。
        desc.BindFlags = D3D11_BIND_RENDER_TARGET |
                         (samples == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &fresh.renderTexture)) ||
            FAILED(device->CreateRenderTargetView(fresh.renderTexture.Get(), nullptr,
                                                  &fresh.renderView))) {
            return fail();
        }
        if (samples > 1) {
            // MSAAテクスチャはSRVとして直接読めないため、解決先を用意する。
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &fresh.resolvedTexture)) ||
                FAILED(device->CreateShaderResourceView(fresh.resolvedTexture.Get(), nullptr,
                                                       &fresh.resolvedView))) {
                return fail();
            }
        } else if (FAILED(device->CreateShaderResourceView(fresh.renderTexture.Get(), nullptr,
                                                           &fresh.resolvedView))) {
            return fail();
        }
    }
    {
        // ステンシル付き深度（選択輪郭のステンシル描画に使う）。
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.SampleDesc.Count = static_cast<UINT>(samples);
        desc.SampleDesc.Quality = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &fresh.depthTexture)) ||
            FAILED(device->CreateDepthStencilView(fresh.depthTexture.Get(), nullptr,
                                                  &fresh.depthView))) {
            return fail();
        }
    }

    std::vector<BloomLevel> levels;
    for (const auto& [levelWidth, levelHeight] : ComputeBloomLevelSizes(width, height)) {
        BloomLevel level;
        level.width = levelWidth;
        level.height = levelHeight;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = levelWidth;
        desc.Height = levelHeight;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &level.texture)) ||
            FAILED(device->CreateRenderTargetView(level.texture.Get(), nullptr,
                                                 &level.renderView)) ||
            FAILED(device->CreateShaderResourceView(level.texture.Get(), nullptr, &level.view))) {
            return fail();
        }
        levels.push_back(std::move(level));
    }

    m_postTargetSets[targetSetIndex].hdr = std::move(fresh);
    m_postTargetSets[targetSetIndex].bloomLevels = std::move(levels);
    m_activePostTargetSet = targetSetIndex;
    m_postRetryCooldown.Reset();
    return true;
}

void SceneRenderer::ApplyPostProcess(const PostProcessSettings& settings,
                                     ID3D11RenderTargetView* outputTarget,
                                     const D3D11_VIEWPORT& outputViewport) {
    ID3D11DeviceContext* context = m_graphics->GetContext();
    PostProcessSettings clamped = settings;
    ClampPostProcessSettings(clamped);

    const auto setViewport = [context](std::uint32_t width, std::uint32_t height) {
        D3D11_VIEWPORT viewport{};
        viewport.Width = static_cast<float>(width);
        viewport.Height = static_cast<float>(height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
    };
    const auto unbindSources = [context]() {
        ID3D11ShaderResourceView* nullViews[2] = {nullptr, nullptr};
        context->PSSetShaderResources(0, 2, nullViews);
    };
    const auto drawFullscreen = [this, context](Graphics::PixelShader& pixelShader,
                                                ID3D11ShaderResourceView* source,
                                                ID3D11ShaderResourceView* bloom,
                                                const PostProcessConstants& constants) {
        pixelShader.Bind(context);
        m_postConstantBuffer.Update(context, &constants, sizeof(constants));
        context->PSSetShaderResources(0, 1, &source);
        context->PSSetShaderResources(1, 1, &bloom);
        context->Draw(3, 0);
        CountDrawCall(DrawCallKind::Main);
    };

    // 全画面三角形の描画状態（深度なし・カリングなし）。
    m_postVertexShader.Bind(context);
    m_postConstantBuffer.BindVertexShader(context, 0);
    m_postConstantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_postSamplerState.GetAddressOf());
    context->OMSetDepthStencilState(m_uiDepthState.Get(), 0);
    context->RSSetState(m_spriteRasterizerState.Get());
    m_spriteQuadMesh.vertexBuffer.Bind(context);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    HdrTarget& hdrTarget = m_postTargetSets[m_activePostTargetSet].hdr;
    std::vector<BloomLevel>& bloomLevels = m_postTargetSets[m_activePostTargetSet].bloomLevels;
    const bool useBloom = clamped.bloomEnabled && clamped.bloomIntensity > 0.0f &&
                          !bloomLevels.empty();
    if (useBloom) {
        PostProcessConstants constants;
        constants.params0 = {clamped.bloomThreshold, kBloomSoftKnee, clamped.bloomIntensity,
                             clamped.exposure};
        // 明るさ抽出（初段へ）。
        {
            BloomLevel& level = bloomLevels[0];
            unbindSources();
            context->OMSetRenderTargets(1, level.renderView.GetAddressOf(), nullptr);
            setViewport(level.width, level.height);
            context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
            constants.params1 = {0.0f, 0.0f, 1.0f / static_cast<float>(hdrTarget.width),
                                 1.0f / static_cast<float>(hdrTarget.height)};
            drawFullscreen(m_postBrightPixelShader, hdrTarget.resolvedView.Get(), nullptr,
                           constants);
        }
        // ダウンサンプル（段ごとに半分へ）。
        for (std::size_t i = 1; i < bloomLevels.size(); ++i) {
            BloomLevel& level = bloomLevels[i];
            BloomLevel& source = bloomLevels[i - 1];
            unbindSources();
            context->OMSetRenderTargets(1, level.renderView.GetAddressOf(), nullptr);
            setViewport(level.width, level.height);
            constants.params1 = {0.0f, 0.0f, 1.0f / static_cast<float>(source.width),
                                 1.0f / static_cast<float>(source.height)};
            drawFullscreen(m_postDownsamplePixelShader, source.view.Get(), nullptr, constants);
        }
        // アップサンプル（小さい段から大きい段へ加算合成で重ねる）。
        context->OMSetBlendState(m_postAdditiveBlendState.Get(), nullptr, 0xFFFFFFFF);
        for (std::size_t i = bloomLevels.size() - 1; i > 0; --i) {
            BloomLevel& level = bloomLevels[i - 1];
            BloomLevel& source = bloomLevels[i];
            unbindSources();
            context->OMSetRenderTargets(1, level.renderView.GetAddressOf(), nullptr);
            setViewport(level.width, level.height);
            constants.params1 = {0.0f, 0.0f, 1.0f / static_cast<float>(source.width),
                                 1.0f / static_cast<float>(source.height)};
            drawFullscreen(m_postUpsamplePixelShader, source.view.Get(), nullptr, constants);
        }
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    }

    // 最終合成を表示用ターゲットへ描く。深度はHDR側を付けたままにし、
    // 後続のグリッド・選択輪郭で遮蔽が従来どおり効くようにする
    // （合成自体は深度テストなしで深度を書き換えない）。
    unbindSources();
    context->OMSetRenderTargets(1, &outputTarget, hdrTarget.depthView.Get());
    context->RSSetViewports(1, &outputViewport);
    {
        PostProcessConstants constants;
        constants.params0 = {clamped.bloomThreshold, kBloomSoftKnee, clamped.bloomIntensity,
                             clamped.exposure};
        constants.params1 = {clamped.tonemapping ? 1.0f : 0.0f, useBloom ? 1.0f : 0.0f,
                             1.0f / static_cast<float>(hdrTarget.width),
                             1.0f / static_cast<float>(hdrTarget.height)};
        drawFullscreen(m_postCompositePixelShader, hdrTarget.resolvedView.Get(),
                       useBloom ? bloomLevels[0].view.Get() : nullptr, constants);
    }
    // 次フレームでHDRターゲットを描画先にできるよう、SRVのバインドを外す。
    unbindSources();
}

void SceneRenderer::DrawScreenUi(const Scene& scene, const ScreenUiSystem* screenUi,
                                 const std::vector<std::uint32_t>& selectedIds) {
    ID3D11DeviceContext* context = m_graphics->GetContext();
    D3D11_VIEWPORT viewport{};
    UINT viewportCount = 1;
    context->RSGetViewports(&viewportCount, &viewport);
    if (!std::isfinite(viewport.Width) || !std::isfinite(viewport.Height) ||
        viewport.Width <= 0.0f || viewport.Height <= 0.0f) {
        return;
    }
    const float screenWidth = viewport.Width;
    const float screenHeight = viewport.Height;
    const std::vector<UiDrawItem> items = CollectUiDrawItems(scene, screenWidth, screenHeight);
    if (items.empty()) {
        return;
    }
    const float uiScale = ComputeUiScale(screenWidth, screenHeight, scene.uiReferenceWidth,
                                         scene.uiReferenceHeight);

    m_spriteVertexShader.Bind(context);
    m_spritePixelShader.Bind(context);
    m_spriteConstantBuffer.BindVertexShader(context, 0);
    m_spriteConstantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    context->OMSetBlendState(m_spriteBlendState.Get(), nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(m_uiDepthState.Get(), 0);
    context->RSSetState(m_spriteRasterizerState.Get());
    m_spriteQuadMesh.vertexBuffer.Bind(context);
    m_spriteQuadMesh.indexBuffer.Bind(context);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 画面ピクセル座標（左上原点、+y下）からNDCへの変換。
    const Core::Mat4 pixelToNdc = Core::Mat4Multiply(
        Core::Mat4Scaling(2.0f / screenWidth, -2.0f / screenHeight, 1.0f),
        Core::Mat4Translation(-1.0f, 1.0f, 0.0f));
    const auto drawQuadPx = [this, context, &pixelToNdc](
                                float centerX, float centerY, float quadWidth, float quadHeight,
                                const Core::Color& tint, float uvScaleX, float uvScaleY,
                                float uvOffsetX, float uvOffsetY,
                                ID3D11ShaderResourceView* view) {
        // 非有限の座標・大きさは描かない（NaN は <= 比較を通り抜けるため）。
        if (!std::isfinite(centerX) || !std::isfinite(centerY) ||
            !std::isfinite(quadWidth) || !std::isfinite(quadHeight) ||
            quadWidth <= 0.0f || quadHeight <= 0.0f) {
            return;
        }
        SpriteConstants constants;
        // スプライト四角形はY上向き前提（+y側の頂点がUVの上端）で作られている。
        // ピクセル座標は+y下向きのため、Y拡縮を反転しないと上下が逆になる。
        constants.mvp = Core::Mat4Multiply(
            Core::Mat4Multiply(Core::Mat4Scaling(quadWidth, -quadHeight, 1.0f),
                               Core::Mat4Translation(centerX, centerY, 0.0f)),
            pixelToNdc);
        constants.tint = tint;
        constants.uvScaleX = uvScaleX;
        constants.uvScaleY = uvScaleY;
        constants.uvOffsetX = uvOffsetX;
        constants.uvOffsetY = uvOffsetY;
        // 画面固定UIは合成後の表示用ターゲットへ描くため、常に表示用色のまま出す。
        constants.postParams = {0.0f, 0.0f, 0.0f, 0.0f};
        m_spriteConstantBuffer.Update(context, &constants, sizeof(constants));
        context->PSSetShaderResources(0, 1, &view);
        context->DrawIndexed(m_spriteQuadMesh.indexBuffer.GetCount(), 0, 0);
        CountDrawCall(DrawCallKind::Main);
    };
    const auto drawRect = [&drawQuadPx](const UiRectF& rect, const Core::Color& tint,
                                        ID3D11ShaderResourceView* view) {
        drawQuadPx(rect.CenterX(), rect.CenterY(), rect.width, rect.height, tint, 1.0f, 1.0f,
                   0.0f, 0.0f, view);
    };

    // テキスト（Text要素とボタンラベル）を要素矩形内へ描く。
    // 横方向は alignment で寄せ、縦方向は Text が上寄せ、ボタンが中央寄せ。
    const auto drawUiText = [this, &drawQuadPx, uiScale](const UiElementComponent& element,
                                                         const UiRectF& rect, bool isButton) {
        if (element.text.empty()) {
            return;
        }
        FontEntry& fontEntry = GetFont(element.fontPath);
        if (fontEntry.loadFailed) {
            return;
        }
        const auto alignment = element.alignment == TextAlignment::Center
                                   ? Font::Alignment::Center
                                   : element.alignment == TextAlignment::Right
                                         ? Font::Alignment::Right
                                         : Font::Alignment::Left;
        const float fontPx = element.fontSize * uiScale;
        const std::vector<Font::Quad> quads =
            fontEntry.font.LayoutText(element.text, fontPx, alignment);
        if (quads.empty()) {
            return;
        }
        if (fontEntry.font.ConsumeAtlasDirty()) {
            fontEntry.atlasTexture.CreateFromPixels(
                m_graphics->GetDevice(), fontEntry.font.GetAtlasPixels().data(),
                Font::kAtlasSize, Font::kAtlasSize);
        }
        const float originX = alignment == Font::Alignment::Center
                                  ? rect.CenterX()
                                  : alignment == Font::Alignment::Right
                                        ? rect.x + rect.width
                                        : rect.x;
        float originY = rect.y; // 1行目の上端（LayoutText の y=0 に対応）
        if (isButton) {
            std::size_t lineCount = 1;
            for (const char ch : element.text) {
                if (ch == '\n') {
                    ++lineCount;
                }
            }
            const float blockHeight =
                static_cast<float>(lineCount) * fontEntry.font.GetLineHeight() * fontPx;
            originY = rect.y + (rect.height - blockHeight) * 0.5f;
        }
        for (const Font::Quad& quad : quads) {
            const float quadWidth = quad.x1 - quad.x0;
            const float quadHeight = quad.y1 - quad.y0;
            // Font::Quad の y は上が正のため、ピクセル座標では符号を反転する。
            drawQuadPx(originX + (quad.x0 + quad.x1) * 0.5f,
                       originY - (quad.y0 + quad.y1) * 0.5f, quadWidth, quadHeight,
                       element.textColor, quad.u1 - quad.u0, quad.v1 - quad.v0, quad.u0,
                       quad.v0, fontEntry.atlasTexture.GetView());
        }
    };

    for (const UiDrawItem& item : items) {
        const UiElementComponent& element = *item.entity->uiElement;
        if (element.kind == UiElementKind::Text) {
            drawUiText(element, item.rect, false);
            continue;
        }
        Graphics::Texture& texture = element.texturePath.empty()
                                         ? m_whiteTexture
                                         : GetTexture(element.texturePath, TextureUsage::Sprite);
        Core::Color tint = element.color;
        if (element.kind == UiElementKind::Button) {
            if (!element.interactable) {
                // 無効なボタンは暗く薄く見せる。
                tint = {tint.r * 0.5f, tint.g * 0.5f, tint.b * 0.5f, tint.a * 0.6f};
            } else if (screenUi) {
                switch (screenUi->GetButtonVisualState(item.entity->id)) {
                case UiButtonVisualState::Hover: tint = element.hoverColor; break;
                case UiButtonVisualState::Pressed: tint = element.pressedColor; break;
                case UiButtonVisualState::Normal: break;
                }
            }
        }
        drawRect(item.rect, tint, texture.GetView());
        if (element.kind == UiElementKind::Button) {
            drawUiText(element, item.rect, true);
        }
    }

    // 選択中UI要素の枠（画面空間の矩形で示す）。
    const Core::Color selectionColor{1.0f, 0.55f, 0.1f, 1.0f};
    constexpr float kFrameThickness = 2.0f;
    for (const std::uint32_t selectedId : selectedIds) {
        const Entity* selected = scene.FindEntity(selectedId);
        if (!selected || !selected->uiElement || !selected->uiElement->visible) {
            continue;
        }
        const UiRectF rect = ComputeUiRect(*selected->uiElement, screenWidth, screenHeight,
                                           scene.uiReferenceWidth, scene.uiReferenceHeight);
        ID3D11ShaderResourceView* view = m_whiteTexture.GetView();
        drawQuadPx(rect.CenterX(), rect.y, rect.width + kFrameThickness, kFrameThickness,
                   selectionColor, 1.0f, 1.0f, 0.0f, 0.0f, view);
        drawQuadPx(rect.CenterX(), rect.y + rect.height, rect.width + kFrameThickness,
                   kFrameThickness, selectionColor, 1.0f, 1.0f, 0.0f, 0.0f, view);
        drawQuadPx(rect.x, rect.CenterY(), kFrameThickness, rect.height + kFrameThickness,
                   selectionColor, 1.0f, 1.0f, 0.0f, 0.0f, view);
        drawQuadPx(rect.x + rect.width, rect.CenterY(), kFrameThickness,
                   rect.height + kFrameThickness, selectionColor, 1.0f, 1.0f, 0.0f, 0.0f,
                   view);
    }

    // 後続の描画（選択枠など）のために既定状態へ戻す。
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
}

Core::Mat4 SceneRenderer::WorldMatrixOf(const Scene& scene, const Entity& entity) {
    if (m_worldCacheScene != &scene) {
        m_worldCacheScene = &scene;
        m_worldCacheById.clear();
        m_worldCache.clear();
        m_worldCacheById.reserve(scene.GetEntities().size());
        for (const Entity& candidate : scene.GetEntities()) {
            m_worldCacheById.emplace(candidate.id, &candidate);
        }
    }
    const auto cached = m_worldCache.find(entity.id);
    if (cached != m_worldCache.end()) {
        return cached->second;
    }
    // 祖先を辿って未計算分を集め、ルート側から合成してメモ化する。
    // 循環した親子関係では GetWorldMatrix の打ち切り結果に合わせ、その都度計算する。
    std::vector<const Entity*> path;
    std::unordered_set<std::uint32_t> pathSet;
    const Entity* cursor = &entity;
    bool cyclic = false;
    while (cursor && m_worldCache.find(cursor->id) == m_worldCache.end()) {
        if (!pathSet.insert(cursor->id).second) {
            cyclic = true;
            break;
        }
        path.push_back(cursor);
        if (cursor->parentId == 0) {
            break;
        }
        const auto it = m_worldCacheById.find(cursor->parentId);
        cursor = it != m_worldCacheById.end() ? it->second : nullptr;
    }
    if (cyclic) {
        return scene.GetWorldMatrix(entity);
    }
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        const Entity* current = *it;
        Core::Mat4 world = Core::Mat4ComposeTRS(current->transform.position,
                                                current->transform.rotation,
                                                current->transform.scale);
        const auto parentIt = m_worldCache.find(current->parentId);
        if (current->parentId != 0 && parentIt != m_worldCache.end()) {
            world = Core::Mat4Multiply(world, parentIt->second);
        }
        m_worldCache[current->id] = world;
    }
    return m_worldCache[entity.id];
}

void SceneRenderer::Render(const Scene& scene, const Core::Mat4& view,
                           const Core::Mat4& projection,
                           const std::vector<std::uint32_t>& selectedIds, bool drawGrid,
                           bool gridOnXY, const ParticleSystem* particles,
                           const AnimationSystem* animation,
                           const ScreenUiSystem* screenUi, bool countDrawCalls,
                           const Core::Color& clearColor) {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    // 非同期読み込みが完了したテクスチャを描画前に反映する。
    ProcessCompletedTextureLoads();
    // 完了したLOD生成を描画前に反映する。
    ProcessLodResults();
    // マテリアルファイルの外部編集を描画前に反映する。
    RefreshMaterialCache();

    // ワールド行列キャッシュはフレームごとに作り直す（変換は毎フレーム変わる）。
    m_worldCacheScene = nullptr;
    m_worldCache.clear();
    m_worldCacheById.clear();

    // ドローコール計測を始める（サムネイル描画など Render 外の描画は数えない）。
    // countDrawCalls が false の場合は数えず、前回の計測結果を保持する。
    m_currentDrawCallStats = DrawCallStats{};
    m_countingDrawCalls = countDrawCalls;

    const Core::Mat4 viewProjection = Core::Mat4Multiply(view, projection);
    m_currentView = view;
    m_currentProjection = projection;

    // ライト: 全ライトを集め、Forward+ のクラスタ割り当てと影選択を行う。
    // 主方向性ライト（最小ID）が全体光と太陽の向きを決める。
    {
        D3D11_VIEWPORT lightViewport{};
        UINT lightViewportCount = 1;
        context->RSGetViewports(&lightViewportCount, &lightViewport);
        const std::uint32_t lightViewportWidth =
            lightViewportCount > 0 && std::isfinite(lightViewport.Width) &&
                    lightViewport.Width > 0.0f
                ? static_cast<std::uint32_t>(lightViewport.Width + 0.5f)
                : 0;
        const std::uint32_t lightViewportHeight =
            lightViewportCount > 0 && std::isfinite(lightViewport.Height) &&
                    lightViewport.Height > 0.0f
                ? static_cast<std::uint32_t>(lightViewport.Height + 0.5f)
                : 0;
        PrepareLights(scene, view, projection, lightViewportWidth, lightViewportHeight);
    }

    // IBL: 空から環境マップを用意する（スカイ設定変更時とパノラマ
    // 読み込み完了時だけ作り直す）。無効・強さ0・生成失敗の場合は
    // 従来の半球環境光で描く。
    {
        IblSettings iblSettings = scene.ibl;
        ClampIblSettings(iblSettings);
        m_iblIntensity = iblSettings.intensity;
        m_iblActive = iblSettings.enabled && iblSettings.intensity > 0.0f &&
                      EnsureEnvironmentMaps(scene);
    }

    // 距離フォグ: 設定を丸め、フォグ色を解決する。地平色追随でパノラマ
    // スカイを使う場合は、読み込み済みのパノラマから地平線の平均色を取る
    // （未読み込みの間はグラデーションの地平色で代用し、完了後に切り替わる）。
    {
        m_fogSettings = scene.fog;
        ClampFogSettings(m_fogSettings);
        m_fogActive = IsFogActive(m_fogSettings);
        const PanoramaPixels* panorama = nullptr;
        if (scene.sky.enabled && scene.sky.useTexture && !scene.sky.texturePath.empty()) {
            GetSkyTexture(scene.sky.texturePath); // 読み込み依頼と完了反映を進める
            if (m_skyTextureReady && m_skyTexturePath == scene.sky.texturePath &&
                m_skyPanoramaPixels.IsValid()) {
                panorama = &m_skyPanoramaPixels;
            }
        }
        m_fogColorLinear =
            ResolveFogColorLinear(m_fogSettings, scene.sky, clearColor, panorama);
    }

    // メッシュエンティティの描画情報を先に作る。スキニング入力はここで1回だけ
    // 計算し、影・本体・半透明・選択輪郭の全パスで同じポーズを使う。
    std::vector<RenderItem> renderItems;
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.meshRenderer) {
            continue;
        }
        RenderItem item;
        item.entity = &entity;
        switch (entity.meshRenderer->mesh) {
        case MeshType::Cube: item.mesh = &m_cubeMesh; break;
        case MeshType::Plane: item.mesh = &m_planeMesh; break;
        case MeshType::Cylinder: item.mesh = &m_cylinderMesh; break;
        case MeshType::Sphere: item.mesh = &m_sphereMesh; break;
        case MeshType::Custom: item.mesh = &GetModelMesh(entity.meshRenderer->modelPath); break;
        }
        // マテリアルアセットが割り当てられていれば解決する（読み込めない
        // 場合はインライン値へフォールバックする）。
        const MeshRendererComponent& renderer = *entity.meshRenderer;
        const MaterialData* materialAsset = nullptr;
        if (!renderer.materialPath.empty()) {
            materialAsset = ResolveMaterialAsset(renderer.materialPath);
        }
        item.material.asset = materialAsset;
        item.texture = &m_whiteTexture;
        if (materialAsset != nullptr) {
            // アセットが表面を定義する: ティントはアセットの基本色、
            // 基本色テクスチャがあれば単一描画、無ければサブメッシュ毎。
            item.tint = materialAsset->baseColor;
            if (!materialAsset->baseColorTexturePath.empty()) {
                item.texture = &GetModelTexture(materialAsset->baseColorTexturePath);
            } else {
                item.useSubMeshTextures = true;
            }
        } else {
            item.tint = renderer.color;
            if (renderer.checkerTexture) {
                item.texture = &m_checkerTexture;
            } else if (!renderer.texturePath.empty()) {
                item.texture = &GetModelTexture(renderer.texturePath);
            } else {
                // テクスチャ未指定時はモデル側のサブメッシュ毎テクスチャを使う。
                item.useSubMeshTextures = true;
            }
        }
        item.hasTransparentSubMesh = item.useSubMeshTextures && !item.mesh->subMeshes.empty();
        item.world = WorldMatrixOf(scene, entity);
        item.uvRepeat = renderer.uvRepeat;
        item.material.roughnessOverride = renderer.materialRoughness;
        item.material.metallicOverride = renderer.materialMetallic;
        item.material.normalScaleOverride = renderer.materialNormalScale;
        item.material.ambientOcclusionOverride = renderer.materialAmbientOcclusion;
        item.material.normalTexturePath = renderer.normalTexturePath;
        item.material.roughnessTexturePath = renderer.roughnessTexturePath;
        item.material.metallicTexturePath = renderer.metallicTexturePath;
        item.material.ambientOcclusionTexturePath = renderer.ambientOcclusionTexturePath;
        item.material.emissiveColor = renderer.emissiveColor;
        item.material.emissiveIntensity = renderer.emissiveIntensity;
        item.material.emissiveTexturePath = renderer.emissiveTexturePath;
        item.hasSkinning = PrepareSkinning(entity, *item.mesh, item.world, animation,
                                           item.skinning, &scene);
        // LOD段を決める（カスタムモデルのみ。影はLOD0固定、輪郭は本体と同じ段）。
        if (entity.meshRenderer->mesh == MeshType::Custom) {
            item.lodLevel = SelectEntityLod(entity, *item.mesh, item.world, projection);
        }
        renderItems.push_back(std::move(item));
    }

    // シャドウマップ: 方向性ライトはカメラ位置を中心とする球を囲む平行投影、
    // スポットは透視投影、ポイントはキューブ6面で深度を描く。
    m_shadowEnabled = false;
    m_shadowViewProjection = Core::Mat4Identity();
    m_shadowParams = {0.0f, 0.0f, 0.0f, 0.0f};
    m_primaryHasShadow = false;
    if (m_preparedLights.hasShadowDirectional &&
        m_preparedLights.shadowDirectionalStrength > 0.0f) {
        if (EnsureShadowMap(m_preparedLights.shadowDirectionalMapSize)) {
            Core::Vec3 directionToLight = m_preparedLights.shadowDirectionalToLight;
            directionToLight = directionToLight.Normalized();
            if (directionToLight.Length() <= 0.0f) {
                directionToLight = Core::Vec3{0.4f, 0.8f, -0.3f}.Normalized();
            }
            const ShadowCamera shadowCamera = ComputeShadowCamera(
                m_cameraPosition, directionToLight,
                m_preparedLights.shadowDirectionalDistance, m_shadowMapSize);
            ShadowPassParams pass{};
            pass.depthView = m_shadowDepthView.Get();
            pass.mapSize = shadowCamera.mapSize;
            pass.view = shadowCamera.view;
            pass.projection = shadowCamera.projection;
            pass.viewProjection = shadowCamera.viewProjection;
            DrawShadowPass(renderItems, pass);
            m_shadowEnabled = true;
            m_shadowViewProjection = shadowCamera.viewProjection;
            // 深度バイアスは深度範囲に対する割合、法線バイアスはテクセル長に比例させる。
            m_shadowParams = {m_preparedLights.shadowDirectionalStrength,
                              1.0f / static_cast<float>(shadowCamera.mapSize), 0.0005f,
                              shadowCamera.texelWorldSize * 1.0f};
            m_primaryHasShadow = m_preparedLights.hasPrimaryDirectional &&
                                 m_preparedLights.primaryDirectionalId ==
                                     m_preparedLights.shadowDirectionalId;
        } else {
            m_lightFrameStats.shadowStatusByEntity[m_preparedLights
                                                       .shadowDirectionalId] =
                ShadowLightStatus::ResourceFailed;
            m_lightFrameStats.directionalShadowCount = 0;
        }
    }
    // スポット影: 選択された各スポットの透視シャドウマップを描く。
    for (std::size_t i = 0; i < m_preparedLights.spotCameras.size(); ++i) {
        const SpotShadowCamera& camera = m_preparedLights.spotCameras[i];
        ShadowPassParams pass{};
        pass.depthView = m_spotShadowDepthViews[i].Get();
        pass.mapSize = camera.mapSize;
        pass.view = camera.view;
        pass.projection = camera.projection;
        pass.viewProjection = camera.viewProjection;
        DrawShadowPass(renderItems, pass);
    }
    // ポイント影: 選択された各ポイントのキューブ6面を線形深度で描く。
    for (std::size_t i = 0; i < m_preparedLights.pointEntries.size(); ++i) {
        const PreparedLights::PointShadowEntry& entry = m_preparedLights.pointEntries[i];
        for (std::uint32_t face = 0; face < 6; ++face) {
            const SpotShadowCamera camera = ComputePointShadowFaceCamera(
                entry.position, face, entry.range, entry.mapSize);
            ShadowPassParams pass{};
            pass.depthView = m_pointShadowDepthViews[i * 6 + face].Get();
            pass.mapSize = camera.mapSize;
            pass.view = camera.view;
            pass.projection = camera.projection;
            pass.viewProjection = camera.viewProjection;
            pass.depthMode = 1.0f;
            pass.lightPosition = entry.position;
            pass.range = entry.range;
            DrawShadowPass(renderItems, pass);
        }
    }
    m_directionalParams.r = m_primaryHasShadow ? 1.0f : 0.0f;

    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(m_defaultRasterizerState.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    m_constantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    {
        // シャドウマップと比較サンプラーをバインドする（無効時はSRVを外し、
        // シェーダ側の強さ0分岐で影係数1になる）。
        ID3D11ShaderResourceView* shadowView = m_shadowEnabled ? m_shadowView.Get() : nullptr;
        context->PSSetShaderResources(5, 1, &shadowView);
        context->PSSetSamplers(1, 1, m_shadowSampler.GetAddressOf());
    }
    // マルチライト用バッファと局所影テクスチャをバインドする。
    BindLightingBuffers(context);
    {
        // 環境マップ（IBL用）をバインドする。無効時はSRVを外し、
        // シェーダ側の分岐で従来の半球環境光になる。
        ID3D11ShaderResourceView* iblViews[2] = {
            m_iblActive ? m_irradianceView.Get() : nullptr,
            m_iblActive ? m_prefilteredView.Get() : nullptr};
        context->PSSetShaderResources(9, 2, iblViews);
        context->PSSetSamplers(2, 1, m_iblSamplerState.GetAddressOf());
    }

    // ポストプロセス有効時は、シーンをHDRターゲットへ描いてから合成する。
    // 現在の出力先（表示用ターゲットとその深度・ビューポート）を退避し、
    // 合成後にグリッド・UI・選択輪郭を表示用ターゲットへ描く。
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> savedRenderTarget;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> savedDepthStencil;
    context->OMGetRenderTargets(1, savedRenderTarget.GetAddressOf(),
                                savedDepthStencil.GetAddressOf());
    D3D11_VIEWPORT savedViewport{};
    UINT savedViewportCount = 1;
    context->RSGetViewports(&savedViewportCount, &savedViewport);
    const bool viewportValid = savedViewportCount > 0 &&
                               std::isfinite(savedViewport.Width) &&
                               std::isfinite(savedViewport.Height) &&
                               savedViewport.Width > 0.0f && savedViewport.Height > 0.0f;
    const std::uint32_t viewportWidth =
        viewportValid ? static_cast<std::uint32_t>(savedViewport.Width + 0.5f) : 0;
    const std::uint32_t viewportHeight =
        viewportValid ? static_cast<std::uint32_t>(savedViewport.Height + 0.5f) : 0;
    const bool usePostProcess =
        scene.postProcess.enabled && savedRenderTarget && viewportWidth > 0 &&
        viewportHeight > 0 &&
        EnsurePostProcessTargets(viewportWidth, viewportHeight,
                                 m_graphics->GetBoundSampleCount());
    m_hdrOutput = usePostProcess;
    if (usePostProcess) {
        HdrTarget& hdrTarget = m_postTargetSets[m_activePostTargetSet].hdr;
        // SRVとして使われているHDRテクスチャを外してから描画先にする。
        ID3D11ShaderResourceView* nullViews[2] = {nullptr, nullptr};
        context->PSSetShaderResources(0, 2, nullViews);
        context->OMSetRenderTargets(1, hdrTarget.renderView.GetAddressOf(),
                                    hdrTarget.depthView.Get());
        // HDRターゲットは原点基準で描く（合成時に元のビューポートへ写す）。
        D3D11_VIEWPORT hdrViewport{};
        hdrViewport.Width = static_cast<float>(hdrTarget.width);
        hdrViewport.Height = static_cast<float>(hdrTarget.height);
        hdrViewport.MinDepth = 0.0f;
        hdrViewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &hdrViewport);
        // 背景色は表示用（sRGB）のクリア色をリニアへ変換して使う
        // （スカイ無効時の背景が従来と同じ色になる）。
        const Core::Vec3 clearLinear =
            SrgbToLinearVec3({clearColor.r, clearColor.g, clearColor.b});
        const float clearValues[4] = {clearLinear.x, clearLinear.y, clearLinear.z, 1.0f};
        context->ClearRenderTargetView(hdrTarget.renderView.Get(), clearValues);
        context->ClearDepthStencilView(hdrTarget.depthView.Get(),
                                       D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    }

    // グリッドはエディタ表示のため、ポストプロセス有効時は合成後に描く
    // （トーンマッピングで色が変わらないようにする）。
    if (drawGrid && !usePostProcess) {
        DrawMesh(gridOnXY ? m_gridXYMesh : m_gridMesh, Core::Mat4Identity(), viewProjection,
                 m_whiteTexture, {0.35f, 0.40f, 0.50f, 1.0f}, 1.0f,
                 D3D11_PRIMITIVE_TOPOLOGY_LINELIST, false, false, nullptr, false);
    }

    std::vector<RenderItem*> transparentItems;
    for (RenderItem& item : renderItems) {
        DrawMesh(*item.mesh, item.world, viewProjection, *item.texture, item.tint,
                 item.uvRepeat, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                 item.useSubMeshTextures, false,
                 item.hasSkinning ? &item.skinning : nullptr, true, item.material,
                 DrawCallKind::Main, item.lodLevel);
        if (item.hasTransparentSubMesh) {
            transparentItems.push_back(&item);
        }
    }

    // スカイボックスは不透明形状の後ろに描く。半透明より先に描くことで、
    // 透ける形状越しにも空が見える。無効時は何もしない。
    DrawSky(scene, viewProjection);

    // 半透明サブメッシュ（透ける布・髪など）を奥から順に描く。
    if (!transparentItems.empty()) {
        const Core::Mat4 inverseView = Core::Mat4Inverse(view);
        const Core::Vec3 cameraPosition{inverseView.m[3][0], inverseView.m[3][1],
                                        inverseView.m[3][2]};
        std::sort(transparentItems.begin(), transparentItems.end(),
                  [&](const RenderItem* a, const RenderItem* b) {
                      // 位置は計算済みのワールド行列から取る（比較のたびに再計算しない）。
                      const Core::Vec3 pa{a->world.m[3][0], a->world.m[3][1], a->world.m[3][2]};
                      const Core::Vec3 pb{b->world.m[3][0], b->world.m[3][1], b->world.m[3][2]};
                      const float da = Core::Vec3Dot(pa - cameraPosition, pa - cameraPosition);
                      const float db = Core::Vec3Dot(pb - cameraPosition, pb - cameraPosition);
                      return da > db;
                  });
        context->OMSetBlendState(m_spriteBlendState.Get(), nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(m_spriteDepthState.Get(), 0);
        for (RenderItem* item : transparentItems) {
            DrawMesh(*item->mesh, item->world, viewProjection, *item->texture, item->tint,
                     item->uvRepeat, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                     item->useSubMeshTextures, true,
                     item->hasSkinning ? &item->skinning : nullptr, true, item->material,
                     DrawCallKind::Main, item->lodLevel);
        }
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(nullptr, 0);
    }

    // スプライトは半透明のため、不透明メッシュの後に描く。
    DrawSprites(scene, view, viewProjection);
    if (particles) {
        DrawParticles(scene, *particles, view, viewProjection);
    }

    if (usePostProcess) {
        // MSAAのHDR結果を解決し、ブルーム＋トーンマッピングで表示用
        // ターゲットへ合成する。以降（グリッド・UI・選択輪郭）は表示用
        // ターゲットへ描くため、トーンマッピングの影響を受けない。
        HdrTarget& hdrTarget = m_postTargetSets[m_activePostTargetSet].hdr;
        if (hdrTarget.samples > 1) {
            context->ResolveSubresource(hdrTarget.resolvedTexture.Get(), 0,
                                        hdrTarget.renderTexture.Get(), 0,
                                        DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        m_hdrOutput = false;
        ApplyPostProcess(scene.postProcess, savedRenderTarget.Get(), savedViewport);
        // 合成で切り替えたシェーダ状態を本体描画用へ戻す
        // （深度はHDR側の深度バッファが付いたままになっている）。
        m_vertexShader.Bind(context);
        m_pixelShader.Bind(context);
        m_constantBuffer.BindVertexShader(context, 0);
        m_constantBuffer.BindPixelShader(context, 0);
        context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
        {
            ID3D11ShaderResourceView* shadowView =
                m_shadowEnabled ? m_shadowView.Get() : nullptr;
            context->PSSetShaderResources(5, 1, &shadowView);
            context->PSSetSamplers(1, 1, m_shadowSampler.GetAddressOf());
        }
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(nullptr, 0);
        context->RSSetState(m_defaultRasterizerState.Get());
        if (drawGrid) {
            DrawMesh(gridOnXY ? m_gridXYMesh : m_gridMesh, Core::Mat4Identity(),
                     viewProjection, m_whiteTexture, {0.35f, 0.40f, 0.50f, 1.0f}, 1.0f,
                     D3D11_PRIMITIVE_TOPOLOGY_LINELIST, false, false, nullptr, false);
        }
    }

    // 画面固定UIはシーン描画の後に画面空間で描く（UIが無いシーンでは何もしない）。
    DrawScreenUi(scene, screenUi, selectedIds);

    // 選択中エンティティの枠（複数選択では全てに描く）。
    if (!selectedIds.empty()) {
        const std::unordered_set<std::uint32_t> selectedSet(selectedIds.begin(),
                                                            selectedIds.end());
        // Unity風の選択輪郭: 選択エンティティと子孫のメッシュを対象に、
        // ステンシルで本体の場所を避けてシルエットに沿った輪郭を描く。
        std::vector<RenderItem*> outlineItems;
        std::unordered_set<std::uint32_t> outlinedEntityIds;
        // 親の対応表で辿る（FindEntity の線形探索が連鎖しないようにする）。
        std::unordered_map<std::uint32_t, std::uint32_t> parentById;
        parentById.reserve(scene.GetEntities().size());
        for (const Entity& entity : scene.GetEntities()) {
            parentById.emplace(entity.id, entity.parentId);
        }
        for (RenderItem& item : renderItems) {
            // 選択エンティティ自身か、その子孫か（親をたどって判定する）。
            bool inSelection = false;
            std::uint32_t cursorId = item.entity->id;
            for (std::size_t depth = 0; depth <= scene.GetEntities().size(); ++depth) {
                if (selectedSet.find(cursorId) != selectedSet.end()) {
                    inSelection = true;
                    break;
                }
                const auto it = parentById.find(cursorId);
                if (it == parentById.end() || it->second == 0) {
                    break;
                }
                cursorId = it->second;
            }
            if (inSelection) {
                outlineItems.push_back(&item);
                outlinedEntityIds.insert(item.entity->id);
            }
        }
        if (!outlineItems.empty()) {
            DrawSelectionOutline(outlineItems, viewProjection, {1.0f, 0.55f, 0.1f, 1.0f});
        }
        for (std::uint32_t selectedId : selectedIds) {
            const Entity* selected = scene.FindEntity(selectedId);
            if (!selected) {
                continue;
            }
            // メッシュ輪郭で描かれていない選択（スプライト・メッシュ無し）はワイヤ枠で示す。
            // 子孫のメッシュで輪郭が描かれている場合は枠を重ねない。
            bool hasOutline = outlinedEntityIds.find(selectedId) != outlinedEntityIds.end();
            if (!hasOutline) {
                for (const RenderItem* item : outlineItems) {
                    if (scene.IsDescendantOf(item->entity->id, selectedId)) {
                        hasOutline = true;
                        break;
                    }
                }
            }
            // UI要素の選択枠は DrawScreenUi 側で画面空間に描くため、ここでは出さない。
            if (!hasOutline && !selected->uiElement) {
                Core::Mat4 world = WorldMatrixOf(scene, *selected);
                if (selected->spriteRenderer) {
                    // スプライトは四角形の大きさに合わせた薄い枠にする。
                    world = Core::Mat4Multiply(
                        Core::Mat4Scaling(selected->spriteRenderer->size.x * 1.08f,
                                          selected->spriteRenderer->size.y * 1.08f, 0.1f),
                        world);
                } else {
                    world = Core::Mat4Multiply(Core::Mat4Scaling(1.08f, 1.08f, 1.08f), world);
                }
                DrawMesh(m_wireCubeMesh, world, viewProjection, m_whiteTexture,
                         {1.0f, 0.85f, 0.25f, 1.0f}, 1.0f, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                         false, false, nullptr, false, MeshMaterialParams{},
                         DrawCallKind::Outline);
            }

            // 選択中エンティティのコライダ形状（緑、トリガーは水色）。
            // 物理判定（Scene側）と一致させるため、回転を除いた軸平行の形状で描く。
            if (selected->collider) {
                const ColliderComponent& collider = *selected->collider;
                const Core::Mat4 entityWorld = WorldMatrixOf(scene, *selected);
                const Core::Vec3 worldScale{
                    Core::Vec3{entityWorld.m[0][0], entityWorld.m[0][1], entityWorld.m[0][2]}
                        .Length(),
                    Core::Vec3{entityWorld.m[1][0], entityWorld.m[1][1], entityWorld.m[1][2]}
                        .Length(),
                    Core::Vec3{entityWorld.m[2][0], entityWorld.m[2][1], entityWorld.m[2][2]}
                        .Length(),
                };
                const Core::Vec3 center =
                    Core::Mat4TransformPoint(entityWorld, collider.offset);
                // メッシュ表面と深度が一致して線が消えないよう、わずかに大きく描く。
                constexpr float kColliderFrameScale = 1.02f;
                // Boxは物理側と同じ真のAABB（|回転×スケール| × 半幅 × 2）で描く。
                // 負の大きさは物理側と同じく0として扱う。
                const Core::Vec3 half{std::max(collider.size.x, 0.0f) * 0.5f,
                                      std::max(collider.size.y, 0.0f) * 0.5f,
                                      std::max(collider.size.z, 0.0f) * 0.5f};
                const Core::Vec3 aabbSize{
                    (half.x * std::abs(entityWorld.m[0][0]) +
                     half.y * std::abs(entityWorld.m[1][0]) +
                     half.z * std::abs(entityWorld.m[2][0])) *
                        2.0f,
                    (half.x * std::abs(entityWorld.m[0][1]) +
                     half.y * std::abs(entityWorld.m[1][1]) +
                     half.z * std::abs(entityWorld.m[2][1])) *
                        2.0f,
                    (half.x * std::abs(entityWorld.m[0][2]) +
                     half.y * std::abs(entityWorld.m[1][2]) +
                     half.z * std::abs(entityWorld.m[2][2])) *
                        2.0f,
                };
                const float sphereDiameter =
                    collider.radius * 2.0f *
                    std::max({worldScale.x, worldScale.y, worldScale.z});
                const Core::Vec3 colliderScale =
                    collider.shape == ColliderShape::Sphere
                        ? Core::Vec3{sphereDiameter * kColliderFrameScale,
                                     sphereDiameter * kColliderFrameScale,
                                     sphereDiameter * kColliderFrameScale}
                        : Core::Vec3{aabbSize.x * kColliderFrameScale,
                                     aabbSize.y * kColliderFrameScale,
                                     aabbSize.z * kColliderFrameScale};
                const Core::Mat4 colliderWorld = Core::Mat4Multiply(
                    Core::Mat4Scaling(colliderScale.x, colliderScale.y, colliderScale.z),
                    Core::Mat4Translation(center.x, center.y, center.z));
                const Core::Color colliderColor =
                    collider.isTrigger ? Core::Color{0.3f, 0.9f, 1.0f, 1.0f}
                                       : Core::Color{0.35f, 1.0f, 0.45f, 1.0f};
                DrawMesh(collider.shape == ColliderShape::Sphere ? m_wireSphereMesh
                                                                 : m_wireCubeMesh,
                         colliderWorld, viewProjection, m_whiteTexture, colliderColor, 1.0f,
                         D3D11_PRIMITIVE_TOPOLOGY_LINELIST, false, false, nullptr, false,
                         MeshMaterialParams{}, DrawCallKind::Outline);
            }

            // 選択中ライトの届く範囲（ポイントは球、スポットは円錐）。
            if (selected->light && selected->light->type != LightType::Directional) {
                const LightComponent light = SanitizeLightComponent(*selected->light);
                const Core::Mat4 entityWorld = WorldMatrixOf(scene, *selected);
                const Core::Vec3 position{entityWorld.m[3][0], entityWorld.m[3][1],
                                          entityWorld.m[3][2]};
                const Core::Color lightFrameColor{1.0f, 0.9f, 0.35f, 1.0f};
                if (light.type == LightType::Point) {
                    const float diameter = light.range * 2.0f;
                    const Core::Mat4 sphereWorld = Core::Mat4Multiply(
                        Core::Mat4Scaling(diameter, diameter, diameter),
                        Core::Mat4Translation(position.x, position.y, position.z));
                    DrawMesh(m_wireSphereMesh, sphereWorld, viewProjection, m_whiteTexture,
                             lightFrameColor, 1.0f, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                             false, false, nullptr, false, MeshMaterialParams{},
                             DrawCallKind::Outline);
                } else {
                    Core::Vec3 forward = Core::Mat4TransformDirection(
                                             entityWorld, {0.0f, 0.0f, 1.0f})
                                             .Normalized();
                    if (forward.Length() <= 0.0f) {
                        forward = {0.0f, 0.0f, 1.0f};
                    }
                    const Core::Vec3 upCandidate =
                        std::abs(forward.y) > 0.95f ? Core::Vec3{1.0f, 0.0f, 0.0f}
                                                    : Core::Vec3{0.0f, 1.0f, 0.0f};
                    const Core::Vec3 right =
                        Core::Vec3Cross(upCandidate, forward).Normalized();
                    const Core::Vec3 up = Core::Vec3Cross(forward, right).Normalized();
                    const float radius =
                        std::tan(light.spotOuterAngle * 3.14159265f / 180.0f) * light.range;
                    // 行ベクトル方式: 各行がローカル軸のワールド方向×倍率。
                    Core::Mat4 coneWorld{};
                    coneWorld.m[0][0] = right.x * radius;
                    coneWorld.m[0][1] = right.y * radius;
                    coneWorld.m[0][2] = right.z * radius;
                    coneWorld.m[1][0] = up.x * radius;
                    coneWorld.m[1][1] = up.y * radius;
                    coneWorld.m[1][2] = up.z * radius;
                    coneWorld.m[2][0] = forward.x * light.range;
                    coneWorld.m[2][1] = forward.y * light.range;
                    coneWorld.m[2][2] = forward.z * light.range;
                    coneWorld.m[3][0] = position.x;
                    coneWorld.m[3][1] = position.y;
                    coneWorld.m[3][2] = position.z;
                    DrawMesh(m_wireConeMesh, coneWorld, viewProjection, m_whiteTexture,
                             lightFrameColor, 1.0f, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                             false, false, nullptr, false, MeshMaterialParams{},
                             DrawCallKind::Outline);
                }
            }
        }
    }

    // ポストプロセス経路では出力先を元へ戻す（呼び出し側の解決処理などが
    // 従来どおりのバインド状態を前提にできるようにする）。
    if (usePostProcess) {
        context->OMSetRenderTargets(1, savedRenderTarget.GetAddressOf(),
                                    savedDepthStencil.Get());
        if (savedViewportCount > 0) {
            context->RSSetViewports(1, &savedViewport);
        }
    }
    m_hdrOutput = false;

    // ドローコール計測を確定する（描画自体には影響しない）。
    // 数えない描画では前回の計測結果をそのまま残す。
    if (m_countingDrawCalls) {
        m_countingDrawCalls = false;
        m_currentDrawCallStats.total = m_currentDrawCallStats.main +
                                       m_currentDrawCallStats.shadow +
                                       m_currentDrawCallStats.outline;
        m_lastDrawCallStats = m_currentDrawCallStats;
    }
}

void SceneRenderer::CountDrawCall(DrawCallKind kind) {
    if (!m_countingDrawCalls) {
        return;
    }
    switch (kind) {
    case DrawCallKind::Main:
        ++m_currentDrawCallStats.main;
        break;
    case DrawCallKind::Shadow:
        ++m_currentDrawCallStats.shadow;
        break;
    case DrawCallKind::Outline:
        ++m_currentDrawCallStats.outline;
        break;
    }
}

bool SceneRenderer::GetTextureStatsInfo(const std::string& relativePath, TextureUsage usage,
                                        MeshTextureStatsRef& out) {
    if (relativePath.empty()) {
        return false;
    }
    // 非同期読み込みを依頼し、完了していれば実寸法と実バイト数を返す。
    // 読み込み中は resolved=true のまま寸法0とし、完了後の再計算
    // （世代番号の変化）で実値に更新される。
    const bool modelTexture = usage == TextureUsage::Color;
    if (modelTexture) {
        GetModelTexture(relativePath);
    } else {
        GetTexture(relativePath, usage);
    }
    const TextureProcessOptions options =
        OptionsForTexture(relativePath, usage, modelTexture);
    const std::string key = ImportedTextureKey(relativePath, options);
    out.key = key;
    out.formatKind = static_cast<int>(options.format);
    out.resolved = m_failedTextureKeys.count(key) == 0;
    const auto it = m_importedTextures.find(key);
    out.width = it != m_importedTextures.end() ? it->second.GetWidth() : 0;
    out.height = it != m_importedTextures.end() ? it->second.GetHeight() : 0;
    out.mipLevels = it != m_importedTextures.end() ? it->second.GetMipLevels() : 1;
    out.byteSize = it != m_importedTextures.end() ? it->second.GetByteSize() : 0;
    return true;
}

bool SceneRenderer::GetSkyTextureStatsInfo(const std::string& relativePath,
                                           MeshTextureStatsRef& out) {
    if (relativePath.empty()) {
        return false;
    }
    // 統計のためにフル解像度で読み直さないよう、描画と同じ縮小読み込みを使う。
    // 読み込み中は resolved=true のまま寸法0とし、完了後の再計算で更新される。
    Graphics::Texture* texture = GetSkyTexture(relativePath);
    out.key = "sky:" + relativePath;
    out.resolved = !m_skyTextureFailed;
    out.width = texture != nullptr ? texture->GetWidth() : 0;
    out.height = texture != nullptr ? texture->GetHeight() : 0;
    return true;
}

bool SceneRenderer::GetFontStatsInfo(const std::string& fontPath, MeshTextureStatsRef& out) {
    FontEntry& entry = GetFont(fontPath);
    out.key = "font:" + (fontPath.empty() ? std::string("<default>") : fontPath);
    out.resolved = !entry.loadFailed;
    // アトラスは固定サイズで、GPUテクスチャは最初の文字描画時に作られる。
    out.width = out.resolved ? static_cast<std::uint32_t>(Font::kAtlasSize) : 0;
    out.height = out.resolved ? static_cast<std::uint32_t>(Font::kAtlasSize) : 0;
    return true;
}

bool SceneRenderer::GetMeshStatsInfo(const Entity& entity, MeshStatsInfo& out) {
    if (!entity.meshRenderer) {
        return false;
    }
    const MeshRendererComponent& renderer = *entity.meshRenderer;
    out.resolved = true;
    Mesh* mesh = nullptr;
    switch (renderer.mesh) {
    case MeshType::Cube:
        mesh = &m_cubeMesh;
        out.meshKey = "primitive:Cube";
        out.label = "Cube";
        break;
    case MeshType::Plane:
        mesh = &m_planeMesh;
        out.meshKey = "primitive:Plane";
        out.label = "Plane";
        break;
    case MeshType::Cylinder:
        mesh = &m_cylinderMesh;
        out.meshKey = "primitive:Cylinder";
        out.label = "Cylinder";
        break;
    case MeshType::Sphere:
        mesh = &m_sphereMesh;
        out.meshKey = "primitive:Sphere";
        out.label = "Sphere";
        break;
    case MeshType::Custom:
        mesh = &GetModelMesh(renderer.modelPath);
        out.meshKey = "model:" + renderer.modelPath;
        // 表示用ラベルは例外安全な変換で取る（変換失敗で落とさない）。
        out.label = Core::Utf8FileName(renderer.modelPath);
        if (out.label.empty()) {
            out.label = renderer.modelPath;
        }
        // 読み込めない場合は代替の立方体で描かれるため、その旨を残す。
        out.resolved = !renderer.modelPath.empty() &&
                       m_failedAssets.count(renderer.modelPath) == 0;
        break;
    }
    out.vertexCount = mesh->vertexBuffer.GetCount();
    out.triangleCount = mesh->indexBuffer.GetCount() / 3;

    // テクスチャは描画時と同じ解決方法で集める。
    out.textures.clear();
    const auto addPathTexture = [this, &out](const std::string& path, TextureUsage usage) {
        MeshTextureStatsRef ref;
        if (GetTextureStatsInfo(path, usage, ref)) {
            out.textures.push_back(ref);
        }
    };
    // マテリアルアセット割り当て時はアセットのテクスチャ指定を優先する。
    const MaterialData* materialAsset = nullptr;
    if (!renderer.materialPath.empty()) {
        materialAsset = ResolveMaterialAsset(renderer.materialPath);
    }
    const std::string& normalOverridePath =
        materialAsset != nullptr ? materialAsset->normalTexturePath
                                 : renderer.normalTexturePath;
    const std::string& roughnessOverridePath =
        materialAsset != nullptr ? materialAsset->roughnessTexturePath
                                 : renderer.roughnessTexturePath;
    const std::string& metallicOverridePath =
        materialAsset != nullptr ? materialAsset->metallicTexturePath
                                 : renderer.metallicTexturePath;
    const std::string& ambientOcclusionOverridePath =
        materialAsset != nullptr ? materialAsset->ambientOcclusionTexturePath
                                 : renderer.ambientOcclusionTexturePath;
    const std::string& emissiveTexturePath =
        materialAsset != nullptr ? materialAsset->emissiveTexturePath
                                 : renderer.emissiveTexturePath;
    // エンティティ側の発光テクスチャ（描画では常にバインドされる）。
    if (!emissiveTexturePath.empty()) {
        addPathTexture(emissiveTexturePath, TextureUsage::Color);
    }
    const bool baseOverridden =
        materialAsset != nullptr ? !materialAsset->baseColorTexturePath.empty()
                                 : (renderer.checkerTexture || !renderer.texturePath.empty());
    if (baseOverridden) {
        // 基本色テクスチャの上書き時は単一描画となり、PBRスロットは
        // 上書き指定だけが使われる（サブメッシュ側は使われない）。
        if (materialAsset != nullptr) {
            addPathTexture(materialAsset->baseColorTexturePath, TextureUsage::Color);
        } else if (renderer.checkerTexture) {
            MeshTextureStatsRef ref;
            ref.key = "builtin:checker";
            ref.width = m_checkerTexture.GetWidth();
            ref.height = m_checkerTexture.GetHeight();
            ref.resolved = true;
            ref.byteSize = m_checkerTexture.GetByteSize();
            out.textures.push_back(ref);
        } else {
            addPathTexture(renderer.texturePath, TextureUsage::Color);
        }
        addPathTexture(normalOverridePath, TextureUsage::Normal);
        addPathTexture(roughnessOverridePath, TextureUsage::Data);
        addPathTexture(metallicOverridePath, TextureUsage::Data);
        addPathTexture(ambientOcclusionOverridePath, TextureUsage::Data);
        return true;
    }
    // テクスチャ未指定時はサブメッシュごとのテクスチャを使う。
    // PBRスロットは上書き指定があればそちらを数える。
    const auto addSubTexture = [this, &out, &renderer](
                                   const std::string& path, bool embedded,
                                   TextureUsage usage,
                                   const Graphics::Texture& embeddedTexture,
                                   std::size_t subMeshIndex, const char* slot) {
        MeshTextureStatsRef ref;
        if (embedded) {
            ref.key = "embedded:" + renderer.modelPath + ":" +
                      std::to_string(subMeshIndex) + ":" + slot;
            ref.width = embeddedTexture.GetWidth();
            ref.height = embeddedTexture.GetHeight();
            ref.resolved = true;
            ref.mipLevels = embeddedTexture.GetMipLevels();
            ref.byteSize = embeddedTexture.GetByteSize();
            out.textures.push_back(ref);
            return;
        }
        if (GetTextureStatsInfo(path, usage, ref)) {
            out.textures.push_back(ref);
        }
    };
    const auto addSlotTexture = [&addPathTexture, &addSubTexture](
                                    const std::string& overridePath, const std::string& path,
                                    bool embedded, const Graphics::Texture& embeddedTexture,
                                    std::size_t subMeshIndex, const char* slot,
                                    TextureUsage usage) {
        if (!overridePath.empty()) {
            addPathTexture(overridePath, usage);
            return;
        }
        addSubTexture(path, embedded, usage, embeddedTexture, subMeshIndex, slot);
    };
    for (std::size_t i = 0; i < mesh->subMeshes.size(); ++i) {
        const Mesh::SubMesh& subMesh = mesh->subMeshes[i];
        addSubTexture(subMesh.texturePath, subMesh.hasEmbeddedTexture, TextureUsage::Color,
                      subMesh.embeddedTexture, i, "diffuse");
        addSlotTexture(normalOverridePath, subMesh.normalTexturePath,
                       subMesh.hasEmbeddedNormalTexture, subMesh.embeddedNormalTexture, i,
                       "normal", TextureUsage::Normal);
        addSlotTexture(roughnessOverridePath, subMesh.roughnessTexturePath,
                       subMesh.hasEmbeddedRoughnessTexture, subMesh.embeddedRoughnessTexture,
                       i, "roughness", TextureUsage::Data);
        addSlotTexture(metallicOverridePath, subMesh.metallicTexturePath,
                       subMesh.hasEmbeddedMetallicTexture, subMesh.embeddedMetallicTexture, i,
                       "metallic", TextureUsage::Data);
        addSlotTexture(ambientOcclusionOverridePath, subMesh.ambientOcclusionTexturePath,
                       subMesh.hasEmbeddedAmbientOcclusionTexture,
                       subMesh.embeddedAmbientOcclusionTexture, i, "ambientOcclusion",
                       TextureUsage::Data);
        // モデル側の発光テクスチャ（強さがある場合だけ描画で使われる）。
        if (subMesh.emissiveIntensity > 0.0f) {
            addSubTexture(subMesh.emissiveTexturePath, subMesh.hasEmbeddedEmissiveTexture,
                          TextureUsage::Color, subMesh.embeddedEmissiveTexture, i, "emissive");
        }
    }
    return true;
}

std::wstring SceneRenderer::ResolveAssetPath(const std::string& relativePath) const {
    // 変換できないパス（不正なUTF-8等）で例外を漏らさない。
    // 空文字が返った場合は呼び出し側で読み込み失敗として扱われる。
    return Core::ResolveAssetPathUtf8(m_assetBaseDirectory, relativePath);
}

SceneRenderer::FontEntry& SceneRenderer::GetFont(const std::string& relativePath) {
    const auto it = m_fontCache.find(relativePath);
    if (it != m_fontCache.end()) {
        return it->second;
    }
    FontEntry& entry = m_fontCache[relativePath];
    bool loaded = false;
    if (relativePath.empty()) {
        loaded = entry.font.LoadDefault();
    } else {
        loaded = entry.font.LoadFromFile(
            std::filesystem::path(ResolveAssetPath(relativePath)));
        if (!loaded) {
            Core::LogError("Font load failed: " + relativePath + " (using default font)");
            loaded = entry.font.LoadDefault();
        }
    }
    entry.loadFailed = !loaded;
    return entry;
}

namespace {

// 処理済みテクスチャの形式をDXGI形式へ対応付ける。
DXGI_FORMAT DxgiFormatOf(const ProcessedTexture& texture) {
    switch (texture.format) {
    case TextureFormatKind::Bc1:
        return texture.srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
    case TextureFormatKind::Bc3:
        return texture.srgb ? DXGI_FORMAT_BC3_UNORM_SRGB : DXGI_FORMAT_BC3_UNORM;
    case TextureFormatKind::Bc4:
        return DXGI_FORMAT_BC4_UNORM;
    case TextureFormatKind::Bc5:
        return DXGI_FORMAT_BC5_UNORM;
    case TextureFormatKind::Bc7:
        return texture.srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM;
    case TextureFormatKind::Rgba8:
        return texture.srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                            : DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    return DXGI_FORMAT_R8G8B8A8_UNORM;
}

// キャッシュキーからパス部分を取り出す（区切りは '\x1f'）。
std::string PathFromImportedKey(const std::string& key) {
    const std::size_t separator = key.find('\x1f');
    return separator == std::string::npos ? key : key.substr(0, separator);
}

} // namespace

TextureProcessOptions SceneRenderer::OptionsForTexture(const std::string& relativePath,
                                                       TextureUsage usage,
                                                       bool defaultSrgb) {
    const auto it = m_importSettingsCache.find(relativePath);
    TextureImportSettings settings;
    if (it != m_importSettingsCache.end()) {
        settings = it->second;
    } else {
        settings = LoadTextureImportSettings(m_assetBaseDirectory, relativePath);
        m_importSettingsCache.emplace(relativePath, settings);
    }
    return ResolveTextureProcessOptions(settings, usage, defaultSrgb, m_formatSupport);
}

std::string SceneRenderer::ImportedTextureKey(const std::string& relativePath,
                                              const TextureProcessOptions& options) {
    return relativePath + '\x1f' +
           std::to_string(TextureSettingsFingerprint(options));
}

bool SceneRenderer::UploadImportedTexture(const std::string& key,
                                          const std::string& relativePath,
                                          ProcessedTexture&& processed) {
    Graphics::Texture texture;
    if (!texture.CreateFromMipData(m_graphics->GetDevice(), DxgiFormatOf(processed),
                                   processed.width, processed.height, processed.mipData,
                                   processed.hasAlpha, processed.midAlphaRatio)) {
        Core::LogError("Texture load failed: " + relativePath);
        m_failedTextureKeys.insert(key);
        return false;
    }
    Core::LogInfo("Texture loaded: " + relativePath);
    m_importedTextures.emplace(key, std::move(texture));
    return true;
}

void SceneRenderer::ProcessCompletedTextureLoads() {
    // 完了したインポートをキャッシュへ反映する。変換はワーカースレッドで
    // 終わっているため、ここではGPUへのアップロードだけを行う。
    int uploadsThisFrame = 0;
    for (const std::string& key : m_pendingTextureKeys) {
        const std::string relativePath = PathFromImportedKey(key);
        // 同期読み込みで既に確定している場合は、非同期の結果を捨てる。
        if (m_importedTextures.count(key) > 0 || m_failedTextureKeys.count(key) > 0) {
            ProcessedTexture discard;
            m_textureImporter.Take(key, discard);
            continue;
        }
        const TextureImporter::State state = m_textureImporter.GetState(key);
        if (state == TextureImporter::State::Failed) {
            m_textureImporter.Forget(key);
            Core::LogError("Texture load failed: " + relativePath);
            m_failedTextureKeys.insert(key);
            continue;
        }
        if (state != TextureImporter::State::Ready) {
            continue;
        }
        // 巨大テクスチャのアップロードが1フレームに集中しないよう上限を設ける。
        constexpr int kMaxUploadsPerFrame = 4;
        if (uploadsThisFrame >= kMaxUploadsPerFrame) {
            continue;
        }
        ProcessedTexture processed;
        if (!m_textureImporter.Take(key, processed)) {
            continue;
        }
        ++uploadsThisFrame;
        UploadImportedTexture(key, relativePath, std::move(processed));
    }
    std::erase_if(m_pendingTextureKeys, [this](const std::string& key) {
        return m_importedTextures.count(key) > 0 ||
               m_failedTextureKeys.count(key) > 0;
    });

    // スカイボックス用パノラマ画像。
    if (!m_skyTexturePath.empty() && !m_skyTextureReady && !m_skyTextureFailed) {
        const std::string key = "sky:" + m_skyTexturePath;
        const Graphics::AsyncImageDecoder::State state = m_textureDecoder.GetState(key);
        if (state == Graphics::AsyncImageDecoder::State::Failed) {
            m_textureDecoder.Forget(key);
            Core::LogError("Sky texture load failed: " + m_skyTexturePath);
            m_skyTextureFailed = true;
        } else if (state == Graphics::AsyncImageDecoder::State::Ready) {
            Graphics::DecodedImage image;
            if (m_textureDecoder.Take(key, image) &&
                m_skyTexture.CreateFromPixels(m_graphics->GetDevice(), image.rgbaPixels.data(),
                                              image.width, image.height, true)) {
                // 環境マップ生成用にCPU側ピクセルも縮小して保持する。
                m_skyPanoramaPixels =
                    DownscalePanoramaPixels(image.rgbaPixels.data(), image.width, image.height);
                Core::LogInfo("Sky texture loaded: " + m_skyTexturePath);
                m_skyTextureReady = true;
            } else {
                Core::LogError("Sky texture load failed: " + m_skyTexturePath);
                m_skyTextureFailed = true;
            }
        }
    }
}

bool SceneRenderer::LoadTextureSync(const std::string& relativePath, TextureUsage usage,
                                    bool defaultSrgb) {
    const TextureProcessOptions options = OptionsForTexture(relativePath, usage, defaultSrgb);
    const std::string key = ImportedTextureKey(relativePath, options);
    if (m_importedTextures.count(key) > 0) {
        return true;
    }
    if (m_failedTextureKeys.count(key) > 0) {
        return false;
    }
    ProcessedTexture processed;
    if (!m_textureImporter.ImportSync(relativePath, ResolveAssetPath(relativePath),
                                      m_assetBaseDirectory, options, processed)) {
        Core::LogError("Texture load failed: " + relativePath);
        m_failedTextureKeys.insert(key);
        return false;
    }
    return UploadImportedTexture(key, relativePath, std::move(processed));
}

Graphics::Texture& SceneRenderer::GetTexture(const std::string& relativePath,
                                             TextureUsage usage) {
    const TextureProcessOptions options =
        OptionsForTexture(relativePath, usage, DefaultTextureSrgb(usage));
    const std::string key = ImportedTextureKey(relativePath, options);
    const auto it = m_importedTextures.find(key);
    if (it != m_importedTextures.end()) {
        return it->second;
    }
    if (m_failedTextureKeys.count(key) > 0) {
        return m_whiteTexture;
    }
    if (m_syncTextureLoads) {
        return LoadTextureSync(relativePath, usage, DefaultTextureSrgb(usage))
                   ? m_importedTextures.at(key)
                   : m_whiteTexture;
    }
    // 大きな画像の同期変換で固まらないよう、インポートは非同期に行い
    // 完了するまでは白テクスチャで描く。
    m_textureImporter.Request(key, relativePath, ResolveAssetPath(relativePath),
                              m_assetBaseDirectory, options);
    if (std::find(m_pendingTextureKeys.begin(), m_pendingTextureKeys.end(), key) ==
        m_pendingTextureKeys.end()) {
        m_pendingTextureKeys.push_back(key);
    }
    ProcessCompletedTextureLoads();
    const auto loaded = m_importedTextures.find(key);
    return loaded != m_importedTextures.end() ? loaded->second : m_whiteTexture;
}

// モデル用テクスチャはsRGBとして読み、サンプル時にリニアへ変換される。
// スプライト等の2Dテクスチャ（GetTexture）は従来どおりリニア形式で読む。
Graphics::Texture& SceneRenderer::GetModelTexture(const std::string& relativePath) {
    const TextureProcessOptions options =
        OptionsForTexture(relativePath, TextureUsage::Color, true);
    const std::string key = ImportedTextureKey(relativePath, options);
    const auto it = m_importedTextures.find(key);
    if (it != m_importedTextures.end()) {
        return it->second;
    }
    if (m_failedTextureKeys.count(key) > 0) {
        return m_whiteTexture;
    }
    if (m_syncTextureLoads) {
        return LoadTextureSync(relativePath, TextureUsage::Color, true)
                   ? m_importedTextures.at(key)
                   : m_whiteTexture;
    }
    m_textureImporter.Request(key, relativePath, ResolveAssetPath(relativePath),
                              m_assetBaseDirectory, options);
    if (std::find(m_pendingTextureKeys.begin(), m_pendingTextureKeys.end(), key) ==
        m_pendingTextureKeys.end()) {
        m_pendingTextureKeys.push_back(key);
    }
    ProcessCompletedTextureLoads();
    const auto loaded = m_importedTextures.find(key);
    return loaded != m_importedTextures.end() ? loaded->second : m_whiteTexture;
}

namespace {

// マテリアルファイルのスタンプ（サイズと更新時刻）を取る。
// 取れない場合（ファイルが無い等）は false。
bool MaterialFileStamp(const std::wstring& widePath, std::uint64_t& outSize,
                       std::int64_t& outWriteTime) {
    std::error_code error;
    const std::filesystem::path path(widePath);
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        return false;
    }
    const auto writeTime = std::filesystem::last_write_time(path, error);
    if (error) {
        return false;
    }
    outSize = static_cast<std::uint64_t>(size);
    outWriteTime = static_cast<std::int64_t>(writeTime.time_since_epoch().count());
    return true;
}

} // namespace

const MaterialData* SceneRenderer::ResolveMaterialAsset(const std::string& relativePath) {
    if (relativePath.empty()) {
        return nullptr;
    }
    const auto previewIt = m_materialPreviews.find(relativePath);
    if (previewIt != m_materialPreviews.end()) {
        return &previewIt->second;
    }
    MaterialEntry& entry = m_materialCache[relativePath];
    if (!entry.loadAttempted) {
        entry.loadAttempted = true;
        std::uint64_t fileSize = 0;
        std::int64_t writeTime = 0;
        entry.stampValid =
            MaterialFileStamp(ResolveAssetPath(relativePath), fileSize, writeTime);
        entry.fileSize = fileSize;
        entry.writeTime = writeTime;
        std::ifstream input(std::filesystem::path(ResolveAssetPath(relativePath)),
                            std::ios::binary);
        std::string text;
        if (input) {
            text.assign(std::istreambuf_iterator<char>(input),
                        std::istreambuf_iterator<char>());
        }
        MaterialData data;
        if (!text.empty() && ParseMaterialJson(text, data)) {
            entry.data = data;
            entry.loaded = true;
        } else {
            entry.loaded = false;
            Core::LogWarning("Material load failed: " + relativePath +
                             " (falling back to inline material)");
        }
        ++m_materialGeneration;
    }
    return entry.loaded ? &entry.data : nullptr;
}

void SceneRenderer::RefreshMaterialCache() {
    for (auto& [path, entry] : m_materialCache) {
        if (!entry.loadAttempted) {
            continue;
        }
        std::uint64_t fileSize = 0;
        std::int64_t writeTime = 0;
        const bool stampOk =
            MaterialFileStamp(ResolveAssetPath(path), fileSize, writeTime);
        if (!stampOk) {
            // ファイルが消えた場合はフォールバックへ切り替える。
            if (entry.loaded) {
                entry.loaded = false;
                entry.stampValid = false;
                ++m_materialGeneration;
                Core::LogWarning("Material load failed: " + path +
                                 " (falling back to inline material)");
            }
            continue;
        }
        if (entry.stampValid && entry.fileSize == fileSize &&
            entry.writeTime == writeTime) {
            continue; // 変更なし
        }
        entry.stampValid = true;
        entry.fileSize = fileSize;
        entry.writeTime = writeTime;
        std::ifstream input(std::filesystem::path(ResolveAssetPath(path)), std::ios::binary);
        std::string text;
        if (input) {
            text.assign(std::istreambuf_iterator<char>(input),
                        std::istreambuf_iterator<char>());
        }
        MaterialData data;
        if (!text.empty() && ParseMaterialJson(text, data)) {
            entry.data = data;
            entry.loaded = true;
        } else {
            entry.loaded = false;
            Core::LogWarning("Material load failed: " + path +
                             " (falling back to inline material)");
        }
        ++m_materialGeneration;
    }
}

void SceneRenderer::SetMaterialPreview(const std::string& relativePath,
                                       const MaterialData& data) {
    if (relativePath.empty()) {
        return;
    }
    m_materialPreviews[relativePath] = data;
    ++m_materialGeneration;
}

void SceneRenderer::ClearMaterialPreview(const std::string& relativePath) {
    if (m_materialPreviews.erase(relativePath) > 0) {
        ++m_materialGeneration;
    }
}

void SceneRenderer::ForgetAsset(const std::string& relativePath) {
    if (relativePath.empty()) {
        return;
    }
    // テクスチャキャッシュは「パス＋条件指紋」キーのため、パスが一致する
    // 全キーを忘れる。インポート設定キャッシュも忘れて meta を読み直させる。
    const auto eraseTextureKeys = [this, &relativePath](auto& container) {
        for (auto it = container.begin(); it != container.end();) {
            if (PathFromImportedKey(it->first) == relativePath) {
                m_textureImporter.Forget(it->first);
                it = container.erase(it);
            } else {
                ++it;
            }
        }
    };
    eraseTextureKeys(m_importedTextures);
    for (auto it = m_failedTextureKeys.begin(); it != m_failedTextureKeys.end();) {
        if (PathFromImportedKey(*it) == relativePath) {
            m_textureImporter.Forget(*it);
            it = m_failedTextureKeys.erase(it);
        } else {
            ++it;
        }
    }
    m_importSettingsCache.erase(relativePath);
    m_fontCache.erase(relativePath);
    m_failedAssets.erase(relativePath);
    // マテリアルアセットのキャッシュと編集中プレビューも忘れる。
    if (m_materialCache.erase(relativePath) > 0 ||
        m_materialPreviews.erase(relativePath) > 0) {
        ++m_materialGeneration;
    }
    // 非同期デコードの状態と完了反映の走査対象も忘れる。
    m_textureDecoder.Forget("sky:" + relativePath);
    m_pendingTextureKeys.erase(
        std::remove_if(m_pendingTextureKeys.begin(), m_pendingTextureKeys.end(),
                       [&relativePath](const std::string& key) {
                           return PathFromImportedKey(key) == relativePath;
                       }),
        m_pendingTextureKeys.end());
    // モデル自体と、そのパスを外部テクスチャとして参照するモデルを作り直させる。
    // 比較は区切りとASCII大小文字の違いを吸収する（パス表記の揺れ対策）。
    const auto normalizeForCompare = [](const std::string& path) {
        std::string normalized;
        normalized.reserve(path.size());
        for (char c : path) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            normalized.push_back(c == '\\' ? '/' : c);
        }
        return normalized;
    };
    const std::string normalizedTarget = normalizeForCompare(relativePath);
    for (auto it = m_modelCache.begin(); it != m_modelCache.end();) {
        bool references = normalizeForCompare(it->first) == normalizedTarget;
        if (!references) {
            for (const Mesh::SubMesh& subMesh : it->second.subMeshes) {
                if (normalizeForCompare(subMesh.texturePath) == normalizedTarget ||
                    normalizeForCompare(subMesh.normalTexturePath) == normalizedTarget ||
                    normalizeForCompare(subMesh.roughnessTexturePath) == normalizedTarget ||
                    normalizeForCompare(subMesh.metallicTexturePath) == normalizedTarget ||
                    normalizeForCompare(subMesh.ambientOcclusionTexturePath) ==
                        normalizedTarget ||
                    normalizeForCompare(subMesh.emissiveTexturePath) == normalizedTarget) {
                    references = true;
                    break;
                }
            }
        }
        if (references) {
            // 進行中のLOD生成結果を無効化する（古い結果で上書きしない）。
            std::lock_guard<std::mutex> lock(m_lodMutex);
            ++m_lodGenerationByPath[it->first];
            it = m_modelCache.erase(it);
        } else {
            ++it;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_lodMutex);
        ++m_lodGenerationByPath[relativePath];
    }
    if (normalizeForCompare(m_skyTexturePath) == normalizedTarget) {
        m_skyTexturePath.clear();
        m_skyTextureReady = false;
        m_skyTextureFailed = false;
        m_skyTexture = Graphics::Texture{};
        m_skyPanoramaPixels.Clear();
    }
}

Graphics::Texture* SceneRenderer::GetSkyTexture(const std::string& relativePath) {
    if (relativePath != m_skyTexturePath) {
        // 旧パスの読み込み結果（デコード済みピクセル）を保持し続けない。
        if (!m_skyTexturePath.empty()) {
            m_textureDecoder.Forget("sky:" + m_skyTexturePath);
        }
        m_skyTexturePath = relativePath;
        m_skyTextureReady = false;
        m_skyTextureFailed = false;
        m_skyTexture = Graphics::Texture{};
        m_skyPanoramaPixels.Clear();
    }
    if (m_skyTextureFailed) {
        return nullptr;
    }
    if (!m_skyTextureReady) {
        // パノラマ画像は数千〜1万ピクセル級が普通であり、フル解像度の
        // 同期デコードはメインスレッドを数秒以上占有してフリーズに見える。
        // 空の背景には長辺4096で十分なため、縮小読み込みで上限を設け、
        // デコード自体も非同期に行う（完了まではグラデーションで描く）。
        constexpr std::uint32_t kSkyTextureMaxDimension = 4096;
        m_textureDecoder.Request("sky:" + relativePath, ResolveAssetPath(relativePath),
                                 kSkyTextureMaxDimension);
        ProcessCompletedTextureLoads();
        if (!m_skyTextureReady) {
            return nullptr;
        }
    }
    return &m_skyTexture;
}

bool SceneRenderer::RenderModelThumbnail(const std::string& relativePath,
                                         Graphics::GraphicsDevice::RenderTarget& target) {
    if (!m_graphics || relativePath.empty() || !target.renderTargetView ||
        !target.shaderResourceView || target.width == 0 || target.height == 0) {
        return false;
    }
    Mesh& mesh = GetModelMesh(relativePath);
    if (m_failedAssets.count(relativePath) > 0 || !mesh.boundsValid) {
        return false;
    }

    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const Core::ModelBounds bounds{mesh.boundsCenter, mesh.boundsRadius, true};
    const Core::ModelThumbnailCamera camera = Core::ComputeModelThumbnailCamera(bounds, aspect);
    const Core::Mat4 view = Core::Mat4LookAtLH(camera.eye, camera.target, camera.up);
    const Core::Mat4 projection =
        Core::Mat4PerspectiveFovLH(camera.fovY, aspect, camera.nearZ, camera.farZ);

    // モデルだけの小さなシーンを作る。Animatorを付けないため、
    // スキンモデルはバインドポーズで描かれる。影は使わない。
    // サムネイルは従来の見た目を保つためポストプロセスを使わない。
    Scene thumbnailScene;
    thumbnailScene.postProcess.enabled = false;
    thumbnailScene.ibl.enabled = false; // サムネイルは従来の環境光で描く
    thumbnailScene.fog.enabled = false; // サムネイルにはフォグを掛けない
    {
        Entity& light = thumbnailScene.CreateEntity("Thumbnail Light");
        // カメラ側の右上から照らす向きにする。
        light.transform.rotation = {0.9f, 0.5f, 0.0f};
        light.light = LightComponent{};
        light.light->castShadow = false;
        light.light->intensity = 1.1f;
    }
    {
        Entity& model = thumbnailScene.CreateEntity("Thumbnail Model");
        model.meshRenderer = MeshRendererComponent{};
        model.meshRenderer->mesh = MeshType::Custom;
        model.meshRenderer->modelPath = relativePath;
    }

    ID3D11DeviceContext* context = m_graphics->GetContext();
    SavedRenderState savedState;
    savedState.Save(context);

    m_graphics->BindRenderTarget(target);
    // 背景はパネルに合う落ち着いた単色にする。
    m_graphics->ClearRenderTarget(target, {0.16f, 0.18f, 0.22f, 1.0f});
    // サムネイル描画はシーン描画のドローコール統計に含めない
    // （Render が統計を確定するため、退避して戻す）。
    const DrawCallStats savedDrawCallStats = m_lastDrawCallStats;
    const LightFrameStats savedLightFrameStats = m_lightFrameStats;
    // サムネイルは1回描いて結果を保持するため、テクスチャを同期読み込みして
    // 実テクスチャで描く（非同期のままだと白いまま保持されてしまう）。
    bool rendered = true;
    m_syncTextureLoads = true;
    try {
        Render(thumbnailScene, view, projection, {}, false, false, nullptr, nullptr);
    } catch (const std::exception& error) {
        // サムネイル生成の失敗でエディタ全体を落とさない。
        Core::LogError(std::string("Model thumbnail render failed: ") + error.what());
        rendered = false;
    } catch (...) {
        Core::LogError("Model thumbnail render failed: unknown error");
        rendered = false;
    }
    m_syncTextureLoads = false;
    m_lastDrawCallStats = savedDrawCallStats;
    m_lightFrameStats = savedLightFrameStats;
    if (rendered) {
        // MSAA結果を表示用テクスチャへ解決してから状態を戻す。
        m_graphics->ResolveRenderTarget(target);
    }

    savedState.Restore(context);
    return rendered;
}

bool SceneRenderer::GetMeshBounds(const Entity& entity, Core::Vec3& outCenter,
                                  float& outRadius) {
    if (!entity.meshRenderer) {
        return false;
    }
    outCenter = {0.0f, 0.0f, 0.0f};
    switch (entity.meshRenderer->mesh) {
    case MeshType::Cube:
        outRadius = 0.8660254f; // 単位立方体の外接球
        return true;
    case MeshType::Plane:
        outRadius = 0.7071068f; // 単位平面（XZ）の外接円
        return true;
    case MeshType::Cylinder:
        outRadius = 0.7071068f; // 半径0.5・高さ1の外接球
        return true;
    case MeshType::Sphere:
        outRadius = 0.5f;
        return true;
    case MeshType::Custom: {
        Mesh& mesh = GetModelMesh(entity.meshRenderer->modelPath);
        if (!mesh.boundsValid) {
            return false;
        }
        outCenter = mesh.boundsCenter;
        outRadius = mesh.boundsRadius;
        return true;
    }
    }
    return false;
}

const ModelSkeleton* SceneRenderer::GetModelSkeleton(const Entity& entity) {
    if (!entity.meshRenderer || entity.meshRenderer->mesh != MeshType::Custom) {
        return nullptr;
    }
    Mesh& mesh = GetModelMesh(entity.meshRenderer->modelPath);
    return mesh.skinned ? &mesh.skeleton : nullptr;
}

SceneRenderer::Mesh& SceneRenderer::GetModelMesh(const std::string& relativePath) {
    const auto it = m_modelCache.find(relativePath);
    if (it != m_modelCache.end()) {
        return it->second;
    }
    if (relativePath.empty() || m_failedAssets.count(relativePath) > 0) {
        return m_cubeMesh;
    }
    // 読み込み〜登録の途中で例外（確保失敗・パス変換失敗等）が漏れても
    // エディタを落とさず、代替の立方体へフォールバックする。
    try {
    std::vector<ModelVertex> modelVertices;
    std::vector<std::uint32_t> indices;
    std::vector<ModelSubMesh> modelSubMeshes;
    ModelSkeleton skeleton;
    std::vector<LodMeshData> cookedLods;
    // クック済みモデル（LOD付き）が有効なら高速に読み込む。
    // 壊れている・古い場合は原本から読み直す。
    const ModelImportSettings modelSettings =
        LoadModelImportSettings(m_assetBaseDirectory, relativePath);
    std::vector<std::uint8_t> fileBytes;
    const bool haveBytes = ReadFileBytes(ResolveAssetPath(relativePath), fileBytes);
    const std::uint64_t contentHash = haveBytes ? HashBytes(fileBytes) : 0;
    const std::uint64_t modelFingerprint = ModelSettingsFingerprint(modelSettings);
    bool fromCooked = false;
    if (haveBytes) {
        std::vector<std::uint8_t> cookedBytes;
        if (ReadFileBytes(ModelCacheFilePath(m_assetBaseDirectory, relativePath,
                                             contentHash, modelFingerprint),
                          cookedBytes)) {
            CookedModelData cooked;
            if (ParseCookedModel(cookedBytes, contentHash, modelFingerprint, cooked) &&
                SanitizeLoadedModel(cooked.vertices, cooked.indices, cooked.subMeshes,
                                    cooked.skeleton)) {
                modelVertices = std::move(cooked.vertices);
                indices = std::move(cooked.indices);
                modelSubMeshes = std::move(cooked.subMeshes);
                skeleton = std::move(cooked.skeleton);
                cookedLods = std::move(cooked.lods);
                fromCooked = true;
            }
        }
    }
    if (!fromCooked) {
        const bool isFbx = Core::Utf8ExtensionLower(relativePath) == ".fbx";
        const bool loaded =
            isFbx ? LoadFbxModel(ResolveAssetPath(relativePath), modelVertices, indices,
                                 modelSubMeshes, skeleton)
                  : LoadObjModel(ResolveAssetPath(relativePath), modelVertices, indices);
        if (!loaded) {
            Core::LogError("Model load failed: " + relativePath);
            m_failedAssets.insert(relativePath);
            return m_cubeMesh;
        }
        // 壊れたモデルデータで描画経路が範囲外アクセスしないよう検証・補正する。
        if (!SanitizeLoadedModel(modelVertices, indices, modelSubMeshes, skeleton)) {
            Core::LogError("Model data is invalid: " + relativePath);
            m_failedAssets.insert(relativePath);
            return m_cubeMesh;
        }
    }
    // LOD生成依頼用の控え（骨格は後でメッシュへ移動するため先に取る）。
    ModelSkeleton skeletonCopy = skeleton;
    std::vector<char> morphReferenced(modelVertices.size(), 0);
    for (const ModelBlendShapeChannel& channel : skeleton.blendShapes) {
        for (const ModelBlendShapeChannel::Entry& entry : channel.entries) {
            if (entry.vertex < morphReferenced.size()) {
                morphReferenced[entry.vertex] = 1;
            }
        }
    }
    std::vector<Vertex> vertices;
    vertices.reserve(modelVertices.size());
    for (const ModelVertex& v : modelVertices) {
        Vertex vertex;
        vertex.position = v.position;
        vertex.normal = v.normal;
        vertex.uv = v.uv;
        vertex.color = v.color;
        vertex.tangent = v.tangent;
        vertex.tangentSign = v.tangentSign;
        for (int b = 0; b < 4; ++b) {
            vertex.boneIndices[b] = v.boneIndices[b];
            vertex.boneWeights[b] = v.boneWeights[b];
        }
        vertices.push_back(vertex);
    }
    Mesh mesh;
    {
        // バインドポーズの頂点からバウンディング球を求める（サムネイル用）。
        std::vector<Core::Vec3> positions;
        positions.reserve(modelVertices.size());
        for (const ModelVertex& v : modelVertices) {
            positions.push_back(v.position);
        }
        const Core::ModelBounds bounds = Core::ComputeModelBounds(positions);
        mesh.boundsCenter = bounds.center;
        mesh.boundsRadius = bounds.radius;
        mesh.boundsValid = bounds.valid;
    }
    if (!CreateMesh(*m_graphics, vertices, indices, mesh.vertexBuffer, mesh.indexBuffer)) {
        Core::LogError("Model buffer creation failed: " + relativePath);
        m_failedAssets.insert(relativePath);
        return m_cubeMesh;
    }
    // 骨格とブレンドシェイプをGPU用バッファへ変換する。
    mesh.skeleton = std::move(skeleton);
    mesh.skinned = mesh.skeleton.HasSkin() || !mesh.skeleton.blendShapes.empty();
    if (mesh.skeleton.blendShapes.size() > 512) {
        Core::LogError("Model has too many blend shapes (GPU limit 512): " + relativePath);
    }
    {
        // シェーダ側のウェイト配列は512チャンネルまでしか無いため、
        // 超えた分はモーフバッファへ入れない。
        const std::size_t channelLimit =
            std::min<std::size_t>(mesh.skeleton.blendShapes.size(), 512);
        std::vector<MorphRangeGpu> ranges(vertices.size(), MorphRangeGpu{0, 0});
        for (std::size_t c = 0; c < channelLimit; ++c) {
            for (const ModelBlendShapeChannel::Entry& entry :
                 mesh.skeleton.blendShapes[c].entries) {
                if (entry.vertex < ranges.size()) {
                    ranges[entry.vertex].count++;
                }
            }
        }
        std::uint32_t running = 0;
        for (MorphRangeGpu& range : ranges) {
            range.start = running;
            running += range.count;
            range.count = 0; // 書き込み位置として再利用し、後で個数に戻す
        }
        std::vector<MorphEntryGpu> entries(running);
        for (std::size_t c = 0; c < channelLimit; ++c) {
            for (const ModelBlendShapeChannel::Entry& entry :
                 mesh.skeleton.blendShapes[c].entries) {
                if (entry.vertex >= ranges.size()) {
                    continue;
                }
                MorphRangeGpu& range = ranges[entry.vertex];
                MorphEntryGpu& gpu = entries[range.start + range.count++];
                gpu.channel = static_cast<std::uint32_t>(c);
                gpu.positionOffset[0] = entry.positionOffset.x;
                gpu.positionOffset[1] = entry.positionOffset.y;
                gpu.positionOffset[2] = entry.positionOffset.z;
                gpu.normalOffset[0] = entry.normalOffset.x;
                gpu.normalOffset[1] = entry.normalOffset.y;
                gpu.normalOffset[2] = entry.normalOffset.z;
                gpu.padding = 0.0f;
            }
        }
        mesh.morphEntryCount = static_cast<std::uint32_t>(entries.size());
        if (mesh.morphEntryCount > 0) {
            if (!mesh.morphEntries.Create(m_graphics->GetDevice(), entries.data(),
                                          sizeof(MorphEntryGpu), mesh.morphEntryCount) ||
                !mesh.morphRanges.Create(m_graphics->GetDevice(), ranges.data(),
                                         sizeof(MorphRangeGpu),
                                         static_cast<std::uint32_t>(ranges.size()))) {
                Core::LogError("Morph buffer creation failed: " + relativePath);
                mesh.morphEntryCount = 0;
            }
        }
    }
    // サブメッシュごとにテクスチャを解決する（埋め込み優先、次にモデルと同じフォルダのファイル）。
    // 拡散テクスチャはsRGB、法線・粗さ・金属感はリニアで読む。
    const auto resolveTexture = [this, &relativePath](const ModelTextureInfo& info,
                                                      TextureUsage usage, bool srgb,
                                                      Graphics::Texture& embeddedTexture,
                                                      bool& hasEmbeddedTexture,
                                                      std::string& outPath) {
        hasEmbeddedTexture = false;
        outPath.clear();
        if (!info.embedded.empty()) {
            // 埋め込みテクスチャもファイルと同じインポート処理
            // （ミップ生成・圧縮）を通す。設定は用途の既定を使う。
            Graphics::DecodedImage image;
            if (Graphics::DecodeImageMemory(info.embedded.data(), info.embedded.size(),
                                            image)) {
                const TextureProcessOptions options = ResolveTextureProcessOptions(
                    TextureImportSettings{}, usage, srgb, m_formatSupport);
                const ProcessedTexture processed = ProcessTexturePixels(
                    image.rgbaPixels.data(), image.width, image.height, options);
                if (processed.IsValid() &&
                    embeddedTexture.CreateFromMipData(
                        m_graphics->GetDevice(), DxgiFormatOf(processed), processed.width,
                        processed.height, processed.mipData, processed.hasAlpha,
                        processed.midAlphaRatio)) {
                    hasEmbeddedTexture = true;
                    return;
                }
            }
        }
        if (info.fileName.empty()) {
            return;
        }
        std::string normalized = info.fileName;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        // FBX内のテクスチャ名は文字コードや長さが想定外のことがあるため、
        // 例外を投げない変換・存在確認だけを使う。
        const std::string modelDir = Core::Utf8ParentPath(relativePath);
        const std::string candidate = Core::JoinUtf8Path(modelDir, normalized);
        const std::string candidateByName =
            Core::JoinUtf8Path(modelDir, Core::Utf8FileName(normalized));
        if (!candidate.empty() && Core::PathExistsNoThrow(ResolveAssetPath(candidate))) {
            outPath = candidate;
        } else if (!candidateByName.empty() &&
                   Core::PathExistsNoThrow(ResolveAssetPath(candidateByName))) {
            outPath = candidateByName;
        } else {
            Core::LogWarning("Model texture not found: " + info.fileName);
        }
    };
    for (const ModelSubMesh& modelSubMesh : modelSubMeshes) {
        Mesh::SubMesh subMesh;
        subMesh.indexOffset = modelSubMesh.indexOffset;
        subMesh.indexCount = modelSubMesh.indexCount;
        subMesh.alphaCutout = modelSubMesh.alphaCutout;
        subMesh.roughness = modelSubMesh.roughness;
        subMesh.metallic = modelSubMesh.metallic;
        subMesh.ambientOcclusion = modelSubMesh.ambientOcclusion;
        subMesh.normalScale = modelSubMesh.normalScale;
        resolveTexture(modelSubMesh.texture, TextureUsage::Color, true,
                       subMesh.embeddedTexture, subMesh.hasEmbeddedTexture,
                       subMesh.texturePath);
        resolveTexture(modelSubMesh.normalTexture, TextureUsage::Normal, false,
                       subMesh.embeddedNormalTexture, subMesh.hasEmbeddedNormalTexture,
                       subMesh.normalTexturePath);
        resolveTexture(modelSubMesh.roughnessTexture, TextureUsage::Data, false,
                       subMesh.embeddedRoughnessTexture, subMesh.hasEmbeddedRoughnessTexture,
                       subMesh.roughnessTexturePath);
        resolveTexture(modelSubMesh.metallicTexture, TextureUsage::Data, false,
                       subMesh.embeddedMetallicTexture, subMesh.hasEmbeddedMetallicTexture,
                       subMesh.metallicTexturePath);
        resolveTexture(modelSubMesh.ambientOcclusionTexture, TextureUsage::Data, false,
                       subMesh.embeddedAmbientOcclusionTexture,
                       subMesh.hasEmbeddedAmbientOcclusionTexture,
                       subMesh.ambientOcclusionTexturePath);
        // 発光は色テクスチャとしてsRGBで読む。強さ0の場合は解決自体を行わない
        // （ローダー側でもテクスチャを取り込まない）。
        subMesh.emissiveColor = modelSubMesh.emissiveColor;
        subMesh.emissiveIntensity = modelSubMesh.emissiveIntensity;
        if (subMesh.emissiveIntensity > 0.0f) {
            resolveTexture(modelSubMesh.emissiveTexture, TextureUsage::Color, true,
                           subMesh.embeddedEmissiveTexture,
                           subMesh.hasEmbeddedEmissiveTexture, subMesh.emissiveTexturePath);
        }
        mesh.subMeshes.push_back(std::move(subMesh));
    }
    mesh.triangleCount = static_cast<std::uint32_t>(indices.size() / 3);
    // クック済みから読んだ場合はLODバッファも同時に作る。
    if (fromCooked && !cookedLods.empty()) {
        UploadLodLevels(mesh, cookedLods);
    }
    Mesh& inserted = m_modelCache.emplace(relativePath, std::move(mesh)).first->second;
    // 原本から読んだ場合はLOD生成を非同期で依頼する
    // （完了まではLOD0で描き、完了後にバッファが追加される）。
    if (!fromCooked && haveBytes && modelSettings.lodEnabled &&
        modelSettings.lodLevels > 0) {
        RequestLodGeneration(relativePath, modelVertices, indices, modelSubMeshes,
                             std::move(skeletonCopy), std::move(morphReferenced),
                             modelSettings, contentHash, modelFingerprint);
    }
    return inserted;
    } catch (const std::exception& error) {
        Core::LogError("Model load failed: " + relativePath + " (" + error.what() + ")");
        m_failedAssets.insert(relativePath);
        return m_cubeMesh;
    } catch (...) {
        Core::LogError("Model load failed: " + relativePath + " (unknown error)");
        m_failedAssets.insert(relativePath);
        return m_cubeMesh;
    }
}

} // namespace MuDX::Engine
