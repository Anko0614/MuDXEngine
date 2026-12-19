#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "EditorTooltips.h"
#include "imgui.h"

namespace MuDX::Editor {

// パネルで使う固定文言（エディタフォントのグリフ範囲へ足すため定数化する）。
inline constexpr const char* kUndoHistoryPanelTexts[] = {
    "履歴をクリックするとその時点へ移動します。",
    "古い履歴は上限（100件）のため省略されています。",
    "まだ編集履歴がありません。",
    "開始状態",
    "現在",
};

// Undo履歴パネルの描画結果。clickedRow は移動先の行番号
// （0 = 開始状態、Undo件数 = 現在位置、それより後 = Redo側）。
// クリックが無ければ -1。
struct UndoHistoryPanelResult {
    int clickedRow = -1;
};

// Undo履歴の一覧を描く。
// undoLabels は古い順の操作ラベル、redoLabels は次に進む操作から順のラベル。
// 現在位置は undoLabels.size() の行になる。Redo側（未来）の行は薄く表示する。
// Play中は移動できないため行を無効化し、理由をツールチップで出す。
inline UndoHistoryPanelResult DrawUndoHistoryPanelContent(
    const std::vector<std::string>& undoLabels,
    const std::vector<std::string>& redoLabels, bool droppedOldest, bool playing,
    std::vector<ImVec2>* rowCenters = nullptr) {
    UndoHistoryPanelResult result;
    const std::size_t currentRow = undoLabels.size();
    const std::size_t totalRows = 1 + undoLabels.size() + redoLabels.size();

    ImGui::TextDisabled("%s", kUndoHistoryPanelTexts[0]);
    ItemTip(kTipUndoHistoryPanel);
    if (droppedOldest) {
        ImGui::TextDisabled("%s", kUndoHistoryPanelTexts[1]);
    }
    if (undoLabels.empty() && redoLabels.empty()) {
        ImGui::TextDisabled("%s", kUndoHistoryPanelTexts[2]);
        return result;
    }

    // 現在位置が変わったら、その行が見える位置へスクロールする。
    static std::size_t lastCurrentRow = static_cast<std::size_t>(-1);
    static std::size_t lastTotalRows = 0;
    const bool scrollToCurrent =
        lastCurrentRow != currentRow || lastTotalRows != totalRows;
    lastCurrentRow = currentRow;
    lastTotalRows = totalRows;

    ImGui::BeginChild("UndoHistoryList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    ImGui::BeginDisabled(playing);
    for (std::size_t row = 0; row < totalRows; ++row) {
        const bool isCurrent = row == currentRow;
        const bool isFuture = row > currentRow;
        std::string text;
        if (row == 0) {
            text = kUndoHistoryPanelTexts[3];
        } else if (row <= undoLabels.size()) {
            text = undoLabels[row - 1];
        } else {
            text = redoLabels[row - undoLabels.size() - 1];
        }
        if (isCurrent) {
            text += "  ← ";
            text += kUndoHistoryPanelTexts[4];
        }
        ImGui::PushID(static_cast<int>(row));
        if (isFuture) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        if (ImGui::Selectable(text.c_str(), isCurrent)) {
            if (!isCurrent) {
                result.clickedRow = static_cast<int>(row);
            }
        }
        if (rowCenters) {
            // テスト用: 行の中心座標を記録する（通常の描画では使わない）。
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            rowCenters->push_back({(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f});
        }
        if (isFuture) {
            ImGui::PopStyleColor();
        }
        if (isCurrent) {
            ItemTipWithReason(playing, kTipUndoHistoryCurrent, kTipUndoHistoryPlayReason);
            if (scrollToCurrent) {
                ImGui::SetScrollHereY(0.5f);
            }
        } else if (isFuture) {
            ItemTipWithReason(playing, kTipUndoHistoryFuture, kTipUndoHistoryPlayReason);
        } else {
            ItemTipWithReason(playing, kTipUndoHistoryPast, kTipUndoHistoryPlayReason);
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    return result;
}

} // namespace MuDX::Editor
