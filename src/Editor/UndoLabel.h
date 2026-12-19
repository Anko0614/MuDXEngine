#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "nlohmann/json.hpp"

namespace MuDX::Editor {

// Undo履歴エントリの表示ラベルを、直前と現在のシーンJSONの差分から決める。
// 操作ごとにラベルを付ける呼び出し側の変更を不要にし、全ての編集経路
// （Inspector・ギズモ・Hierarchy操作・プレハブ操作等）で一貫した名前を出す。
// 解析に失敗した場合は汎用の「編集」を返す（履歴自体は壊さない）。
namespace UndoLabelDetail {

using Json = nlohmann::json;

inline std::string EntityNameOf(const Json& item) {
    if (item.is_object() && item.contains("name") && item["name"].is_string()) {
        return item["name"].get<std::string>();
    }
    return "Entity";
}

// コンポーネントキーから表示名への対応。未知のキーは汎用名にする。
inline const char* ComponentDisplayName(const std::string& key) {
    if (key == "mesh") return "Mesh Renderer";
    if (key == "sprite") return "Sprite Renderer";
    if (key == "text") return "Text Renderer";
    if (key == "audio") return "Audio Source";
    if (key == "particle") return "Particle Emitter";
    if (key == "light") return "Light";
    if (key == "camera") return "Camera";
    if (key == "rotator") return "Rotator";
    if (key == "collider") return "Collider";
    if (key == "rigidbody") return "Rigidbody";
    if (key == "script") return "Script";
    if (key == "animator") return "Animator";
    if (key == "ui") return "UI Element";
    return "コンポーネント";
}

inline bool IsComponentKey(const std::string& key) {
    return key != "id" && key != "name" && key != "parent" && key != "prefab" &&
           key != "position" && key != "rotation" && key != "scale";
}

// コンポーネント内容の変更に対するラベル。
inline std::string FieldChangeLabel(const std::string& key) {
    if (key == "mesh") return "マテリアル変更";
    if (key == "sprite") return "スプライト変更";
    if (key == "text") return "テキスト変更";
    if (key == "audio") return "オーディオ設定変更";
    if (key == "particle") return "パーティクル設定変更";
    if (key == "light") return "ライト設定変更";
    if (key == "camera") return "カメラ設定変更";
    if (key == "rotator") return "回転設定変更";
    if (key == "collider") return "コライダ設定変更";
    if (key == "rigidbody") return "リジッドボディ設定変更";
    if (key == "script") return "スクリプト変更";
    if (key == "animator") return "アニメーション設定変更";
    if (key == "ui") return "UI設定変更";
    if (key == "prefab") return "プレハブ変更";
    return "編集";
}

// 対象名を添える（複数件なら「ほかn件」）。
inline std::string WithTarget(const std::string& action,
                              const std::vector<std::string>& names) {
    if (names.empty()) {
        return action;
    }
    std::string label = action + ": " + names.front();
    if (names.size() > 1) {
        label += " ほか" + std::to_string(names.size() - 1) + "件";
    }
    return label;
}

struct EntityChange {
    std::string name;
    bool renamed = false;
    bool reparented = false;
    bool transformChanged = false;
    std::string componentAdded;
    std::string componentRemoved;
    std::string fieldChanged; // 変更されたコンポーネントキー
};

inline EntityChange DiffEntity(const Json& before, const Json& after) {
    EntityChange change;
    change.name = EntityNameOf(after);
    if (EntityNameOf(before) != change.name) {
        change.renamed = true;
    }
    const auto parentOf = [](const Json& item) -> std::int64_t {
        if (item.is_object() && item.contains("parent") && item["parent"].is_number()) {
            return item["parent"].get<std::int64_t>();
        }
        return 0;
    };
    if (parentOf(before) != parentOf(after)) {
        change.reparented = true;
    }
    for (const char* key : {"position", "rotation", "scale"}) {
        const bool inBefore = before.is_object() && before.contains(key);
        const bool inAfter = after.is_object() && after.contains(key);
        if (inBefore != inAfter ||
            (inBefore && inAfter && before[key] != after[key])) {
            change.transformChanged = true;
        }
    }
    if (before.is_object() && after.is_object()) {
        for (auto it = after.begin(); it != after.end(); ++it) {
            const std::string key = it.key();
            if (!IsComponentKey(key)) {
                continue;
            }
            if (!before.contains(key)) {
                if (change.componentAdded.empty()) {
                    change.componentAdded = key;
                }
            } else if (before[key] != it.value() && change.fieldChanged.empty()) {
                change.fieldChanged = key;
            }
        }
        for (auto it = before.begin(); it != before.end(); ++it) {
            const std::string key = it.key();
            if (IsComponentKey(key) && !after.contains(key) &&
                change.componentRemoved.empty()) {
                change.componentRemoved = key;
            }
        }
        // プレハブ参照の変更はフィールド変更として扱う。
        if (change.fieldChanged.empty()) {
            const bool inBefore = before.contains("prefab");
            const bool inAfter = after.contains("prefab");
            if (inBefore != inAfter ||
                (inBefore && inAfter && before["prefab"] != after["prefab"])) {
                change.fieldChanged = "prefab";
            }
        }
    }
    return change;
}

} // namespace UndoLabelDetail

// 直前（previousJson）から現在（currentJson）への操作ラベルを返す。
inline std::string DeriveUndoLabel(const std::string& previousJson,
                                   const std::string& currentJson) {
    using namespace UndoLabelDetail;
    const Json before = Json::parse(previousJson, nullptr, false);
    const Json after = Json::parse(currentJson, nullptr, false);
    if (before.is_discarded() || after.is_discarded() || !before.is_object() ||
        !after.is_object()) {
        return "編集";
    }

    const auto entitiesOf = [](const Json& root) {
        std::unordered_map<std::int64_t, const Json*> byId;
        std::vector<std::int64_t> order;
        if (root.contains("entities") && root["entities"].is_array()) {
            for (const Json& item : root["entities"]) {
                if (!item.is_object() || !item.contains("id") ||
                    !item["id"].is_number()) {
                    continue;
                }
                const std::int64_t id = item["id"].get<std::int64_t>();
                byId[id] = &item;
                order.push_back(id);
            }
        }
        return std::pair{byId, order};
    };
    const auto [beforeById, beforeOrder] = entitiesOf(before);
    const auto [afterById, afterOrder] = entitiesOf(after);

    std::vector<std::string> added;
    std::vector<std::string> removed;
    for (const std::int64_t id : afterOrder) {
        if (beforeById.find(id) == beforeById.end()) {
            added.push_back(EntityNameOf(*afterById.at(id)));
        }
    }
    for (const std::int64_t id : beforeOrder) {
        if (afterById.find(id) == afterById.end()) {
            removed.push_back(EntityNameOf(*beforeById.at(id)));
        }
    }
    if (!added.empty()) {
        return WithTarget("エンティティ作成", added);
    }
    if (!removed.empty()) {
        return WithTarget("エンティティ削除", removed);
    }

    std::vector<EntityChange> changes;
    for (const std::int64_t id : afterOrder) {
        const auto it = beforeById.find(id);
        if (it == beforeById.end()) {
            continue;
        }
        if (*it->second != *afterById.at(id)) {
            changes.push_back(DiffEntity(*it->second, *afterById.at(id)));
        }
    }

    if (!changes.empty()) {
        const auto namesWhere = [&changes](auto predicate) {
            std::vector<std::string> names;
            for (const EntityChange& change : changes) {
                if (predicate(change)) {
                    names.push_back(change.name);
                }
            }
            return names;
        };
        if (const auto names = namesWhere([](const EntityChange& c) { return c.renamed; });
            !names.empty()) {
            return WithTarget("名前変更", names);
        }
        if (const auto names =
                namesWhere([](const EntityChange& c) { return c.reparented; });
            !names.empty()) {
            return WithTarget("親を変更", names);
        }
        for (const EntityChange& change : changes) {
            if (!change.componentAdded.empty()) {
                return WithTarget(std::string("コンポーネント追加（") +
                                      ComponentDisplayName(change.componentAdded) + "）",
                                  {change.name});
            }
        }
        for (const EntityChange& change : changes) {
            if (!change.componentRemoved.empty()) {
                return WithTarget(std::string("コンポーネント削除（") +
                                      ComponentDisplayName(change.componentRemoved) + "）",
                                  {change.name});
            }
        }
        if (const auto names =
                namesWhere([](const EntityChange& c) { return c.transformChanged; });
            !names.empty()) {
            return WithTarget("Transform変更", names);
        }
        for (const EntityChange& change : changes) {
            if (!change.fieldChanged.empty()) {
                return WithTarget(FieldChangeLabel(change.fieldChanged), {change.name});
            }
        }
        return WithTarget("編集", {changes.front().name});
    }

    // エンティティ内容が同じで並びだけ変わった場合。
    if (beforeOrder != afterOrder) {
        return "並び替え";
    }

    // シーン共通設定の変更。
    const auto sectionChanged = [&before, &after](const char* key) {
        const bool inBefore = before.contains(key);
        const bool inAfter = after.contains(key);
        return inBefore != inAfter || (inBefore && inAfter && before[key] != after[key]);
    };
    if (sectionChanged("name")) {
        return "シーン名変更";
    }
    if (sectionChanged("sky")) {
        return "スカイ設定変更";
    }
    if (sectionChanged("postProcess")) {
        return "ポストプロセス設定変更";
    }
    if (sectionChanged("ibl")) {
        return "環境光設定変更";
    }
    if (sectionChanged("fog")) {
        return "フォグ設定変更";
    }
    return "編集";
}

// ラベルで使う固定文言の一覧。エディタフォントのグリフ範囲へ足すために
// 公開する（日本語範囲外の漢字でも描画できるようにするため）。
inline constexpr const char* kUndoLabelTexts[] = {
    "エンティティ作成", "エンティティ削除", "ほか", "件", "名前変更", "親を変更",
    "コンポーネント追加", "コンポーネント削除", "コンポーネント", "Transform変更",
    "マテリアル変更", "スプライト変更", "テキスト変更", "オーディオ設定変更",
    "パーティクル設定変更", "ライト設定変更", "カメラ設定変更", "回転設定変更",
    "コライダ設定変更", "リジッドボディ設定変更", "スクリプト変更",
    "アニメーション設定変更", "UI設定変更", "プレハブ変更", "並び替え",
    "シーン名変更", "スカイ設定変更", "ポストプロセス設定変更", "環境光設定変更",
    "フォグ設定変更", "編集", "Play中の編集をコピー",
};

} // namespace MuDX::Editor
