#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>

#include "EditorTooltips.h"
#include "InspectorFields.h"
#include "imgui.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// 画面固定UI要素のInspector欄。ファイル選択ダイアログ等のエディタ依存処理は
// コールバックで受け取り、欄の描画と値の反映だけをここで行う
// （実ImGuiハーネスでそのまま検証できるようにするため）。
struct UiInspectorCallbacks {
    // テクスチャ選択。選んだ相対パス（未選択・失敗時は空文字列）を返す。
    std::function<std::string()> pickTexture;
    // フォント選択。選んだ相対パス（未選択・失敗時は空文字列）を返す。
    std::function<std::string()> pickFont;
    // ドロップされたパスがテクスチャ/フォントとして使えるか。
    std::function<bool(const std::string&)> isTexturePath;
    std::function<bool(const std::string&)> isFontPath;
};

namespace ui_inspector_detail {

// UTF-8文字列をバッファへ切り詰めてコピーする（文字の途中で切らない）。
inline void CopyUtf8Truncated(char* destination, std::size_t destinationSize,
                              const std::string& source) {
    if (destinationSize == 0) {
        return;
    }
    std::size_t length = std::min(source.size(), destinationSize - 1);
    // 末尾がUTF-8の継続バイトの途中なら、文字の先頭まで戻す。
    while (length > 0 && length < source.size() &&
           (static_cast<unsigned char>(source[length]) & 0xC0) == 0x80) {
        --length;
    }
    std::memcpy(destination, source.data(), length);
    destination[length] = '\0';
}

// アセット選択ボタン＋ドラッグ&ドロップ受け付け＋クリアボタンを描く。
// path が変わったら true を返す。
inline bool DrawAssetPathField(const char* label, std::string& path,
                               const std::function<std::string()>& pick,
                               const std::function<bool(const std::string&)>& isValidPath,
                               const char* emptyLabel, const char* tooltip) {
    bool changed = false;
    const std::string buttonLabel = path.empty() ? emptyLabel : path;
    if (ImGui::Button(buttonLabel.c_str())) {
        if (pick) {
            const std::string picked = pick();
            if (!picked.empty()) {
                path = picked;
                changed = true;
            }
        }
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("MUDX_ASSET")) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      static_cast<std::size_t>(payload->DataSize - 1));
            if (!isValidPath || isValidPath(dropped)) {
                path = dropped;
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ItemTip(tooltip);
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    ItemTip(tooltip); // ラベル側ホバーでも説明を出す
    if (!path.empty()) {
        ImGui::SameLine();
        ImGui::PushID(label);
        if (ImGui::Button("Clear")) {
            path.clear();
            changed = true;
        }
        ItemTip(kTipAssetPathClear);
        ImGui::PopID();
    }
    return changed;
}

} // namespace ui_inspector_detail

// UI要素の編集欄を描く。scene はデザイン解像度（シーン全体の設定）の編集に使う。
inline void DrawUiElementInspectorFields(Engine::UiElementComponent& ui, Engine::Scene& scene,
                                         const UiInspectorCallbacks& callbacks) {
    const char* kinds[] = {"Image", "Text", "Button"};
    int kindIndex = static_cast<int>(ui.kind);
    if (ImGui::Combo("Kind", &kindIndex, kinds, 3)) {
        ui.kind = static_cast<Engine::UiElementKind>(kindIndex);
    }
    ItemTip(kTipUiKind);
    const char* anchors[] = {"Top Left",    "Top Center",    "Top Right",
                             "Middle Left", "Center",        "Middle Right",
                             "Bottom Left", "Bottom Center", "Bottom Right"};
    int anchorIndex = static_cast<int>(ui.anchor);
    if (ImGui::Combo("Anchor", &anchorIndex, anchors, 9)) {
        ui.anchor = static_cast<Engine::UiAnchor>(anchorIndex);
    }
    ItemTip(kTipUiAnchor);
    DragFloat2Field("Offset", &ui.offset.x, 1.0f, -10000.0f, 10000.0f);
    NumericItemTip(kTipUiOffset);
    DragFloat2Field("Size", &ui.size.x, 1.0f, 0.0f, 10000.0f);
    NumericItemTip(kTipUiSize);
    DragIntField("Sorting Order", &ui.sortingOrder, 1.0f, -100, 100);
    NumericItemTip(kTipSortingOrder);
    ImGui::Checkbox("Visible", &ui.visible);
    ItemTip(kTipUiVisible);

    if (ui.kind != Engine::UiElementKind::Text) {
        ui_inspector_detail::DrawAssetPathField("Texture", ui.texturePath, callbacks.pickTexture,
                                               callbacks.isTexturePath,
                                               "(Drop texture / Click to select)",
                                               kTipUiTexture);
        ColorEdit4Field(ui.kind == Engine::UiElementKind::Button ? "Normal Color" : "Color",
                        &ui.color.r);
        ItemTip(ui.kind == Engine::UiElementKind::Button ? kTipUiNormalColor
                                                         : kTipUiColor);
    }
    if (ui.kind == Engine::UiElementKind::Button) {
        ColorEdit4Field("Hover Color", &ui.hoverColor.r);
        ItemTip(kTipUiHoverColor);
        ColorEdit4Field("Pressed Color", &ui.pressedColor.r);
        ItemTip(kTipUiPressedColor);
        ImGui::Checkbox("Interactable", &ui.interactable);
        ItemTip(kTipUiInteractable);
    }
    if (ui.kind != Engine::UiElementKind::Image) {
        char textBuffer[512];
        ui_inspector_detail::CopyUtf8Truncated(textBuffer, sizeof(textBuffer), ui.text);
        if (ImGui::InputTextMultiline(ui.kind == Engine::UiElementKind::Button ? "Label" : "Text",
                                      textBuffer, sizeof(textBuffer), ImVec2(-1.0f, 60.0f))) {
            ui.text = textBuffer;
        }
        ItemTip(ui.kind == Engine::UiElementKind::Button ? kTipUiLabel : kTipUiText);
        ui_inspector_detail::DrawAssetPathField("Font", ui.fontPath, callbacks.pickFont,
                                               callbacks.isFontPath,
                                               "(Default font / Click to select)",
                                               kTipUiFont);
        DragFloatField("Font Size", &ui.fontSize, 0.5f, 1.0f, 1000.0f);
        NumericItemTip(kTipUiFontSize);
        ColorEdit4Field("Text Color", &ui.textColor.r);
        ItemTip(kTipUiTextColor);
        const char* alignments[] = {"Left", "Center", "Right"};
        int alignmentIndex = static_cast<int>(ui.alignment);
        if (ImGui::Combo("Alignment", &alignmentIndex, alignments, 3)) {
            ui.alignment = static_cast<Engine::TextAlignment>(alignmentIndex);
        }
        ItemTip(kTipUiAlignment);
    }

    ImGui::Separator();
    ImGui::TextDisabled("Reference Resolution (scene-wide)");
    float reference[2] = {scene.uiReferenceWidth, scene.uiReferenceHeight};
    if (DragFloat2Field("Reference Size", reference, 1.0f, 16.0f, 16384.0f)) {
        scene.uiReferenceWidth = std::clamp(reference[0], 16.0f, 16384.0f);
        scene.uiReferenceHeight = std::clamp(reference[1], 16.0f, 16384.0f);
    }
    NumericItemTip(kTipUiReferenceSize);
    ImGui::TextDisabled("Offset / Size / Font Size are in reference pixels.");
}

} // namespace MuDX::Editor
