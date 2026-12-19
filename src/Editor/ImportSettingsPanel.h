#pragma once

#include <string>

#include "../Engine/AssetImport.h"
#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "imgui.h"

namespace MuDX::Editor {

// Projectパネルで選択したアセットのインポート設定欄（Inspector表示用）。
// 設定の作業コピーを編集し、適用ボタンで meta ファイルへ保存して
// 再インポートする（保存と再インポートは呼び出し側が行う）。

struct ImportSettingsPanelState {
    std::string assetPath; // 表示中のアセット（相対パス）
    Engine::TextureImportSettings texture;
    Engine::ModelImportSettings model;
    bool loaded = false; // assetPath の設定を読み込み済みか
    bool dirty = false;  // 作業コピーが保存済み設定と違うか
};

namespace import_settings_detail {

inline const char* CompressionLabel(Engine::TextureCompression compression) {
    switch (compression) {
    case Engine::TextureCompression::Auto: return "Auto";
    case Engine::TextureCompression::None: return "None";
    case Engine::TextureCompression::Bc7: return "BC7";
    case Engine::TextureCompression::Bc3: return "BC3";
    case Engine::TextureCompression::Bc1: return "BC1";
    case Engine::TextureCompression::Bc5: return "BC5 (Normal)";
    case Engine::TextureCompression::Bc4: return "BC4 (Single Channel)";
    }
    return "Auto";
}

} // namespace import_settings_detail

// テクスチャのインポート設定欄を描く。作業コピーが変わったら true。
inline bool DrawTextureImportSettingsFields(Engine::TextureImportSettings& settings,
                                            bool disabled) {
    bool changed = false;
    ImGui::BeginDisabled(disabled);

    // 圧縮方式。
    {
        const Engine::TextureCompression choices[] = {
            Engine::TextureCompression::Auto, Engine::TextureCompression::None,
            Engine::TextureCompression::Bc7,  Engine::TextureCompression::Bc3,
            Engine::TextureCompression::Bc1,  Engine::TextureCompression::Bc5,
            Engine::TextureCompression::Bc4,
        };
        int current = 0;
        for (int i = 0; i < 7; ++i) {
            if (choices[i] == settings.compression) {
                current = i;
                break;
            }
        }
        const char* labels[7];
        for (int i = 0; i < 7; ++i) {
            labels[i] = import_settings_detail::CompressionLabel(choices[i]);
        }
        if (ImGui::Combo("Compression", &current, labels, 7)) {
            settings.compression = choices[current];
            changed = true;
        }
        ItemTipWithReason(disabled, kTipImportCompression, kTipImportPlayReason);
    }

    // 最大サイズ（0は無制限）。
    {
        int maxSize = static_cast<int>(settings.maxSize);
        if (DragIntField("Max Size", &maxSize, 1.0f, 0, 16384)) {
            settings.maxSize = static_cast<std::uint32_t>(std::max(maxSize, 0));
            changed = true;
        }
        ItemTipWithReason(disabled, kTipImportMaxSize, kTipImportPlayReason);
    }

    // sRGB指定（未指定は用途の既定）。
    {
        const char* labels[] = {"Auto (by usage)", "sRGB", "Linear"};
        int current = settings.srgbSpecified ? (settings.srgb ? 1 : 2) : 0;
        if (ImGui::Combo("Color Space", &current, labels, 3)) {
            settings.srgbSpecified = current != 0;
            settings.srgb = current == 1;
            changed = true;
        }
        ItemTipWithReason(disabled, kTipImportColorSpace, kTipImportPlayReason);
    }

    // ミップ生成（未指定は圧縮有効時のみ生成）。
    {
        const char* labels[] = {"Auto", "Generate", "None"};
        int current = settings.generateMipsSpecified ? (settings.generateMips ? 1 : 2) : 0;
        if (ImGui::Combo("Mip Maps", &current, labels, 3)) {
            settings.generateMipsSpecified = current != 0;
            settings.generateMips = current == 1;
            changed = true;
        }
        ItemTipWithReason(disabled, kTipImportMipMaps, kTipImportPlayReason);
    }

    ImGui::EndDisabled();
    return changed;
}

// モデルのインポート設定欄を描く。作業コピーが変わったら true。
inline bool DrawModelImportSettingsFields(Engine::ModelImportSettings& settings,
                                          bool disabled) {
    bool changed = false;
    ImGui::BeginDisabled(disabled);

    if (ImGui::Checkbox("Generate LODs", &settings.lodEnabled)) {
        changed = true;
    }
    ItemTipWithReason(disabled, kTipImportLodEnabled, kTipImportPlayReason);

    ImGui::BeginDisabled(!settings.lodEnabled);
    if (DragIntField("LOD Levels", &settings.lodLevels, 0.1f, 0, 2)) {
        settings.lodLevels = std::clamp(settings.lodLevels, 0, 2);
        changed = true;
    }
    ItemTipWithReason(disabled || !settings.lodEnabled, kTipImportLodLevels,
                      disabled ? kTipImportPlayReason : kTipImportLodDisabledReason);
    if (SliderFloatField("LOD1 Ratio", &settings.lod1Ratio, 0.05f, 0.95f)) {
        changed = true;
    }
    ItemTipWithReason(disabled || !settings.lodEnabled, kTipImportLodRatio,
                      disabled ? kTipImportPlayReason : kTipImportLodDisabledReason);
    if (SliderFloatField("LOD2 Ratio", &settings.lod2Ratio, 0.02f, 0.9f)) {
        changed = true;
    }
    ItemTipWithReason(disabled || !settings.lodEnabled, kTipImportLodRatio,
                      disabled ? kTipImportPlayReason : kTipImportLodDisabledReason);
    ImGui::EndDisabled();

    ImGui::EndDisabled();
    return changed;
}

} // namespace MuDX::Editor
