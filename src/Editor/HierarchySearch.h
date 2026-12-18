#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "imgui.h"

namespace MuDX::Editor {

// Hierarchy検索のコンポーネント条件。エンティティが持つコンポーネントを
// ビットマスクで表し、条件側のマスクの全ビットを持つものだけを一致とする
// （複数指定はAND）。Transformは全エンティティが持つため条件に含めない。
enum class HierarchyComponent : std::uint32_t {
    MeshRenderer = 1u << 0,
    SpriteRenderer = 1u << 1,
    TextRenderer = 1u << 2,
    Light = 1u << 3,
    Camera = 1u << 4,
    Rotator = 1u << 5,
    Collider = 1u << 6,
    Rigidbody = 1u << 7,
    Script = 1u << 8,
    AudioSource = 1u << 9,
    ParticleEmitter = 1u << 10,
    Animator = 1u << 11,
    UiElement = 1u << 12,
};

inline std::uint32_t HierarchyComponentBit(HierarchyComponent component) {
    return static_cast<std::uint32_t>(component);
}

// 条件UIに並べるコンポーネント一覧（Inspectorの欄の順序に合わせる）。
struct HierarchyComponentOption {
    HierarchyComponent component;
    const char* label;
};

inline const std::vector<HierarchyComponentOption>& HierarchyComponentOptions() {
    static const std::vector<HierarchyComponentOption> options = {
        {HierarchyComponent::MeshRenderer, "Mesh Renderer"},
        {HierarchyComponent::SpriteRenderer, "Sprite Renderer"},
        {HierarchyComponent::TextRenderer, "Text Renderer"},
        {HierarchyComponent::AudioSource, "Audio Source"},
        {HierarchyComponent::ParticleEmitter, "Particle Emitter"},
        {HierarchyComponent::Animator, "Animator"},
        {HierarchyComponent::Light, "Light"},
        {HierarchyComponent::Camera, "Camera"},
        {HierarchyComponent::Rotator, "Rotator"},
        {HierarchyComponent::Collider, "Collider"},
        {HierarchyComponent::Rigidbody, "Rigidbody"},
        {HierarchyComponent::Script, "Script"},
        {HierarchyComponent::UiElement, "UI Element"},
    };
    return options;
}

// コンポーネント条件の数（マスクの立っているビット数）。
inline std::size_t CountHierarchyComponentConditions(std::uint32_t componentMask) {
    std::size_t count = 0;
    while (componentMask != 0) {
        componentMask &= componentMask - 1;
        ++count;
    }
    return count;
}

// 名前以外の絞り込み条件（コンポーネント条件と追加条件）。
// 状態はエディタのセッション内だけに保持し、保存はしない。
struct HierarchyFilterState {
    std::uint32_t componentMask = 0; // 必須コンポーネント（全て持つものだけ一致）
    bool prefabOnly = false;         // プレハブインスタンスに属するものだけ
    bool rootOnly = false;           // ルート（親なし）だけ

    bool HasAny() const { return componentMask != 0 || prefabOnly || rootOnly; }
    // 有効な条件の数（Filtersボタンの件数表示用）。
    std::size_t ActiveCount() const {
        return CountHierarchyComponentConditions(componentMask) +
               (prefabOnly ? 1u : 0u) + (rootOnly ? 1u : 0u);
    }
    void Clear() {
        componentMask = 0;
        prefabOnly = false;
        rootOnly = false;
    }
};

// Hierarchy検索の条件一式（名前検索と条件は併用でき、両方を満たすものだけ一致）。
struct HierarchySearchConditions {
    std::string nameQuery;
    HierarchyFilterState filters;

    bool IsFiltering() const { return !nameQuery.empty() || filters.HasAny(); }
};

// Hierarchy検索で使うエンティティの最小情報（描画から切り出した判定用）。
struct HierarchyEntityInfo {
    std::uint32_t id = 0;
    std::uint32_t parentId = 0;
    std::string name;
    std::uint32_t componentMask = 0; // 持っているコンポーネント（HierarchyComponentのビット）
    bool isPrefabInstance = false;   // プレハブインスタンスに属するか（ルート・内部とも）
};

// Hierarchy検索の結果。絞り込み中は、一致したエンティティとその祖先だけを表示する。
struct HierarchyFilterResult {
    bool filtering = false;              // 条件が有効か（名前・コンポーネント等）
    std::size_t matchCount = 0;          // 条件に一致したエンティティ数
    std::unordered_set<std::uint32_t> visibleIds; // 表示するエンティティ（絞り込み中のみ有効）
    std::unordered_set<std::uint32_t> expandIds;  // 強制展開する祖先（絞り込み中のみ有効）

    bool IsVisible(std::uint32_t id) const {
        return !filtering || visibleIds.find(id) != visibleIds.end();
    }
    bool ShouldExpand(std::uint32_t id) const {
        return filtering && expandIds.find(id) != expandIds.end();
    }
};

inline std::string HierarchyToLowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

// 名前が検索文字列に部分一致するか（大文字小文字を区別しない。空の検索は常に一致）。
inline bool HierarchyNameMatches(const std::string& name, const std::string& query) {
    if (query.empty()) {
        return true;
    }
    return HierarchyToLowerAscii(name).find(HierarchyToLowerAscii(query)) !=
           std::string::npos;
}

// エンティティが検索条件に一致するか。コンポーネント条件は全て持つ場合だけ一致し、
// 名前検索と併用した場合は両方を満たす必要がある。
// isRoot は親が存在しない（親IDが壊れている）場合もルートとして扱うための判定で、
// 呼び出し側が親子関係から決める。
inline bool HierarchyEntityMatches(const HierarchyEntityInfo& entity,
                                   const HierarchySearchConditions& conditions, bool isRoot) {
    if (!HierarchyNameMatches(entity.name, conditions.nameQuery)) {
        return false;
    }
    if ((entity.componentMask & conditions.filters.componentMask) !=
        conditions.filters.componentMask) {
        return false;
    }
    if (conditions.filters.prefabOnly && !entity.isPrefabInstance) {
        return false;
    }
    if (conditions.filters.rootOnly && !isRoot) {
        return false;
    }
    return true;
}

inline bool HierarchyEntityMatches(const HierarchyEntityInfo& entity,
                                   const HierarchySearchConditions& conditions) {
    return HierarchyEntityMatches(entity, conditions, entity.parentId == 0);
}

// 検索結果を計算する。一致したエンティティの祖先は表示対象に加え、強制展開の対象にする。
// 循環した親子関係でも、辿ったIDを覚えて止まる。
inline HierarchyFilterResult ComputeHierarchyFilter(
    const std::vector<HierarchyEntityInfo>& entities,
    const HierarchySearchConditions& conditions) {
    HierarchyFilterResult result;
    if (!conditions.IsFiltering()) {
        return result; // 絞り込みなし（全表示）
    }
    result.filtering = true;

    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    for (const HierarchyEntityInfo& entity : entities) {
        parentById[entity.id] = entity.parentId;
    }

    for (const HierarchyEntityInfo& entity : entities) {
        // 親が存在しないエンティティは表示上ルートとして扱うため、
        // ルート条件でもルートとして判定する。
        const bool isRoot = entity.parentId == 0 ||
                            parentById.find(entity.parentId) == parentById.end();
        if (!HierarchyEntityMatches(entity, conditions, isRoot)) {
            continue;
        }
        ++result.matchCount;
        result.visibleIds.insert(entity.id);

        // 祖先を辿って表示と展開の対象にする（循環対策に辿ったIDを記録する）。
        // 存在しない親IDは対象にしない（親が壊れたエンティティはルートとして表示される）。
        std::unordered_set<std::uint32_t> visited;
        visited.insert(entity.id);
        std::uint32_t current = entity.parentId;
        while (current != 0 && visited.find(current) == visited.end()) {
            const auto it = parentById.find(current);
            if (it == parentById.end()) {
                break;
            }
            visited.insert(current);
            result.visibleIds.insert(current);
            result.expandIds.insert(current);
            current = it->second;
        }
    }
    return result;
}

// 名前検索だけの従来の呼び出し（条件なしとして計算する）。
inline HierarchyFilterResult ComputeHierarchyFilter(
    const std::vector<HierarchyEntityInfo>& entities, const std::string& query) {
    HierarchySearchConditions conditions;
    conditions.nameQuery = query;
    return ComputeHierarchyFilter(entities, conditions);
}

// 検索UIの各部品の矩形（テストのマウスシミュレーション用）。
struct HierarchyFilterLayout {
    struct ItemRect {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        int index = -1;
    };
    ItemRect filterButton;
    ItemRect clearButton;
    std::vector<ItemRect> componentItems; // HierarchyComponentOptions と同じ並び
    ItemRect prefabOnlyItem;
    ItemRect rootOnlyItem;
    ItemRect clearFiltersItem;
};

inline void RecordHierarchyFilterRect(HierarchyFilterLayout* layout,
                                      HierarchyFilterLayout::ItemRect& slot, int index) {
    if (!layout) {
        return;
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    slot = HierarchyFilterLayout::ItemRect{min.x, min.y, max.x, max.y, index};
}

// Hierarchyの検索欄と条件UIを描く。検索入力・Filtersボタン（条件ポップアップ）・
// Clearボタン（名前と条件の両方を消す1操作）の順に並べる。
// searchBuffer は検索文字列のバッファ（呼び出し側が保持する）。
inline void DrawHierarchySearchControls(char* searchBuffer, std::size_t searchBufferSize,
                                        HierarchyFilterState& filters,
                                        HierarchyFilterLayout* layout = nullptr) {
    if (layout) {
        layout->filterButton = HierarchyFilterLayout::ItemRect{};
        layout->clearButton = HierarchyFilterLayout::ItemRect{};
        layout->componentItems.assign(HierarchyComponentOptions().size(),
                                      HierarchyFilterLayout::ItemRect{});
        layout->prefabOnlyItem = HierarchyFilterLayout::ItemRect{};
        layout->rootOnlyItem = HierarchyFilterLayout::ItemRect{};
        layout->clearFiltersItem = HierarchyFilterLayout::ItemRect{};
    }

    const bool hasSearchText = searchBuffer[0] != '\0';
    const bool showClear = hasSearchText || filters.HasAny();
    const std::size_t activeCount = filters.ActiveCount();
    char filterLabel[32];
    if (activeCount > 0) {
        std::snprintf(filterLabel, sizeof(filterLabel), "Filters (%zu)", activeCount);
    } else {
        std::snprintf(filterLabel, sizeof(filterLabel), "Filters");
    }
    // 件数表示でラベルが長くなっても切れないよう、ボタン幅は文字幅から決める。
    const float filterButtonWidth =
        std::max(76.0f, ImGui::CalcTextSize(filterLabel).x +
                            ImGui::GetStyle().FramePadding.x * 2.0f);
    const float clearButtonWidth = 52.0f;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    float reservedWidth = filterButtonWidth + spacing;
    if (showClear) {
        reservedWidth += clearButtonWidth + spacing;
    }
    ImGui::SetNextItemWidth(
        std::max(40.0f, ImGui::GetContentRegionAvail().x - reservedWidth));
    ImGui::InputTextWithHint("##HierarchySearch", "Search entities...", searchBuffer,
                             searchBufferSize);
    ImGui::SameLine();
    if (ImGui::Button(filterLabel, ImVec2(filterButtonWidth, 0.0f))) {
        ImGui::OpenPopup("HierarchyFilters");
    }
    if (layout) {
        RecordHierarchyFilterRect(layout, layout->filterButton, -1);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Filter by components and other conditions.\n"
                          "Selected components must all be present (AND).");
    }
    if (showClear) {
        ImGui::SameLine();
        if (ImGui::Button("Clear", ImVec2(clearButtonWidth, 0.0f))) {
            searchBuffer[0] = '\0';
            filters.Clear();
        }
        if (layout) {
            RecordHierarchyFilterRect(layout, layout->clearButton, -1);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Clear the search text and all filters.");
        }
    }

    if (ImGui::BeginPopup("HierarchyFilters")) {
        ImGui::TextDisabled("Components (all must match)");
        const std::vector<HierarchyComponentOption>& options = HierarchyComponentOptions();
        if (ImGui::BeginTable("##HierarchyFilterComponents", 2)) {
            for (std::size_t i = 0; i < options.size(); ++i) {
                ImGui::TableNextColumn();
                const std::uint32_t bit = HierarchyComponentBit(options[i].component);
                bool checked = (filters.componentMask & bit) != 0;
                if (ImGui::Checkbox(options[i].label, &checked)) {
                    if (checked) {
                        filters.componentMask |= bit;
                    } else {
                        filters.componentMask &= ~bit;
                    }
                }
                if (layout) {
                    RecordHierarchyFilterRect(layout, layout->componentItems[i],
                                              static_cast<int>(i));
                }
            }
            ImGui::EndTable();
        }
        ImGui::Separator();
        ImGui::Checkbox("Prefab instances only", &filters.prefabOnly);
        if (layout) {
            RecordHierarchyFilterRect(layout, layout->prefabOnlyItem, -1);
        }
        ImGui::Checkbox("Roots only", &filters.rootOnly);
        if (layout) {
            RecordHierarchyFilterRect(layout, layout->rootOnlyItem, -1);
        }
        ImGui::Separator();
        ImGui::BeginDisabled(!filters.HasAny());
        if (ImGui::Button("Clear Filters")) {
            filters.Clear();
        }
        if (layout) {
            RecordHierarchyFilterRect(layout, layout->clearFiltersItem, -1);
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
}

} // namespace MuDX::Editor
