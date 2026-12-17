#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MuDX::Editor {

// Hierarchyのドラッグ並び替えで使う判定（描画から切り出した判定用）。
// 並び順はエンティティ一覧（Scene::GetEntities）の順序で決まるため、
// ここでは「どの親の、どの兄弟の前へ入れるか」だけを決める。

// ドラッグ判定で使うエンティティの最小情報。
struct HierarchyDragEntityInfo {
    std::uint32_t id = 0;
    std::uint32_t parentId = 0;
    // 所属するプレハブインスタンスのルートID（Scene::FindPrefabInstanceRoot の結果）。
    // 0: プレハブ外、id と同じ: インスタンスのルート、それ以外: インスタンス内部。
    std::uint32_t prefabRootId = 0;
};

// ドロップ先の行の中での落とし位置（上端が0、下端が1）。
enum class HierarchyDropZone {
    Before, // その兄弟の前へ並び替える
    Child,  // そのエンティティの子にする（末尾）
    After,  // その兄弟の後へ並び替える
};

// 行内の相対Y座標から落とし位置を決める（上1/4が前、下1/4が後、中央が子）。
inline HierarchyDropZone ComputeHierarchyDropZone(float relativeY) {
    if (relativeY < 0.25f) {
        return HierarchyDropZone::Before;
    }
    if (relativeY > 0.75f) {
        return HierarchyDropZone::After;
    }
    return HierarchyDropZone::Child;
}

// ドロップ可否の判定結果。
enum class HierarchyDropVerdict {
    Allowed,       // 移動できる
    DeniedCycle,   // 自分の子孫（または自分自身）の下へは入れられない
    DeniedPrefab,  // プレハブインスタンスの境界を越える移動はできない
    DeniedInvalid, // ドラッグ対象やドロップ先が存在しない
};

// ドロップ1件分の計画。insertBeforeId が0なら、その親の子どもの末尾へ置く。
struct HierarchyDropPlan {
    HierarchyDropVerdict verdict = HierarchyDropVerdict::DeniedInvalid;
    std::uint32_t newParentId = 0;
    std::uint32_t insertBeforeId = 0;
};

namespace HierarchyDragDetail {

// IDから情報への対応表を作る。
inline std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*> IndexById(
    const std::vector<HierarchyDragEntityInfo>& entities) {
    std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*> index;
    for (const HierarchyDragEntityInfo& entity : entities) {
        index[entity.id] = &entity;
    }
    return index;
}

// id が ancestorId の子孫（自分自身は含まない）かどうか。
// 循環した親子関係でも、辿ったIDを覚えて止まる。
inline bool IsDescendantOf(
    const std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*>& index,
    std::uint32_t id, std::uint32_t ancestorId) {
    std::unordered_set<std::uint32_t> visited{id};
    std::uint32_t cursor = id;
    while (true) {
        const auto it = index.find(cursor);
        if (it == index.end() || it->second->parentId == 0) {
            return false;
        }
        const std::uint32_t parent = it->second->parentId;
        if (parent == ancestorId) {
            return true;
        }
        if (!visited.insert(parent).second) {
            return false; // 循環（自分自身へ戻る場合も子孫とはみなさない）
        }
        cursor = parent;
    }
}

// ドラッグ対象のうち、祖先に他のドラッグ対象を含まないものだけを残す
// （子孫は祖先と一緒に動くため、二重に動かさない）。並び順は一覧の順に揃える。
inline std::vector<std::uint32_t> DragRoots(
    const std::vector<HierarchyDragEntityInfo>& entities,
    const std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*>& index,
    const std::vector<std::uint32_t>& dragIds) {
    const std::unordered_set<std::uint32_t> dragged(dragIds.begin(), dragIds.end());
    std::vector<std::uint32_t> roots;
    for (const HierarchyDragEntityInfo& entity : entities) {
        if (dragged.find(entity.id) == dragged.end()) {
            continue;
        }
        bool hasDraggedAncestor = false;
        std::unordered_set<std::uint32_t> visited{entity.id};
        std::uint32_t cursor = entity.id;
        while (true) {
            const auto it = index.find(cursor);
            if (it == index.end() || it->second->parentId == 0) {
                break;
            }
            const std::uint32_t parent = it->second->parentId;
            if (!visited.insert(parent).second) {
                break;
            }
            if (dragged.find(parent) != dragged.end()) {
                hasDraggedAncestor = true;
                break;
            }
            cursor = parent;
        }
        if (!hasDraggedAncestor) {
            roots.push_back(entity.id);
        }
    }
    return roots;
}

// ドラッグ対象が移動可能か（プレハブ内部のエンティティは動かせない）。
// 動かせるのは、プレハブ外のエンティティと、祖先に別のインスタンスを
// 持たないインスタンスのルートだけ。ネストしたインスタンスのルートは
// 抜き取ると外側のインスタンスが壊れる（Revertで二重化する）ため動かせない。
inline bool AreDragRootsMovable(
    const std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*>& index,
    const std::vector<std::uint32_t>& roots) {
    for (std::uint32_t id : roots) {
        const auto it = index.find(id);
        if (it == index.end()) {
            return false;
        }
        const std::uint32_t prefabRootId = it->second->prefabRootId;
        if (prefabRootId == 0) {
            continue; // プレハブ外
        }
        if (prefabRootId != id) {
            return false; // インスタンス内部（Apply/Revertで壊れるため）
        }
        // インスタンスのルート。祖先に別のインスタンスがあればネストした
        // ルートなので動かせない（祖先の所属ルートが0でない時点で判定できる）。
        std::unordered_set<std::uint32_t> visited{id};
        std::uint32_t cursor = it->second->parentId;
        while (cursor != 0) {
            const auto ancestorIt = index.find(cursor);
            if (ancestorIt == index.end()) {
                break;
            }
            if (ancestorIt->second->prefabRootId != 0) {
                return false;
            }
            if (!visited.insert(cursor).second) {
                break;
            }
            cursor = ancestorIt->second->parentId;
        }
    }
    return true;
}

// 移動先の親がプレハブ境界の外側か（インスタンス内部へは入れられない）。
inline bool IsParentOutsidePrefab(
    const std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*>& index,
    std::uint32_t newParentId) {
    if (newParentId == 0) {
        return true;
    }
    const auto it = index.find(newParentId);
    if (it == index.end()) {
        return false;
    }
    // 親がインスタンスのルートでも内部でも、その下はインスタンス内部になる。
    return it->second->prefabRootId == 0;
}

// 移動先の親が循環にならないか（ドラッグ対象自身・その子孫の下は不可）。
inline bool CreatesCycle(
    const std::unordered_map<std::uint32_t, const HierarchyDragEntityInfo*>& index,
    const std::vector<std::uint32_t>& roots, std::uint32_t newParentId) {
    if (newParentId == 0) {
        return false;
    }
    for (std::uint32_t root : roots) {
        if (newParentId == root || IsDescendantOf(index, newParentId, root)) {
            return true;
        }
    }
    return false;
}

// 親 parentId の子どものうち、afterId の次に来る、ドラッグ対象でない兄弟を返す（無ければ0）。
inline std::uint32_t NextSiblingOutsideDrag(const std::vector<HierarchyDragEntityInfo>& entities,
                                            std::uint32_t parentId, std::uint32_t afterId,
                                            const std::unordered_set<std::uint32_t>& dragged) {
    bool passed = false;
    for (const HierarchyDragEntityInfo& entity : entities) {
        if (entity.id == afterId) {
            passed = true;
            continue;
        }
        if (passed && entity.parentId == parentId &&
            dragged.find(entity.id) == dragged.end()) {
            return entity.id;
        }
    }
    return 0;
}

} // namespace HierarchyDragDetail

// ドラッグ開始時に実際に動かす対象を決める。ドラッグした行が選択に含まれていれば
// 選択全体（のルート）を、含まれていなければその行だけを動かす。
inline std::vector<std::uint32_t> ResolveHierarchyDragIds(
    const std::vector<HierarchyDragEntityInfo>& entities, std::uint32_t sourceId,
    const std::vector<std::uint32_t>& selectedIds) {
    const auto index = HierarchyDragDetail::IndexById(entities);
    if (index.find(sourceId) == index.end()) {
        return {};
    }
    bool sourceSelected = false;
    for (std::uint32_t id : selectedIds) {
        if (id == sourceId) {
            sourceSelected = true;
            break;
        }
    }
    if (!sourceSelected) {
        return {sourceId};
    }
    return HierarchyDragDetail::DragRoots(entities, index, selectedIds);
}

// エンティティ行へのドロップ計画を立てる。
inline HierarchyDropPlan PlanHierarchyDrop(const std::vector<HierarchyDragEntityInfo>& entities,
                                           const std::vector<std::uint32_t>& dragIds,
                                           std::uint32_t targetId, HierarchyDropZone zone) {
    HierarchyDropPlan plan;
    const auto index = HierarchyDragDetail::IndexById(entities);
    const auto targetIt = index.find(targetId);
    if (targetIt == index.end() || dragIds.empty()) {
        return plan;
    }
    const std::vector<std::uint32_t> roots =
        HierarchyDragDetail::DragRoots(entities, index, dragIds);
    if (roots.empty()) {
        return plan;
    }
    if (!HierarchyDragDetail::AreDragRootsMovable(index, roots)) {
        plan.verdict = HierarchyDropVerdict::DeniedPrefab;
        return plan;
    }

    const std::unordered_set<std::uint32_t> dragged(roots.begin(), roots.end());
    const std::uint32_t targetParentId = targetIt->second->parentId;
    if (zone == HierarchyDropZone::Child) {
        plan.newParentId = targetId;
        plan.insertBeforeId = 0; // 子どもの末尾へ置く
    } else if (zone == HierarchyDropZone::Before) {
        plan.newParentId = targetParentId;
        // ドロップ先自体がドラッグ対象なら、その次の対象外の兄弟の前へ読み替える。
        plan.insertBeforeId =
            dragged.find(targetId) != dragged.end()
                ? HierarchyDragDetail::NextSiblingOutsideDrag(entities, targetParentId, targetId,
                                                              dragged)
                : targetId;
    } else {
        plan.newParentId = targetParentId;
        plan.insertBeforeId = HierarchyDragDetail::NextSiblingOutsideDrag(
            entities, targetParentId, targetId, dragged);
    }

    if (HierarchyDragDetail::CreatesCycle(index, roots, plan.newParentId)) {
        plan.verdict = HierarchyDropVerdict::DeniedCycle;
        return plan;
    }
    if (!HierarchyDragDetail::IsParentOutsidePrefab(index, plan.newParentId)) {
        plan.verdict = HierarchyDropVerdict::DeniedPrefab;
        return plan;
    }
    plan.verdict = HierarchyDropVerdict::Allowed;
    return plan;
}

// 空き領域へのドロップ計画（ルートの末尾へ移動する）。
inline HierarchyDropPlan PlanHierarchyDropToRootEnd(
    const std::vector<HierarchyDragEntityInfo>& entities,
    const std::vector<std::uint32_t>& dragIds) {
    HierarchyDropPlan plan;
    const auto index = HierarchyDragDetail::IndexById(entities);
    if (dragIds.empty()) {
        return plan;
    }
    const std::vector<std::uint32_t> roots =
        HierarchyDragDetail::DragRoots(entities, index, dragIds);
    if (roots.empty()) {
        return plan;
    }
    if (!HierarchyDragDetail::AreDragRootsMovable(index, roots)) {
        plan.verdict = HierarchyDropVerdict::DeniedPrefab;
        return plan;
    }
    plan.newParentId = 0;
    plan.insertBeforeId = 0;
    plan.verdict = HierarchyDropVerdict::Allowed;
    return plan;
}

// ドロップ不可の理由（ツールチップ用、英語）。
inline const char* HierarchyDropDeniedReason(HierarchyDropVerdict verdict) {
    switch (verdict) {
    case HierarchyDropVerdict::DeniedCycle:
        return "Cannot move an entity into its own subtree.";
    case HierarchyDropVerdict::DeniedPrefab:
        return "Cannot move entities into or out of a prefab instance.";
    case HierarchyDropVerdict::DeniedInvalid:
        return "Cannot drop here.";
    case HierarchyDropVerdict::Allowed:
        break;
    }
    return "";
}

} // namespace MuDX::Editor
