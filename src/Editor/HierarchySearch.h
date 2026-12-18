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

// 検索結果を計算する。一致したエンティティとその祖先を表示対象にし、
// 祖先は強制展開の対象にする。
//
// 祖先の集合は「自分以外の一致エンティティを子孫に持つエンティティ」と
// 等しいため、一致ごとに祖先を辿るのではなく、子孫側から一致数を集計して
// 一度に求める（一致ごとに辿ると深い階層で二乗時間になる）。
// 循環した親子関係では循環全体を1つの単位として集計し、循環内の一致が
// 自分だけの場合は自分を展開対象にしない（従来の祖先辿りと同じ結果）。
inline HierarchyFilterResult ComputeHierarchyFilter(
    const std::vector<HierarchyEntityInfo>& entities,
    const HierarchySearchConditions& conditions) {
    HierarchyFilterResult result;
    if (!conditions.IsFiltering()) {
        return result; // 絞り込みなし（全表示）
    }
    result.filtering = true;

    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    parentById.reserve(entities.size());
    for (const HierarchyEntityInfo& entity : entities) {
        parentById[entity.id] = entity.parentId;
    }
    const auto parentOf = [&parentById](std::uint32_t id) -> std::uint32_t {
        const auto it = parentById.find(id);
        if (it == parentById.end() || it->second == 0 ||
            parentById.find(it->second) == parentById.end()) {
            return 0; // 親なし・親欠落は辿りの終端
        }
        return it->second;
    };

    std::unordered_set<std::uint32_t> matchIds;
    for (const HierarchyEntityInfo& entity : entities) {
        // 親が存在しないエンティティは表示上ルートとして扱うため、
        // ルート条件でもルートとして判定する。
        const bool isRoot = entity.parentId == 0 ||
                            parentById.find(entity.parentId) == parentById.end();
        if (HierarchyEntityMatches(entity, conditions, isRoot)) {
            ++result.matchCount;
            matchIds.insert(entity.id);
            result.visibleIds.insert(entity.id);
        }
    }
    if (matchIds.empty()) {
        return result;
    }

    // 子一覧（親子関係の逆向き）。
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenById;
    childrenById.reserve(parentById.size());
    for (const auto& [id, parentId] : parentById) {
        if (parentId != 0 && parentById.find(parentId) != parentById.end()) {
            childrenById[parentId].push_back(id);
        }
    }

    // 循環の検出（親を辿る経路上の再訪で判定する）。循環IDは0以上、非循環は-1。
    std::unordered_map<std::uint32_t, int> cycleIdById;
    cycleIdById.reserve(parentById.size());
    {
        std::unordered_map<std::uint32_t, int> state; // 0:未訪問 1:経路上 2:完了
        state.reserve(parentById.size());
        int nextCycleId = 0;
        std::vector<std::uint32_t> path;
        std::unordered_map<std::uint32_t, std::size_t> pathIndex;
        for (const auto& [startId, startParent] : parentById) {
            (void)startParent;
            if (state[startId] != 0) {
                continue;
            }
            path.clear();
            pathIndex.clear();
            std::uint32_t current = startId;
            while (current != 0 && state[current] == 0) {
                state[current] = 1;
                pathIndex[current] = path.size();
                path.push_back(current);
                current = parentOf(current);
            }
            if (current != 0 && state[current] == 1) {
                const auto it = pathIndex.find(current);
                if (it != pathIndex.end()) {
                    for (std::size_t i = it->second; i < path.size(); ++i) {
                        cycleIdById[path[i]] = nextCycleId;
                    }
                    ++nextCycleId;
                }
            }
            for (std::uint32_t id : path) {
                state[id] = 2;
            }
        }
    }
    const auto cycleIdOf = [&cycleIdById](std::uint32_t id) {
        const auto it = cycleIdById.find(id);
        return it == cycleIdById.end() ? -1 : it->second;
    };

    // 子孫側の一致数を集計する。循環内の辺は集計順序から外し、
    // 循環は後でまとめて扱う（循環へ流れ込む木の分だけ先に数える）。
    std::unordered_map<std::uint32_t, std::size_t> subtreeMatchCount;
    subtreeMatchCount.reserve(parentById.size());
    std::unordered_map<std::uint32_t, std::size_t> remainingChildren;
    remainingChildren.reserve(parentById.size());
    std::vector<std::uint32_t> ready;
    for (const auto& [id, parentId] : parentById) {
        (void)parentId;
        subtreeMatchCount[id] = matchIds.find(id) != matchIds.end() ? 1 : 0;
        std::size_t effectiveChildren = 0;
        const auto childrenIt = childrenById.find(id);
        if (childrenIt != childrenById.end()) {
            for (std::uint32_t childId : childrenIt->second) {
                const bool cycleEdge =
                    cycleIdOf(id) >= 0 && cycleIdOf(childId) == cycleIdOf(id);
                if (!cycleEdge) {
                    ++effectiveChildren;
                }
            }
        }
        remainingChildren[id] = effectiveChildren;
        if (effectiveChildren == 0) {
            ready.push_back(id);
        }
    }
    while (!ready.empty()) {
        const std::uint32_t id = ready.back();
        ready.pop_back();
        const std::uint32_t parentId = parentOf(id);
        if (parentId == 0) {
            continue;
        }
        const bool cycleEdge = cycleIdOf(id) >= 0 && cycleIdOf(parentId) == cycleIdOf(id);
        if (cycleEdge) {
            continue; // 循環内の集計は後段でまとめる
        }
        subtreeMatchCount[parentId] += subtreeMatchCount[id];
        if (--remainingChildren[parentId] == 0) {
            ready.push_back(parentId);
        }
    }

    // 循環ごとの一致数（循環自体＋流れ込む木）。
    std::unordered_map<int, std::size_t> cycleMatchCount;
    for (const auto& [id, cycleId] : cycleIdById) {
        cycleMatchCount[cycleId] += subtreeMatchCount[id];
    }

    for (const auto& [id, parentId] : parentById) {
        (void)parentId;
        const bool isMatch = matchIds.find(id) != matchIds.end();
        const int cycleId = cycleIdOf(id);
        const std::size_t total = cycleId >= 0 ? cycleMatchCount[cycleId]
                                               : subtreeMatchCount[id];
        // 自分以外の一致を子孫に持てば祖先として表示・展開する。
        if (total > (isMatch ? 1u : 0u)) {
            result.visibleIds.insert(id);
            result.expandIds.insert(id);
        }
    }
    return result;
}

// Hierarchy描画でルートとして描くエンティティIDの一覧（入力順）。
// 通常のルート（親なし）に加え、親が存在しないエンティティと、
// 循環した親子関係でどのルートからも辿り着けない表示対象も含める。
// これらを含めないと、条件に一致しても画面に出ないエンティティが生まれる。
// 循環側は代表1件だけをルートにし、残りはその子孫として描かれる
// （描画側の循環ガードと組み合わせて無限再帰を防ぐ）。
inline std::vector<std::uint32_t> ComputeHierarchyDrawRoots(
    const std::vector<HierarchyEntityInfo>& entities, const HierarchyFilterResult& filter) {
    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    parentById.reserve(entities.size());
    for (const HierarchyEntityInfo& entity : entities) {
        parentById[entity.id] = entity.parentId;
    }
    const auto isDrawRoot = [&parentById](const HierarchyEntityInfo& entity) {
        return entity.parentId == 0 ||
               parentById.find(entity.parentId) == parentById.end();
    };

    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenById;
    childrenById.reserve(entities.size());
    for (const HierarchyEntityInfo& entity : entities) {
        if (entity.parentId != 0) {
            childrenById[entity.parentId].push_back(entity.id);
        }
    }

    std::vector<std::uint32_t> roots;
    std::unordered_set<std::uint32_t> reached;
    reached.reserve(entities.size());
    // ルート候補から表示対象の子孫を辿り、到達済みを記録する。
    const auto markReached = [&childrenById, &filter, &reached](std::uint32_t rootId) {
        std::vector<std::uint32_t> stack{rootId};
        while (!stack.empty()) {
            const std::uint32_t id = stack.back();
            stack.pop_back();
            if (!filter.IsVisible(id) || !reached.insert(id).second) {
                continue;
            }
            const auto it = childrenById.find(id);
            if (it != childrenById.end()) {
                for (std::uint32_t childId : it->second) {
                    stack.push_back(childId);
                }
            }
        }
    };
    for (const HierarchyEntityInfo& entity : entities) {
        if (isDrawRoot(entity) && filter.IsVisible(entity.id)) {
            roots.push_back(entity.id);
            markReached(entity.id);
        }
    }
    // どのルートからも辿り着けない表示対象（循環した親子関係）は、
    // 代表をルートにして描く。描画側は辿り中のIDで循環を打ち切る。
    for (const HierarchyEntityInfo& entity : entities) {
        if (filter.IsVisible(entity.id) &&
            reached.find(entity.id) == reached.end()) {
            roots.push_back(entity.id);
            markReached(entity.id);
        }
    }
    return roots;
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
