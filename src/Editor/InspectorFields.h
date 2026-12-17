#pragma once

#include <array>

#include "imgui.h"

namespace MuDX::Editor {

// Inspectorの数値欄の共通部品。
//
// 同梱ImGui（1.93）のDrag/Sliderは、ドラッグ操作では範囲内に収まるが、
// Ctrl+クリックの直接入力は ImGuiSliderFlags_ClampOnInput を付けない限り
// 範囲外の値も受け付ける。この性質を活かし、スライダー欄でも
// 範囲外の直接入力を妨げない（範囲はドラッグ/スライダー操作時にのみ効く）。
// ドラッグ速度の修飾（Shiftで10倍、Altで1/100）はImGui標準の挙動を使う。
// 表示書式は従来どおり小数3桁（"%.3f"）に統一する。

inline constexpr const char* kInspectorFloatFormat = "%.3f";

// 範囲付きドラッグ欄（min/maxはドラッグ時のみ効く）。
inline bool DragFloatField(const char* label, float* value, float speed, float minValue,
                           float maxValue) {
    return ImGui::DragFloat(label, value, speed, minValue, maxValue,
                            kInspectorFloatFormat);
}

// 範囲なしドラッグ欄。
inline bool DragFloatField(const char* label, float* value, float speed) {
    return ImGui::DragFloat(label, value, speed, 0.0f, 0.0f, kInspectorFloatFormat);
}

inline bool DragFloat2Field(const char* label, float* values, float speed, float minValue,
                            float maxValue) {
    return ImGui::DragFloat2(label, values, speed, minValue, maxValue,
                             kInspectorFloatFormat);
}

inline bool DragFloat3Field(const char* label, float* values, float speed, float minValue,
                            float maxValue) {
    return ImGui::DragFloat3(label, values, speed, minValue, maxValue,
                             kInspectorFloatFormat);
}

inline bool DragFloat3Field(const char* label, float* values, float speed) {
    return ImGui::DragFloat3(label, values, speed, 0.0f, 0.0f, kInspectorFloatFormat);
}

inline bool DragIntField(const char* label, int* value, float speed, int minValue,
                         int maxValue) {
    return ImGui::DragInt(label, value, speed, minValue, maxValue);
}

// スライダー欄。ドラッグ/クリック操作は範囲内に収まり、
// Ctrl+クリックの直接入力では範囲外の値も入れられる。
// 範囲外の値が入っている間はつまみが端に寄り、数値表示は実際の値を示す。
inline bool SliderFloatField(const char* label, float* value, float minValue,
                             float maxValue) {
    return ImGui::SliderFloat(label, value, minValue, maxValue, kInspectorFloatFormat);
}

// 成分ごとに「複数選択で値が異なる」表示ができる3成分ドラッグ欄。
// mixed[i] が真の成分は値の代わりに "-" を表示する（ImGuiのMixedValue）。
// 編集自体は通常どおり効くため、呼び出し側で変化分をデルタ適用できる。
inline bool DragFloat3MixedField(const char* label, float values[3],
                                 const std::array<bool, 3>& mixed, float speed,
                                 float minValue, float maxValue) {
    ImGui::PushID(label);
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    const float totalWidth = ImGui::CalcItemWidth();
    const float itemWidth = (totalWidth - spacing * 2.0f) / 3.0f;
    bool changed = false;
    for (int i = 0; i < 3; ++i) {
        if (i > 0) {
            ImGui::SameLine(0.0f, spacing);
        }
        ImGui::PushID(i);
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed[i]);
        ImGui::SetNextItemWidth(itemWidth);
        changed |= ImGui::DragFloat("##component", &values[i], speed, minValue, maxValue,
                                    kInspectorFloatFormat);
        ImGui::PopItemFlag();
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::SameLine(0.0f, spacing);
    ImGui::AlignTextToFramePadding();
    // ラベルの "##" 以降はID用なので表示しない（ImGui標準のラベル規則）。
    const char* labelEnd = label;
    while (labelEnd[0] != '\0' && !(labelEnd[0] == '#' && labelEnd[1] == '#')) {
        ++labelEnd;
    }
    ImGui::TextUnformatted(label, labelEnd);
    return changed;
}

} // namespace MuDX::Editor
