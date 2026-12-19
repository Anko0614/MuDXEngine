#pragma once

#include <algorithm>
#include <functional>
#include <string>

#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "UiInspector.h"
#include "imgui.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// スカイボックス（空の背景）の設定欄。ファイル選択ダイアログ等の
// エディタ依存処理はコールバックで受け取り、欄の描画と値の反映だけを
// ここで行う（実ImGuiハーネスでそのまま検証できるようにするため）。
struct SkyInspectorCallbacks {
    // テクスチャ選択。選んだ相対パス（未選択・失敗時は空文字列）を返す。
    std::function<std::string()> pickTexture;
    // ドロップされたパスがテクスチャとして使えるか。
    std::function<bool(const std::string&)> isTexturePath;
};

// スカイ設定の編集欄を描く。値が変わったら true を返す。
inline bool DrawSkyInspectorFields(Engine::SkySettings& sky,
                                   const SkyInspectorCallbacks& callbacks) {
    bool changed = false;
    changed |= ImGui::Checkbox("Sky Enabled", &sky.enabled);
    ItemTip(kTipSkyEnabled);
    if (!sky.enabled) {
        ImGui::TextDisabled("The clear color is shown as the background.");
        return changed;
    }

    const char* modes[] = {"Gradient", "Panorama Texture"};
    int modeIndex = sky.useTexture ? 1 : 0;
    if (ImGui::Combo("Sky Mode", &modeIndex, modes, 2)) {
        sky.useTexture = modeIndex == 1;
        changed = true;
    }
    ItemTip(kTipSkyMode);

    if (sky.useTexture) {
        changed |= ui_inspector_detail::DrawAssetPathField(
            "Panorama", sky.texturePath, callbacks.pickTexture, callbacks.isTexturePath,
            "(Click to select panorama image)", kTipSkyPanorama);
        ImGui::TextDisabled("Equirectangular image. Falls back to the gradient\n"
                            "when the image cannot be loaded.");
    } else {
        changed |= ColorEdit3Field("Zenith Color", &sky.zenithColor.r);
        ItemTip(kTipSkyZenithColor);
        changed |= ColorEdit3Field("Horizon Color", &sky.horizonColor.r);
        ItemTip(kTipSkyHorizonColor);
        changed |= ColorEdit3Field("Ground Color", &sky.groundColor.r);
        ItemTip(kTipSkyGroundColor);
        changed |= SliderFloatField("Gradient Exponent", &sky.gradientExponent, 0.05f, 4.0f);
        NumericItemTip(kTipSkyGradientExponent);
    }

    changed |= ImGui::Checkbox("Sun", &sky.sunEnabled);
    ItemTip(kTipSkySun);
    if (sky.sunEnabled) {
        changed |= SliderFloatField("Sun Size (deg)", &sky.sunSizeDegrees, 0.1f, 10.0f);
        NumericItemTip(kTipSkySunSize);
        changed |= SliderFloatField("Sun Intensity", &sky.sunIntensity, 0.0f, 5.0f);
        NumericItemTip(kTipSkySunIntensity);
        ImGui::TextDisabled("The sun follows the directional light.");
    }
    // スライダー範囲外の直接入力でも壊れた値を持ち込まない。
    sky.gradientExponent = std::clamp(sky.gradientExponent, 0.05f, 8.0f);
    sky.sunSizeDegrees = std::clamp(sky.sunSizeDegrees, 0.1f, 30.0f);
    sky.sunIntensity = std::clamp(sky.sunIntensity, 0.0f, 10.0f);
    return changed;
}

} // namespace MuDX::Editor
