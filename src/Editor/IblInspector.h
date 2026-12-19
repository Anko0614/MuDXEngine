#pragma once

#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "imgui.h"
#include "../Engine/IblMath.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// スカイボックスからの環境光（IBL）の設定欄。
// 欄の描画と値の反映だけをここで行う（実ImGuiハーネスで検証できるようにするため）。
// 値が変わったら true を返す。
inline bool DrawIblInspectorFields(Engine::IblSettings& settings) {
    bool changed = false;
    changed |= ImGui::Checkbox("Sky Lighting (IBL)", &settings.enabled);
    ItemTip(kTipIblEnabled);
    if (!settings.enabled) {
        ImGui::TextDisabled("The fixed hemisphere ambient light is used.");
        return changed;
    }

    // スライダー範囲は ClampIblSettings の範囲と揃える。
    changed |= SliderFloatField("Environment Intensity", &settings.intensity, 0.0f, 4.0f);
    NumericItemTip(kTipIblIntensity);
    ImGui::TextDisabled("The sky lights and reflects on materials.\n"
                        "It follows the sky settings above.");
    // スライダー範囲外の直接入力でも壊れた値を持ち込まない。
    Engine::ClampIblSettings(settings);
    return changed;
}

} // namespace MuDX::Editor
