#include "Material.h"

#include <algorithm>
#include <cmath>

#include "ShadingMath.h"

namespace MuDX::Engine {

namespace {

using Json = nlohmann::json;

// 非有限の成分は0として書き出す（NaN/InfをJSONへ混ぜない）。
float FiniteOrZero(float value) {
    return std::isfinite(value) ? value : 0.0f;
}

Json ColorToJson(const Core::Color& color) {
    return Json::array({FiniteOrZero(color.r), FiniteOrZero(color.g),
                        FiniteOrZero(color.b), FiniteOrZero(color.a)});
}

// 型確認付きで色を読む（型が合わない場合は fallback）。
Core::Color ColorFromJson(const Json& json, const Core::Color& fallback) {
    if (!json.is_array() || json.size() < 3 || !json[0].is_number() ||
        !json[1].is_number() || !json[2].is_number()) {
        return fallback;
    }
    Core::Color color{json[0].get<float>(), json[1].get<float>(),
                      json[2].get<float>(), fallback.a};
    if (json.size() >= 4 && json[3].is_number()) {
        color.a = json[3].get<float>();
    }
    if (!std::isfinite(color.r) || !std::isfinite(color.g) ||
        !std::isfinite(color.b) || !std::isfinite(color.a)) {
        return fallback;
    }
    return color;
}

float FloatFromJson(const Json& object, const char* key, float fallback) {
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    const float value = it->get<float>();
    return std::isfinite(value) ? value : fallback;
}

std::string StringFromJson(const Json& object, const char* key) {
    if (!object.is_object()) {
        return {};
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return {};
    }
    return it->get<std::string>();
}

float ClampColorChannel(float value) {
    return ClampMaterialScalar(value, 0.0f, 1.0f, 0.0f);
}

} // namespace

float ClampMaterialScalar(float value, float minValue, float maxValue, float fallback) {
    return std::isfinite(value) ? std::clamp(value, minValue, maxValue) : fallback;
}

void ClampMaterialData(MaterialData& material) {
    material.baseColor.r = ClampColorChannel(material.baseColor.r);
    material.baseColor.g = ClampColorChannel(material.baseColor.g);
    material.baseColor.b = ClampColorChannel(material.baseColor.b);
    material.baseColor.a = ClampColorChannel(material.baseColor.a);
    material.normalScale = ClampMaterialScalar(material.normalScale, 0.0f, 4.0f, 1.0f);
    material.roughness = ClampMaterialScalar(material.roughness, 0.0f, 1.0f, 0.5f);
    material.metallic = ClampMaterialScalar(material.metallic, 0.0f, 1.0f, 0.0f);
    material.ambientOcclusion =
        ClampMaterialScalar(material.ambientOcclusion, 0.0f, 1.0f, 1.0f);
    material.emissiveColor.r = ClampEmissiveColorChannel(material.emissiveColor.r);
    material.emissiveColor.g = ClampEmissiveColorChannel(material.emissiveColor.g);
    material.emissiveColor.b = ClampEmissiveColorChannel(material.emissiveColor.b);
    material.emissiveColor.a = 1.0f;
    material.emissiveIntensity = ClampEmissiveIntensity(material.emissiveIntensity);
}

Json MaterialToJson(const MaterialData& material) {
    MaterialData clamped = material;
    ClampMaterialData(clamped);
    Json json;
    json["version"] = kMaterialFormatVersion;
    json["baseColor"] = ColorToJson(clamped.baseColor);
    json["baseColorTexture"] = clamped.baseColorTexturePath;
    json["normalTexture"] = clamped.normalTexturePath;
    json["normalScale"] = clamped.normalScale;
    json["roughness"] = clamped.roughness;
    json["roughnessTexture"] = clamped.roughnessTexturePath;
    json["metallic"] = clamped.metallic;
    json["metallicTexture"] = clamped.metallicTexturePath;
    json["ambientOcclusion"] = clamped.ambientOcclusion;
    json["ambientOcclusionTexture"] = clamped.ambientOcclusionTexturePath;
    json["emissiveColor"] = ColorToJson(clamped.emissiveColor);
    json["emissiveIntensity"] = clamped.emissiveIntensity;
    json["emissiveTexture"] = clamped.emissiveTexturePath;
    return json;
}

bool MaterialFromJson(const Json& json, MaterialData& out) {
    if (!json.is_object()) {
        return false;
    }
    // version が無い旧形式はそのまま読む。数値でない・未来の形式は失敗とする。
    if (json.contains("version")) {
        const Json& version = json["version"];
        const double versionValue = version.is_number() ? version.get<double>() : 0.0;
        if (!version.is_number() || !std::isfinite(versionValue) ||
            versionValue > static_cast<double>(kMaterialFormatVersion)) {
            return false;
        }
    }
    MaterialData material;
    material.baseColor =
        ColorFromJson(json.value("baseColor", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
    material.baseColorTexturePath = StringFromJson(json, "baseColorTexture");
    material.normalTexturePath = StringFromJson(json, "normalTexture");
    material.normalScale = FloatFromJson(json, "normalScale", 1.0f);
    material.roughness = FloatFromJson(json, "roughness", 0.5f);
    material.roughnessTexturePath = StringFromJson(json, "roughnessTexture");
    material.metallic = FloatFromJson(json, "metallic", 0.0f);
    material.metallicTexturePath = StringFromJson(json, "metallicTexture");
    material.ambientOcclusion = FloatFromJson(json, "ambientOcclusion", 1.0f);
    material.ambientOcclusionTexturePath = StringFromJson(json, "ambientOcclusionTexture");
    material.emissiveColor =
        ColorFromJson(json.value("emissiveColor", Json()), {0.0f, 0.0f, 0.0f, 1.0f});
    material.emissiveIntensity = FloatFromJson(json, "emissiveIntensity", 0.0f);
    material.emissiveTexturePath = StringFromJson(json, "emissiveTexture");
    ClampMaterialData(material);
    out = material;
    return true;
}

std::string SerializeMaterialJson(const MaterialData& material) {
    // 万一UTF-8でない文字列が混ざっても例外で落ちないよう、置換して出力する。
    return MaterialToJson(material).dump(2, ' ', false, Json::error_handler_t::replace);
}

bool ParseMaterialJson(const std::string& text, MaterialData& out) {
    const Json json = Json::parse(text, nullptr, false);
    if (json.is_discarded()) {
        return false;
    }
    return MaterialFromJson(json, out);
}

} // namespace MuDX::Engine
