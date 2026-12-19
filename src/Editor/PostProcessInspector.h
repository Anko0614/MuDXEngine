#pragma once

#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "imgui.h"
#include "../Engine/PostProcessMath.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// ポストプロセス（ブルーム＋トーンマッピング）の設定欄。
// 欄の描画と値の反映だけをここで行う（実ImGuiハーネスで検証できるようにするため）。
// 値が変わったら true を返す。
inline bool DrawPostProcessInspectorFields(Engine::PostProcessSettings& settings) {
    bool changed = false;
    changed |= ImGui::Checkbox("Post Process Enabled", &settings.enabled);
    ItemTip(kTipPostEnabled);
    if (!settings.enabled) {
        ImGui::TextDisabled("The scene is rendered without HDR post processing.");
        return changed;
    }

    // スライダー範囲は ClampPostProcessSettings の範囲と揃える
    // （範囲外の直接入力値でつまみが端に張り付き、ドラッグで跳ぶのを防ぐ）。
    changed |= SliderFloatField("Exposure", &settings.exposure, 0.05f, 8.0f);
    NumericItemTip(kTipPostExposure);
    changed |= ImGui::Checkbox("Tone Mapping (ACES)", &settings.tonemapping);
    ItemTip(kTipPostToneMapping);
    changed |= ImGui::Checkbox("Bloom", &settings.bloomEnabled);
    ItemTip(kTipPostBloom);
    if (settings.bloomEnabled) {
        changed |= SliderFloatField("Bloom Threshold", &settings.bloomThreshold, 0.0f, 4.0f);
        NumericItemTip(kTipPostBloomThreshold);
        changed |= SliderFloatField("Bloom Intensity", &settings.bloomIntensity, 0.0f, 3.0f);
        NumericItemTip(kTipPostBloomIntensity);
        ImGui::TextDisabled("Bright areas (sun, specular highlights) glow.\n"
                            "Lower the threshold to make more areas glow.");
    }
    // スライダー範囲外の直接入力でも壊れた値を持ち込まない。
    Engine::ClampPostProcessSettings(settings);
    return changed;
}

} // namespace MuDX::Editor
