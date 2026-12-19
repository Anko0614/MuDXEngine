#pragma once

#include <array>
#include <cmath>

#include "imgui.h"

namespace MuDX::Editor {

// Inspectorの数値欄の共通部品。
//
// 同梱ImGui（1.93）のDrag/Sliderは、ドラッグ操作では範囲内に収まるが、
// Ctrl+クリックの直接入力は ImGuiSliderFlags_ClampOnInput を付けない限り
// 範囲外の値も受け付ける。この性質を活かし、スライダー欄でも
// 範囲外の直接入力を妨げない（範囲はドラッグ/スライダー操作時にのみ効く）。
// ただし直接入力は sscanf("%f") で解釈されるため "nan" / "inf" / "1e999"
// のような非有限値も通ってしまう。非有限値はシーンやカメラを壊すため、
// この部品側で受け付けず、直前の有限値へ戻す（範囲外の有限値は従来どおり通す）。
// ドラッグ速度の修飾（Shiftで10倍、Altで1/100）はImGui標準の挙動を使う。
// 表示書式は従来どおり小数3桁（"%.3f"）に統一する。

inline constexpr const char* kInspectorFloatFormat = "%.3f";

namespace InspectorFieldsDetail {

// 非有限になった成分を直前の値へ戻す。戻したら true（変更なし扱いにする）。
// 直前の値自体が非有限な場合は0へ戻す（壊れた値を残さないため）。
inline bool RevertIfNonFinite(float* value, float previous) {
    if (std::isfinite(*value)) {
        return false;
    }
    *value = std::isfinite(previous) ? previous : 0.0f;
    return true;
}

} // namespace InspectorFieldsDetail

// 範囲付きドラッグ欄（min/maxはドラッグ時のみ効く）。
inline bool DragFloatField(const char* label, float* value, float speed, float minValue,
                           float maxValue) {
    const float previous = *value;
    const bool changed = ImGui::DragFloat(label, value, speed, minValue, maxValue,
                                          kInspectorFloatFormat);
    if (changed && InspectorFieldsDetail::RevertIfNonFinite(value, previous)) {
        return false;
    }
    return changed;
}

// 範囲なしドラッグ欄。
inline bool DragFloatField(const char* label, float* value, float speed) {
    const float previous = *value;
    const bool changed = ImGui::DragFloat(label, value, speed, 0.0f, 0.0f,
                                          kInspectorFloatFormat);
    if (changed && InspectorFieldsDetail::RevertIfNonFinite(value, previous)) {
        return false;
    }
    return changed;
}

inline bool DragFloat2Field(const char* label, float* values, float speed, float minValue,
                            float maxValue) {
    const float previous[2] = {values[0], values[1]};
    const bool changed = ImGui::DragFloat2(label, values, speed, minValue, maxValue,
                                           kInspectorFloatFormat);
    if (!changed) {
        return false;
    }
    bool anyChanged = false;
    for (int i = 0; i < 2; ++i) {
        InspectorFieldsDetail::RevertIfNonFinite(&values[i], previous[i]);
        anyChanged = anyChanged || values[i] != previous[i];
    }
    return anyChanged;
}

inline bool DragFloat3Field(const char* label, float* values, float speed, float minValue,
                            float maxValue) {
    const float previous[3] = {values[0], values[1], values[2]};
    const bool changed = ImGui::DragFloat3(label, values, speed, minValue, maxValue,
                                           kInspectorFloatFormat);
    if (!changed) {
        return false;
    }
    bool anyChanged = false;
    for (int i = 0; i < 3; ++i) {
        InspectorFieldsDetail::RevertIfNonFinite(&values[i], previous[i]);
        anyChanged = anyChanged || values[i] != previous[i];
    }
    return anyChanged;
}

inline bool DragFloat3Field(const char* label, float* values, float speed) {
    return DragFloat3Field(label, values, speed, 0.0f, 0.0f);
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
    const float previous = *value;
    const bool changed = ImGui::SliderFloat(label, value, minValue, maxValue,
                                            kInspectorFloatFormat);
    if (changed && InspectorFieldsDetail::RevertIfNonFinite(value, previous)) {
        return false;
    }
    return changed;
}

// 書式付きスライダー欄（時間倍率など、Inspector外の数値欄でも使う）。
inline bool SliderFloatField(const char* label, float* value, float minValue, float maxValue,
                             const char* format) {
    const float previous = *value;
    const bool changed = ImGui::SliderFloat(label, value, minValue, maxValue, format);
    if (changed && InspectorFieldsDetail::RevertIfNonFinite(value, previous)) {
        return false;
    }
    return changed;
}

// 書式付きドラッグ欄（スナップ設定など、Inspector外の数値欄でも使う）。
inline bool DragFloatFieldFormatted(const char* label, float* value, float speed,
                                    float minValue, float maxValue, const char* format) {
    const float previous = *value;
    const bool changed = ImGui::DragFloat(label, value, speed, minValue, maxValue, format);
    if (changed && InspectorFieldsDetail::RevertIfNonFinite(value, previous)) {
        return false;
    }
    return changed;
}

// カラー欄。ピッカーの数値入力も直接入力と同じ経路で非有限値を通すため、
// 成分ごとに直前の有限値へ戻す。
inline bool ColorEdit3Field(const char* label, float* color) {
    const float previous[3] = {color[0], color[1], color[2]};
    const bool changed = ImGui::ColorEdit3(label, color);
    if (!changed) {
        return false;
    }
    bool anyChanged = false;
    for (int i = 0; i < 3; ++i) {
        InspectorFieldsDetail::RevertIfNonFinite(&color[i], previous[i]);
        anyChanged = anyChanged || color[i] != previous[i];
    }
    return anyChanged;
}

inline bool ColorEdit4Field(const char* label, float* color) {
    const float previous[4] = {color[0], color[1], color[2], color[3]};
    const bool changed = ImGui::ColorEdit4(label, color);
    if (!changed) {
        return false;
    }
    bool anyChanged = false;
    for (int i = 0; i < 4; ++i) {
        InspectorFieldsDetail::RevertIfNonFinite(&color[i], previous[i]);
        anyChanged = anyChanged || color[i] != previous[i];
    }
    return anyChanged;
}

// 成分ごとに「複数選択で値が異なる」表示ができる3成分ドラッグ欄。
// mixed[i] が真の成分は値の代わりに "-" を表示する（ImGuiのMixedValue）。
// 編集自体は通常どおり効くため、呼び出し側で変化分をデルタ適用できる。
inline bool DragFloat3MixedField(const char* label, float values[3],
                                 const std::array<bool, 3>& mixed, float speed,
                                 float minValue, float maxValue) {
    const float previous[3] = {values[0], values[1], values[2]};
    // 欄全体（3成分＋ラベル）を1つの項目として扱い、ツールチップや
    // アクティブ判定が欄のどこへのホバーでも効くようにする
    // （ImGui標準の DragFloat3 と同じグループ方式）。
    ImGui::BeginGroup();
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
    ImGui::EndGroup();
    if (!changed) {
        return false;
    }
    bool anyChanged = false;
    for (int i = 0; i < 3; ++i) {
        InspectorFieldsDetail::RevertIfNonFinite(&values[i], previous[i]);
        anyChanged = anyChanged || values[i] != previous[i];
    }
    return anyChanged;
}

} // namespace MuDX::Editor
