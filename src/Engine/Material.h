#pragma once

#include <string>

#include "../Core/Math.h"
#include "nlohmann/json.hpp"

namespace MuDX::Engine {

// 共有マテリアルアセット（.material.json）の内容。
// エンティティの MeshRenderer が materialPath で参照し、複数の
// エンティティで同じ質感を共有できる。参照が無い場合は従来どおり
// エンティティ側のインライン値（色・テクスチャ・上書き値）を使う。
//
// テクスチャのチャンネル規約:
//   AO（環境遮蔽）: R成分
//   粗さ: G成分
//   金属度: B成分
// グレースケールの単体テクスチャは全成分が同じ値のためそのまま使え、
// ORMパックテクスチャ（R:AO、G:粗さ、B:金属度）を3つのスロットへ
// 同じファイルで割り当てても正しく働く。
// 色空間: ベースカラーと発光のテクスチャはsRGB、法線・粗さ・金属度・
// AOはリニアとして読み込む。
struct MaterialData {
    Core::Color baseColor{1.0f, 1.0f, 1.0f, 1.0f}; // 基本色（表示用sRGB）
    std::string baseColorTexturePath;              // 基本色テクスチャ（sRGB）
    std::string normalTexturePath;                 // 法線マップ（リニア）
    float normalScale = 1.0f;                      // 法線マップの強さ（0〜4）
    float roughness = 0.5f;                        // 粗さ（0: 鏡面、1: 拡散）
    std::string roughnessTexturePath;              // 粗さテクスチャ（G成分、リニア）
    float metallic = 0.0f;                         // 金属度（0: 非金属、1: 金属）
    std::string metallicTexturePath;               // 金属度テクスチャ（B成分、リニア）
    float ambientOcclusion = 1.0f;                 // AOの強さ（0: 無効、1: テクスチャどおり）
    std::string ambientOcclusionTexturePath;       // AOテクスチャ（R成分、リニア）
    Core::Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f}; // 発光色（表示用sRGB）
    float emissiveIntensity = 0.0f;                    // 発光の強さ（0〜16）
    std::string emissiveTexturePath;                   // 発光テクスチャ（sRGB）
};

// マテリアルファイル形式の現在のバージョン。
inline constexpr int kMaterialFormatVersion = 1;

// 値を有効範囲へ丸める（非有限値は fallback）。
float ClampMaterialScalar(float value, float minValue, float maxValue, float fallback);

// マテリアルの各値を有効範囲へ丸める（読み込み時と保存時に使う）。
void ClampMaterialData(MaterialData& material);

// マテリアルをJSONオブジェクトへ変換する（丸め済みの値を書く）。
nlohmann::json MaterialToJson(const MaterialData& material);

// JSONオブジェクトからマテリアルを読む。型が合わない項目は既定値で読む。
// version が現在の形式より新しい場合は false（未知キーを落として
// 旧形式へ書き換えてしまう事故を防ぐため、シーンと同じ扱い）。
bool MaterialFromJson(const nlohmann::json& json, MaterialData& out);

// マテリアルをJSONテキストへ変換する。
std::string SerializeMaterialJson(const MaterialData& material);

// JSONテキストからマテリアルを読む。パース失敗・形式不一致は false。
bool ParseMaterialJson(const std::string& text, MaterialData& out);

} // namespace MuDX::Engine
