#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MuDX::Editor {

// Hierarchy検索で使うエンティティの最小情報（描画から切り出した判定用）。
struct HierarchyEntityInfo {
    std::uint32_t id = 0;
    std::uint32_t parentId = 0;
    std::string name;
};

// Hierarchy検索の結果。絞り込み中は、一致したエンティティとその祖先だけを表示する。
struct HierarchyFilterResult {
    bool filtering = false;              // 検索文字列が空でないか
    std::size_t matchCount = 0;          // 名前が一致したエンティティ数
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

// 検索結果を計算する。一致したエンティティの祖先は表示対象に加え、強制展開の対象にする。
// 循環した親子関係でも、辿ったIDを覚えて止まる。
inline HierarchyFilterResult ComputeHierarchyFilter(
    const std::vector<HierarchyEntityInfo>& entities, const std::string& query) {
    HierarchyFilterResult result;
    if (query.empty()) {
        return result; // 絞り込みなし（全表示）
    }
    result.filtering = true;

    std::unordered_map<std::uint32_t, std::uint32_t> parentById;
    for (const HierarchyEntityInfo& entity : entities) {
        parentById[entity.id] = entity.parentId;
    }

    for (const HierarchyEntityInfo& entity : entities) {
        if (!HierarchyNameMatches(entity.name, query)) {
            continue;
        }
        ++result.matchCount;
        result.visibleIds.insert(entity.id);

        // 祖先を辿って表示と展開の対象にする（循環対策に辿ったIDを記録する）。
        std::unordered_set<std::uint32_t> visited;
        visited.insert(entity.id);
        std::uint32_t current = entity.parentId;
        while (current != 0 && visited.find(current) == visited.end()) {
            visited.insert(current);
            result.visibleIds.insert(current);
            result.expandIds.insert(current);
            const auto it = parentById.find(current);
            if (it == parentById.end()) {
                break;
            }
            current = it->second;
        }
    }
    return result;
}

} // namespace MuDX::Editor
