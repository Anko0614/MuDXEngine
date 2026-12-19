#pragma once

#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "imgui.h"
#include "../Engine/FogMath.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// 距離フォグの設定欄。
// 欄の描画と値の反映だけをここで行う（実ImGuiハーネスで検証できるようにするため）。
// 値が変わったら true を返す。
inline bool DrawFogInspectorFields(Engine::FogSettings& settings) {
    bool changed = false;
    changed |= ImGui::Checkbox("Fog Enabled", &settings.enabled);
    ItemTip(kTipFogEnabled);
    if (!settings.enabled) {
        ImGui::TextDisabled("Distant objects fade into the fog color.");
        return changed;
    }

    int modeIndex = settings.mode == Engine::FogMode::Exponential ? 1 : 0;
    if (ImGui::Combo("Fog Mode", &modeIndex, "Linear\0Exponential\0")) {
        settings.mode =
            modeIndex == 1 ? Engine::FogMode::Exponential : Engine::FogMode::Linear;
        changed = true;
    }
    ItemTip(kTipFogMode);
    if (settings.mode == Engine::FogMode::Exponential) {
        // スライダー範囲はクランプ範囲と一致させる（範囲外の直接入力値で
        // つまみが端に張り付き、次のドラッグで値が跳ぶのを防ぐ）。
        changed |= SliderFloatField("Fog Density", &settings.density, 0.0f,
                                    Engine::kFogMaxDensity);
        NumericItemTip(kTipFogDensity);
        ImGui::TextDisabled("Higher density makes the fog thicker near the camera.");
    } else {
        changed |= DragFloatField("Fog Start Distance", &settings.startDistance, 0.1f, 0.0f,
                                  Engine::kFogMaxDistance);
        NumericItemTip(kTipFogStartDistance);
        changed |= DragFloatField("Fog End Distance", &settings.endDistance, 0.1f, 0.0f,
                                  Engine::kFogMaxDistance);
        NumericItemTip(kTipFogEndDistance);
        ImGui::TextDisabled("Objects blend into the fog color between these distances.");
    }

    changed |= ImGui::Checkbox("Follow Horizon Color", &settings.followHorizonColor);
    ItemTip(kTipFogFollowHorizon);
    if (settings.followHorizonColor) {
        ImGui::TextDisabled("The fog color follows the sky horizon color.");
    } else {
        changed |= ColorEdit3Field("Fog Color", &settings.color.r);
        ItemTip(kTipFogColor);
    }
    // 直接入力で開始>終了などの不正値が入っても壊れた値を持ち込まない。
    Engine::ClampFogSettings(settings);
    return changed;
}

} // namespace MuDX::Editor
