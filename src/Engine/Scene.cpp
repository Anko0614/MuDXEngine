#include "Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "../Core/Log.h"
#include "FogMath.h"
#include "IblMath.h"
#include "LightMath.h"
#include "PostProcessMath.h"
#include "ShadingMath.h"
#include "nlohmann/json.hpp"

namespace MuDX::Engine {

namespace {

using Json = nlohmann::json;

// シーンJSONの現在の形式バージョン。保存時に書き、読み込み時に
// これより新しい形式は失敗として扱う（未知キーを落として旧形式へ
// 書き換えてしまう事故を防ぐため）。
constexpr int kSceneFormatVersion = 26;

// 非有限の成分は0として書き出す（NaN/InfをJSONへ混ぜない）。
float FiniteOrZero(float value) {
    return std::isfinite(value) ? value : 0.0f;
}

Json Vec3ToJson(Core::Vec3 v) {
    return Json::array({FiniteOrZero(v.x), FiniteOrZero(v.y), FiniteOrZero(v.z)});
}

// ワールド行列の合成で溢れないよう、ベクトル成分の大きさに上限を付ける。
constexpr float kMaxVectorComponent = 1.0e6f;

float ClampVectorComponent(float value) {
    return std::clamp(value, -kMaxVectorComponent, kMaxVectorComponent);
}

Core::Vec3 Vec3FromJson(const Json& json, Core::Vec3 fallback) {
    // 型が合わない値で例外にならないよう、数値であることを確認してから読む。
    if (!json.is_array() || json.size() < 3 || !json[0].is_number() || !json[1].is_number() ||
        !json[2].is_number()) {
        return fallback;
    }
    const Core::Vec3 value{json[0].get<float>(), json[1].get<float>(), json[2].get<float>()};
    // 1e300 のような値が float 変換で inf になる場合があるため、有限性を確認する。
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        return fallback;
    }
    return {ClampVectorComponent(value.x), ClampVectorComponent(value.y),
            ClampVectorComponent(value.z)};
}

Json Vec2ToJson(Core::Vec2 v) {
    return Json::array({FiniteOrZero(v.x), FiniteOrZero(v.y)});
}

// 型が合わない値で例外にならないよう、型を確認してから読む（手書きJSON対策）。
// double で読んでから float の範囲へ寄せる。float へ直接変換すると
// 1e999 のような値が inf になって既定値へ戻り、100 が上限へ丸まるのに
// 1e999 が既定値になる不連続が生じるため。
float FloatFromJson(const Json& json, const char* key, float fallback) {
    if (!json.is_object() || !json.contains(key) || !json[key].is_number()) {
        return fallback;
    }
    const double value = json[key].get<double>();
    if (!std::isfinite(value)) {
        return fallback;
    }
    const double clamped = std::clamp(
        value, static_cast<double>(std::numeric_limits<float>::lowest()),
        static_cast<double>(std::numeric_limits<float>::max()));
    return static_cast<float>(clamped);
}

// マテリアル上書き値を保存時に丸める（非有限値は fallback）。
// -1 は「モデル側の値を使う」印のため、下限は -1 まで許す。
float ClampMaterialOverride(float value, float maxValue, float fallback) {
    return std::isfinite(value) ? std::clamp(value, -1.0f, maxValue) : fallback;
}

// LODバイアスの保存時クランプ（非有限値は既定の1へ）。
float ClampLodBias(float value) {
    return std::isfinite(value) ? std::clamp(value, 0.1f, 10.0f) : 1.0f;
}

// 整数値を型確認付きで読む（型違いの手書きJSONでシーン全体を落とさない）。
// 範囲外の数値は int へ丸めて変換し、変換の未定義動作を避ける。
int IntFromJson(const Json& json, const char* key, int fallback) {
    if (!json.is_object()) {
        return fallback;
    }
    const auto it = json.find(key);
    if (it == json.end()) {
        return fallback;
    }
    constexpr std::int64_t kIntMin = std::numeric_limits<int>::min();
    constexpr std::int64_t kIntMax = std::numeric_limits<int>::max();
    if (it->is_number_unsigned()) {
        const std::uint64_t value = it->get<std::uint64_t>();
        return value > static_cast<std::uint64_t>(kIntMax) ? static_cast<int>(kIntMax)
                                                            : static_cast<int>(value);
    }
    if (it->is_number_integer()) {
        const std::int64_t value = it->get<std::int64_t>();
        return static_cast<int>(std::clamp(value, kIntMin, kIntMax));
    }
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (!std::isfinite(value)) {
            return fallback;
        }
        return static_cast<int>(std::clamp(value, static_cast<double>(kIntMin),
                                            static_cast<double>(kIntMax)));
    }
    return fallback;
}

// エンティティIDを厳密に読む。負数・非整数・範囲外・真偽値などは
// 無効なID（0）として返し、呼び出し側の失敗経路（振り直し／読み込み失敗）に寄せる。
std::uint32_t IdFromJson(const Json& json, const char* key) {
    if (!json.is_object()) {
        return 0;
    }
    const auto it = json.find(key);
    if (it == json.end()) {
        return 0;
    }
    constexpr std::uint64_t kIdMax = std::numeric_limits<std::uint32_t>::max();
    if (it->is_number_unsigned()) {
        const std::uint64_t value = it->get<std::uint64_t>();
        return value <= kIdMax ? static_cast<std::uint32_t>(value) : 0;
    }
    if (it->is_number_integer()) {
        const std::int64_t value = it->get<std::int64_t>();
        return value >= 0 ? static_cast<std::uint32_t>(value) : 0;
    }
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (std::isfinite(value) && value >= 0.0 && value <= static_cast<double>(kIdMax) &&
            std::floor(value) == value) {
            return static_cast<std::uint32_t>(value);
        }
        return 0;
    }
    return 0;
}

bool BoolFromJson(const Json& json, const char* key, bool fallback) {
    if (!json.is_object() || !json.contains(key) || !json[key].is_boolean()) {
        return fallback;
    }
    return json[key].get<bool>();
}

std::string StringFromJson(const Json& json, const char* key, const std::string& fallback) {
    if (!json.is_object() || !json.contains(key) || !json[key].is_string()) {
        return fallback;
    }
    return json[key].get<std::string>();
}

Core::Vec2 Vec2FromJson(const Json& json, Core::Vec2 fallback) {
    if (!json.is_array() || json.size() < 2 || !json[0].is_number() || !json[1].is_number()) {
        return fallback;
    }
    const Core::Vec2 value{json[0].get<float>(), json[1].get<float>()};
    if (!std::isfinite(value.x) || !std::isfinite(value.y)) {
        return fallback;
    }
    return {ClampVectorComponent(value.x), ClampVectorComponent(value.y)};
}

Json ColorToJson(Core::Color c) {
    return Json::array(
        {FiniteOrZero(c.r), FiniteOrZero(c.g), FiniteOrZero(c.b), FiniteOrZero(c.a)});
}

Core::Color ColorFromJson(const Json& json, Core::Color fallback) {
    if (!json.is_array() || json.size() < 4 || !json[0].is_number() || !json[1].is_number() ||
        !json[2].is_number() || !json[3].is_number()) {
        return fallback;
    }
    const Core::Color value{json[0].get<float>(), json[1].get<float>(), json[2].get<float>(),
                            json[3].get<float>()};
    if (!std::isfinite(value.r) || !std::isfinite(value.g) || !std::isfinite(value.b) ||
        !std::isfinite(value.a)) {
        return fallback;
    }
    return value;
}

const char* MeshTypeToString(MeshType type) {
    switch (type) {
    case MeshType::Cube: return "Cube";
    case MeshType::Plane: return "Plane";
    case MeshType::Cylinder: return "Cylinder";
    case MeshType::Sphere: return "Sphere";
    case MeshType::Custom: return "Custom";
    }
    return "Cube";
}

MeshType MeshTypeFromString(const std::string& text) {
    if (text == "Plane") return MeshType::Plane;
    if (text == "Cylinder") return MeshType::Cylinder;
    if (text == "Sphere") return MeshType::Sphere;
    if (text == "Custom") return MeshType::Custom;
    return MeshType::Cube;
}

const char* ColliderShapeToString(ColliderShape shape) {
    return shape == ColliderShape::Sphere ? "Sphere" : "Box";
}

ColliderShape ColliderShapeFromString(const std::string& text) {
    return text == "Sphere" ? ColliderShape::Sphere : ColliderShape::Box;
}

const char* LightTypeToString(LightType type) {
    switch (type) {
    case LightType::Point: return "Point";
    case LightType::Spot: return "Spot";
    case LightType::Directional: return "Directional";
    }
    return "Directional";
}

// 未知の文字列は方向性ライトとして読む（旧形式のライトは方向性ライト）。
LightType LightTypeFromString(const std::string& text) {
    if (text == "Point") return LightType::Point;
    if (text == "Spot") return LightType::Spot;
    return LightType::Directional;
}

// JSONテキストの事前検査。深すぎるネストはパーサの再帰で落ちるため弾き、
// double の範囲を超える数値（1e999 等）は有限の上限へ置き換えて、
// フィールド単位の有限性チェックで落とせるようにする。
bool SanitizeJsonText(const std::string& text, std::string& out) {
    out.clear();
    out.reserve(text.size() + 16);
    bool inString = false;
    bool escaped = false;
    int depth = 0;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (inString) {
            out += c;
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
            ++i;
            continue;
        }
        if (c == '"') {
            inString = true;
            out += c;
            ++i;
            continue;
        }
        if (c == '{' || c == '[') {
            if (++depth > 256) {
                return false;
            }
            out += c;
            ++i;
            continue;
        }
        if (c == '}' || c == ']') {
            --depth;
            out += c;
            ++i;
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '-') {
            std::size_t j = i;
            while (j < text.size()) {
                const char d = text[j];
                const bool isNumberChar = (d >= '0' && d <= '9') || d == '.' || d == 'e' ||
                                          d == 'E' || d == '+' || d == '-';
                if (!isNumberChar) {
                    break;
                }
                ++j;
            }
            const std::string token = text.substr(i, j - i);
            char* end = nullptr;
            const double value = std::strtod(token.c_str(), &end);
            if (end != nullptr && *end == '\0' && !std::isfinite(value)) {
                out += value < 0.0 ? "-1e308" : "1e308";
            } else {
                out += token;
            }
            i = j;
            continue;
        }
        out += c;
        ++i;
    }
    return true;
}

// 事前検査を通したJSONをパースする。失敗時は discarded ではなく null を返す
// （呼び出し側は is_object の確認で失敗として扱う）。
Json ParseJsonText(const std::string& text) {
    std::string sanitized;
    if (!SanitizeJsonText(text, sanitized)) {
        return Json();
    }
    return Json::parse(sanitized, nullptr, false);
}

} // namespace

// 0（無効）と使用中のIDを避けて新しいIDを発行する。
// UINT32_MAX を含むシーンを読み込んでも 0 を発行しないよう、次候補は
// 最大値の次で 1 へ戻り、使用中のIDを飛ばす。
std::uint32_t Scene::AllocateId() {
    constexpr std::uint32_t kIdMax = std::numeric_limits<std::uint32_t>::max();
    while (true) {
        const std::uint32_t candidate = m_nextId;
        m_nextId = candidate == kIdMax ? 1 : candidate + 1;
        if (candidate != 0 && !FindEntity(candidate)) {
            return candidate;
        }
    }
}

Entity& Scene::CreateEntity(const std::string& name, std::uint32_t parentId) {
    Entity entity;
    entity.id = AllocateId();
    // 名前参照（IK対象・スクリプトの名前検索）が曖昧にならないよう、
    // 既存の名前と重なる場合は " (1)" 形式の連番を付けて一意にする。
    entity.name = name;
    if (FindEntityByName(entity.name)) {
        // 同名が連なる場合に候補ごとに全件走査しないよう、名前集合で探す
        // （スクリプトが同名エンティティを大量生成すると三乗時間になる）。
        std::unordered_set<std::string> takenNames;
        takenNames.reserve(m_entities.size());
        for (const Entity& existing : m_entities) {
            takenNames.insert(existing.name);
        }
        for (int suffix = 1;; ++suffix) {
            const std::string candidate = name + " (" + std::to_string(suffix) + ")";
            if (takenNames.count(candidate) == 0) {
                entity.name = candidate;
                break;
            }
        }
    }
    entity.parentId = parentId;
    m_entities.push_back(std::move(entity));
    return m_entities.back();
}

// エンティティ名を変更し、名前で参照しているIK対象を追随させる。
// 改名先が別のエンティティと衝突する場合は CreateEntity と同じ連番で
// 一意化する（同名化すると名前参照が別のエンティティへ解決されてしまうため）。
// 参照は「最初に一致したエンティティ」へ解決されるため、改名対象が
// その解決先である場合だけ参照を書き換える（同名が複数ある場合に、
// 別の同名エンティティへの参照を誤って付け替えないため）。
void Scene::RenameEntity(std::uint32_t id, const std::string& newName) {
    Entity* entity = FindEntity(id);
    if (!entity || entity->name == newName) {
        return;
    }
    const std::string oldName = entity->name;
    const auto nameTakenByOther = [this, id](const std::string& candidate) {
        for (const Entity& other : m_entities) {
            if (other.id != id && other.name == candidate) {
                return true;
            }
        }
        return false;
    };
    std::string finalName = newName;
    if (nameTakenByOther(finalName)) {
        for (int suffix = 1;; ++suffix) {
            const std::string candidate = newName + " (" + std::to_string(suffix) + ")";
            if (!nameTakenByOther(candidate)) {
                finalName = candidate;
                break;
            }
        }
    }
    if (finalName == oldName) {
        return;
    }
    const Entity* resolved = FindEntityByName(oldName);
    const bool followsReferences = resolved && resolved->id == id;
    entity->name = finalName;
    if (!followsReferences) {
        return;
    }
    for (Entity& other : m_entities) {
        if (!other.animator) {
            continue;
        }
        if (other.animator->lookAtTargetName == oldName) {
            other.animator->lookAtTargetName = finalName;
        }
        for (IkChain& chain : other.animator->ikChains) {
            if (chain.targetName == oldName) {
                chain.targetName = finalName;
            }
        }
    }
}

std::uint32_t Scene::AppendSubtreeCopy(const std::vector<Entity>& sourceEntities,
                                       std::uint32_t sourceRootId, std::uint32_t parentId) {
    // 対応表で引く（線形探索の連鎖は大きなサブツリーで二乗時間になる）。
    std::unordered_map<std::uint32_t, const Entity*> sourceById;
    sourceById.reserve(sourceEntities.size());
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenByParent;
    childrenByParent.reserve(sourceEntities.size());
    std::unordered_map<std::string, std::uint32_t> firstSourceIdByName;
    firstSourceIdByName.reserve(sourceEntities.size());
    for (const Entity& entity : sourceEntities) {
        sourceById.emplace(entity.id, &entity);
        childrenByParent[entity.parentId].push_back(entity.id);
        firstSourceIdByName.emplace(entity.name, entity.id);
    }
    const auto findSource = [&sourceById](std::uint32_t id) -> const Entity* {
        const auto it = sourceById.find(id);
        return it != sourceById.end() ? it->second : nullptr;
    };
    if (!findSource(sourceRootId)) {
        return 0;
    }
    // 存在しない親への配置は、読み込み時の「存在しない親はルートへ落とす」
    // 挙動に合わせてルート配置にする（宙に浮いた親子関係を作らない）。
    if (parentId != 0 && !FindEntity(parentId)) {
        Core::LogError("AppendSubtreeCopy: parent not found, placed at root");
        parentId = 0;
    }
    // 対象と子孫を集める（親が先に来る順序で。循環でも重複で増えないよう防ぐ）。
    std::vector<std::uint32_t> sources{sourceRootId};
    {
        std::unordered_set<std::uint32_t> seen{sourceRootId};
        for (std::size_t i = 0; i < sources.size(); ++i) {
            const auto it = childrenByParent.find(sources[i]);
            if (it == childrenByParent.end()) {
                continue;
            }
            for (std::uint32_t childId : it->second) {
                if (seen.insert(childId).second) {
                    sources.push_back(childId);
                }
            }
        }
    }
    // 新しいIDを割り当て、親子関係を張り替える。ルートの親は指定された親にする。
    // ID発行は AllocateId と同じ規則（m_nextId を進め、0 と使用中を避ける）で、
    // 使用中集合を先に作って線形時間にする。
    std::unordered_set<std::uint32_t> usedIds;
    usedIds.reserve(m_entities.size() + sources.size());
    for (const Entity& entity : m_entities) {
        usedIds.insert(entity.id);
    }
    const auto allocateId = [this, &usedIds]() {
        constexpr std::uint32_t kIdMax = std::numeric_limits<std::uint32_t>::max();
        while (true) {
            const std::uint32_t candidate = m_nextId;
            m_nextId = candidate == kIdMax ? 1 : candidate + 1;
            if (candidate != 0 && usedIds.insert(candidate).second) {
                return candidate;
            }
        }
    };
    std::unordered_map<std::uint32_t, std::uint32_t> idMap;
    idMap.reserve(sources.size());
    for (std::uint32_t sourceId : sources) {
        idMap.emplace(sourceId, allocateId());
    }
    const auto findMappedId = [&idMap](std::uint32_t oldId, std::uint32_t& outNewId) {
        const auto it = idMap.find(oldId);
        if (it == idMap.end()) {
            return false;
        }
        outNewId = it->second;
        return true;
    };
    const auto mapId = [&findMappedId](std::uint32_t oldId) {
        std::uint32_t newId = oldId;
        findMappedId(oldId, newId);
        return newId;
    };
    std::vector<Entity> copies;
    copies.reserve(sources.size());
    for (std::uint32_t sourceId : sources) {
        Entity copy = *findSource(sourceId);
        copy.id = mapId(sourceId);
        copy.parentId = sourceId == sourceRootId ? parentId : mapId(copy.parentId);
        copies.push_back(std::move(copy));
    }
    // 複製側の名前を一意にする。同名のままだと名前参照（IK対象等）が
    // 元のエンティティへ解決されてしまい、複製側を指せなくなるため。
    // 判定は名前の集合と複製側の名前個数で行う（従来の走査判定と同結果）。
    std::unordered_set<std::string> sceneNames;
    sceneNames.reserve(m_entities.size());
    for (const Entity& entity : m_entities) {
        sceneNames.insert(entity.name);
    }
    std::unordered_map<std::string, int> copyNameCounts;
    copyNameCounts.reserve(copies.size());
    for (const Entity& copy : copies) {
        ++copyNameCounts[copy.name];
    }
    for (Entity& copy : copies) {
        const auto nameTaken = [&](const std::string& candidate) {
            if (sceneNames.count(candidate) != 0) {
                return true;
            }
            const auto it = copyNameCounts.find(candidate);
            if (it == copyNameCounts.end()) {
                return false;
            }
            const int others = it->second - (candidate == copy.name ? 1 : 0);
            return others > 0;
        };
        if (nameTaken(copy.name)) {
            const std::string baseName = copy.name;
            for (int suffix = 1;; ++suffix) {
                const std::string candidate = baseName + " (" + std::to_string(suffix) + ")";
                if (!nameTaken(candidate)) {
                    --copyNameCounts[baseName];
                    ++copyNameCounts[candidate];
                    copy.name = candidate;
                    break;
                }
            }
        }
    }
    // サブツリー内のエンティティを指していたIK対象を、複製側へ張り替える。
    // 参照名は複製元の一覧で解決し、その解決先が複製対象に含まれる場合だけ張り替える
    // （対象外への参照は名前のまま残し、配置先シーンで解決される）。
    std::unordered_map<std::uint32_t, const std::string*> copyNameById;
    copyNameById.reserve(copies.size());
    for (const Entity& copy : copies) {
        copyNameById.emplace(copy.id, &copy.name);
    }
    const auto remapTargetName = [&](std::string& targetName) {
        if (targetName.empty()) {
            return;
        }
        const auto resolvedIt = firstSourceIdByName.find(targetName);
        if (resolvedIt == firstSourceIdByName.end()) {
            return;
        }
        // 所属判定はIDの一致ではなく対応表の検索成否で行う（新しいIDが
        // たまたま元のIDと一致しても、複製対象なら張り替える）。
        std::uint32_t mappedId = 0;
        if (!findMappedId(resolvedIt->second, mappedId)) {
            return; // 複製対象外への参照はそのまま
        }
        const auto copyIt = copyNameById.find(mappedId);
        if (copyIt != copyNameById.end()) {
            targetName = *copyIt->second;
        }
    };
    for (Entity& copy : copies) {
        if (!copy.animator) {
            continue;
        }
        remapTargetName(copy.animator->lookAtTargetName);
        for (IkChain& chain : copy.animator->ikChains) {
            remapTargetName(chain.targetName);
        }
    }
    const std::uint32_t newRootId = mapId(sourceRootId);
    // 失敗時はシーンへ何も追加しない（追加は最後にまとめて行う）。
    if (newRootId == 0) {
        return 0;
    }
    for (const Entity& copy : copies) {
        if (copy.id == 0) {
            return 0;
        }
    }
    for (Entity& copy : copies) {
        m_entities.push_back(std::move(copy));
    }
    return newRootId;
}

std::uint32_t Scene::DuplicateEntity(std::uint32_t id) {
    const Entity* source = FindEntity(id);
    if (!source) {
        return 0;
    }
    // ルートの親は元の親のまま複製する。
    return AppendSubtreeCopy(m_entities, id, source->parentId);
}

void Scene::DestroyEntity(std::uint32_t id) {
    // ID 0 は無効（ルートの親を表す値でもあるため、消すと全ルートを巻き込む）。
    if (id == 0 || !FindEntity(id)) {
        return;
    }
    // 子孫を集めてから一括で消す。循環した親子関係でも無限に増えないよう重複を防ぐ。
    // 親→子の対応表で辿る（全件走査の連鎖は大きなサブツリーで二乗時間になる）。
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenByParent;
    childrenByParent.reserve(m_entities.size());
    for (const Entity& entity : m_entities) {
        childrenByParent[entity.parentId].push_back(entity.id);
    }
    std::unordered_set<std::uint32_t> toRemove{id};
    std::vector<std::uint32_t> stack{id};
    while (!stack.empty()) {
        const std::uint32_t current = stack.back();
        stack.pop_back();
        const auto it = childrenByParent.find(current);
        if (it == childrenByParent.end()) {
            continue;
        }
        for (std::uint32_t childId : it->second) {
            if (toRemove.insert(childId).second) {
                stack.push_back(childId);
            }
        }
    }
    std::erase_if(m_entities, [&toRemove](const Entity& entity) {
        return toRemove.count(entity.id) != 0;
    });
}

void Scene::Clear() {
    m_entities.clear();
    m_nextId = 1;
    // シーン共通設定も既定値へ戻す（New Scene で前シーンの空・
    // ポストプロセス・IBL・フォグ設定を引き継がないため。Deserialize と揃える）。
    sky = SkySettings{};
    postProcess = PostProcessSettings{};
    ibl = IblSettings{};
    fog = FogSettings{};
    uiReferenceWidth = 1280.0f;
    uiReferenceHeight = 720.0f;
    // 接触状態も初期化する（残すと再Play時に接触開始イベントが発火しなくなる）。
    m_collisionEvents.clear();
    m_activePairs.clear();
    m_prevColliderCenters.clear();
}

Entity* Scene::FindEntity(std::uint32_t id) {
    for (Entity& entity : m_entities) {
        if (entity.id == id) {
            return &entity;
        }
    }
    return nullptr;
}

const Entity* Scene::FindEntity(std::uint32_t id) const {
    for (const Entity& entity : m_entities) {
        if (entity.id == id) {
            return &entity;
        }
    }
    return nullptr;
}

const Entity* Scene::FindEntityByName(const std::string& name) const {
    for (const Entity& entity : m_entities) {
        if (entity.name == name) {
            return &entity;
        }
    }
    return nullptr;
}

Core::Mat4 Scene::GetWorldMatrix(const Entity& entity) const {
    // 親を辿ってローカル行列を集め、ルート側から順に合成する。
    // 再帰にしないことで、循環した親子関係でも無限ループにならない。
    std::vector<Core::Mat4> locals;
    std::vector<std::uint32_t> visited;
    const Entity* current = &entity;
    while (current) {
        if (std::find(visited.begin(), visited.end(), current->id) != visited.end()) {
            break; // 循環を検出したらそこで打ち切る
        }
        visited.push_back(current->id);
        locals.push_back(Core::Mat4ComposeTRS(current->transform.position,
                                              current->transform.rotation,
                                              current->transform.scale));
        if (current->parentId == 0) {
            break;
        }
        current = FindEntity(current->parentId);
    }
    Core::Mat4 world = Core::Mat4Identity();
    for (auto it = locals.rbegin(); it != locals.rend(); ++it) {
        world = Core::Mat4Multiply(*it, world);
    }
    return world;
}

Core::Vec3 Scene::GetWorldPosition(const Entity& entity) const {
    const Core::Mat4 world = GetWorldMatrix(entity);
    return {world.m[3][0], world.m[3][1], world.m[3][2]};
}

void Scene::SetWorldPosition(Entity& entity, Core::Vec3 worldPosition) {
    if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y) ||
        !std::isfinite(worldPosition.z)) {
        return; // 非有限の座標は無視する（NaN伝播の防止）
    }
    if (const Entity* parent = FindEntity(entity.parentId)) {
        entity.transform.position =
            Core::Mat4TransformPoint(Core::Mat4Inverse(GetWorldMatrix(*parent)), worldPosition);
    } else {
        entity.transform.position = worldPosition;
    }
}

bool Scene::IsDescendantOf(std::uint32_t id, std::uint32_t ancestorId) const {
    const Entity* current = FindEntity(id);
    // 循環した親子関係（手書きJSON等）でも無限ループにならないよう、
    // 辿る回数をエンティティ数で打ち切る。
    std::size_t remaining = m_entities.size() + 1;
    while (current && current->parentId != 0 && remaining > 0) {
        if (current->parentId == ancestorId) {
            return true;
        }
        current = FindEntity(current->parentId);
        --remaining;
    }
    return false;
}

bool Scene::ReparentEntities(const std::vector<std::uint32_t>& ids, std::uint32_t newParentId,
                             std::uint32_t insertBeforeId) {
    // ID→一覧位置の対応表を先に作り、線形探索を減らす
    // （大きなシーンでも対象数×一覧長の走査にならないようにする）。
    std::unordered_map<std::uint32_t, std::size_t> indexById;
    indexById.reserve(m_entities.size());
    for (std::size_t i = 0; i < m_entities.size(); ++i) {
        indexById.emplace(m_entities[i].id, i);
    }
    const auto findEntity = [this, &indexById](std::uint32_t id) -> Entity* {
        const auto it = indexById.find(id);
        return it == indexById.end() ? nullptr : &m_entities[it->second];
    };
    const std::unordered_set<std::uint32_t> requested(ids.begin(), ids.end());

    // 動かす対象を決める。存在しないIDは除き、祖先と子孫が混ざる場合は
    // 祖先だけを対象にする（子孫は親と一緒に付いてくるため二重に動かさない）。
    // 対象の相対順序はエンティティ一覧の順に揃える（複数移動でも並びが崩れない）。
    std::vector<std::uint32_t> roots;
    for (const Entity& entity : m_entities) {
        if (requested.find(entity.id) == requested.end()) {
            continue;
        }
        bool hasRequestedAncestor = false;
        for (std::uint32_t id : ids) {
            if (id != entity.id && IsDescendantOf(entity.id, id)) {
                hasRequestedAncestor = true;
                break;
            }
        }
        if (!hasRequestedAncestor) {
            roots.push_back(entity.id);
        }
    }
    if (roots.empty()) {
        return false;
    }
    const std::unordered_set<std::uint32_t> rootSet(roots.begin(), roots.end());
    const auto isRoot = [&rootSet](std::uint32_t id) {
        return rootSet.find(id) != rootSet.end();
    };

    // 移動先の検証。親は存在するかルート（0）で、対象自身やその子孫では
    // あってはならない（循環防止）。挿入位置はその親の子でなければならない。
    if (newParentId != 0 && !findEntity(newParentId)) {
        return false;
    }
    for (std::uint32_t root : roots) {
        if (newParentId == root || IsDescendantOf(newParentId, root)) {
            return false;
        }
    }
    if (insertBeforeId != 0) {
        const Entity* before = findEntity(insertBeforeId);
        if (!before || before->parentId != newParentId || isRoot(insertBeforeId)) {
            return false;
        }
    }

    // プレハブ境界の検証（Hierarchy側の判定と同一条件をSceneでも守る）。
    // インスタンス内部のエンティティの抜き取り、ネストしたインスタンス
    // ルートの抜き取り、外部エンティティのインスタンス内部への子化を拒否する。
    // 直接呼び出しでもApply/Revertで壊れる移動を通さないための防御。
    for (std::uint32_t root : roots) {
        const std::uint32_t prefabRootId = FindPrefabInstanceRoot(root);
        if (prefabRootId != 0 && prefabRootId != root) {
            return false; // インスタンス内部
        }
        if (prefabRootId == root) {
            // ルート自身がインスタンスルートでも、祖先に別のインスタンスが
            // あればネストしたルートであり、抜き取ると外側が壊れる。
            const Entity* entity = findEntity(root);
            if (entity && entity->parentId != 0 &&
                FindPrefabInstanceRoot(entity->parentId) != 0) {
                return false;
            }
        }
    }
    if (newParentId != 0 && FindPrefabInstanceRoot(newParentId) != 0) {
        return false; // 移動先の親がインスタンス内部（ルート直下も内部）
    }

    // 変化があるか先に判定する。移動先の親の子どもの並びが変わらず、
    // 全対象が既にその親の子なら何もしない（変換の再計算による
    // わずかなずれも避ける）。
    std::vector<std::uint32_t> currentSiblings;
    for (const Entity& entity : m_entities) {
        if (entity.parentId == newParentId) {
            currentSiblings.push_back(entity.id);
        }
    }
    std::vector<std::uint32_t> nextSiblings;
    for (std::uint32_t id : currentSiblings) {
        if (!isRoot(id)) {
            nextSiblings.push_back(id);
        }
    }
    std::size_t insertIndex = nextSiblings.size();
    if (insertBeforeId != 0) {
        for (std::size_t i = 0; i < nextSiblings.size(); ++i) {
            if (nextSiblings[i] == insertBeforeId) {
                insertIndex = i;
                break;
            }
        }
    }
    nextSiblings.insert(nextSiblings.begin() + static_cast<std::ptrdiff_t>(insertIndex),
                        roots.begin(), roots.end());
    bool parentChanges = false;
    for (std::uint32_t root : roots) {
        if (findEntity(root)->parentId != newParentId) {
            parentChanges = true;
            break;
        }
    }
    if (!parentChanges && nextSiblings == currentSiblings) {
        return false;
    }

    // 親が変わる対象は、移動前のワールド変換を保つようローカル変換を
    // 再計算する。移動先の親は対象の子孫ではないため、そのワールド変換は
    // 移動の影響を受けない。計算は全て変更前に済ませる。
    struct PendingTransform {
        std::uint32_t id = 0;
        TransformComponent transform;
    };
    std::vector<PendingTransform> pendingTransforms;
    if (parentChanges) {
        Core::Mat4 parentWorld = Core::Mat4Identity();
        if (const Entity* parent = findEntity(newParentId)) {
            parentWorld = GetWorldMatrix(*parent);
        }
        // 親のワールド変換の条件を調べる。いずれかの軸が潰れている場合と、
        // 正規化行列式（行列式÷行長積。1で直交、0で潰れ）が極端に小さい
        // 場合は逆行列が不安定なため、直交化したフレームで近似する。
        const Core::Vec3 parentRows[3] = {
            {parentWorld.m[0][0], parentWorld.m[0][1], parentWorld.m[0][2]},
            {parentWorld.m[1][0], parentWorld.m[1][1], parentWorld.m[1][2]},
            {parentWorld.m[2][0], parentWorld.m[2][1], parentWorld.m[2][2]}};
        const float parentLengths[3] = {parentRows[0].Length(), parentRows[1].Length(),
                                        parentRows[2].Length()};
        const float lengthProduct = parentLengths[0] * parentLengths[1] * parentLengths[2];
        const float parentDet =
            Core::Vec3Dot(parentRows[0], Core::Vec3Cross(parentRows[1], parentRows[2]));
        const float normalizedDet =
            lengthProduct > 0.0f ? std::fabs(parentDet) / lengthProduct : 0.0f;
        const bool parentCollapsed = parentLengths[0] < 1e-6f || parentLengths[1] < 1e-6f ||
                                     parentLengths[2] < 1e-6f;
        // 軸は潰れていないのに正規化行列式が極端に小さい親（せん断の累積）は
        // 条件が悪く、その下のTRS表現は浮動小数点誤差で往復のたびに発散する。
        // 潰れた親（フォールバックで扱える）とは区別し、移動自体を失敗させる。
        constexpr float kMinNormalizedDet = 0.01f;
        if (!parentCollapsed && normalizedDet < kMinNormalizedDet) {
            return false;
        }
        const bool parentSingular = parentCollapsed;
        const Core::Mat4 inverseParentWorld = Core::Mat4Inverse(parentWorld);

        // 潰れた親向けの近似に使う、親ワールドを直交化したフレーム。
        // 位置はこのフレームで変換し、潰れた軸成分だけ落とす（表現可能な
        // 位置が跳ばない）。回転は親回転の逆を掛けて取り出す。
        Core::Vec3 parentPosition{};
        Core::Vec3 parentRotation{};
        Core::Vec3 parentScale{};
        Core::Mat4DecomposeTRS(parentWorld, parentPosition, parentRotation, parentScale);
        const Core::Mat4 parentRotationMatrix =
            Core::Mat4ComposeTRS({}, parentRotation, {1.0f, 1.0f, 1.0f});
        Core::Mat4 parentRotationInverse = Core::Mat4Identity();
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                parentRotationInverse.m[i][j] = parentRotationMatrix.m[j][i];
            }
        }

        for (std::uint32_t root : roots) {
            const Entity* entity = findEntity(root);
            if (entity->parentId == newParentId) {
                continue; // 親が変わらない対象の変換は触らない
            }
            const Core::Mat4 world = GetWorldMatrix(*entity);
            TransformComponent local;
            if (!parentSingular) {
                // ローカル = ワールド × 親ワールドの逆行列（行ベクトル方式）。
                // せん断を含む場合は分解で位置と回転を優先し、拡縮は近似になる。
                const Core::Mat4 localMatrix = Core::Mat4Multiply(world, inverseParentWorld);
                Core::Mat4DecomposeTRS(localMatrix, local.position, local.rotation, local.scale);
            } else {
                Core::Vec3 worldPosition{};
                Core::Vec3 worldRotation{};
                Core::Vec3 worldScale{};
                Core::Mat4DecomposeTRS(world, worldPosition, worldRotation, worldScale);
                // 位置: 親の直交フレームへ射影し、潰れた軸成分は落とす。
                const Core::Vec3 delta = worldPosition - parentPosition;
                const float frameComponents[3] = {
                    Core::Vec3Dot(delta, {parentRotationMatrix.m[0][0],
                                          parentRotationMatrix.m[0][1],
                                          parentRotationMatrix.m[0][2]}),
                    Core::Vec3Dot(delta, {parentRotationMatrix.m[1][0],
                                          parentRotationMatrix.m[1][1],
                                          parentRotationMatrix.m[1][2]}),
                    Core::Vec3Dot(delta, {parentRotationMatrix.m[2][0],
                                          parentRotationMatrix.m[2][1],
                                          parentRotationMatrix.m[2][2]})};
                const float parentScales[3] = {parentScale.x, parentScale.y, parentScale.z};
                float localPosition[3];
                for (int i = 0; i < 3; ++i) {
                    localPosition[i] = std::fabs(parentScales[i]) > 1e-6f
                                           ? frameComponents[i] / parentScales[i]
                                           : 0.0f;
                }
                local.position = {localPosition[0], localPosition[1], localPosition[2]};
                // 回転: ワールド回転 × 親回転の逆（転置）。
                const Core::Mat4 worldRotationMatrix =
                    Core::Mat4ComposeTRS({}, worldRotation, {1.0f, 1.0f, 1.0f});
                const Core::Mat4 localRotationMatrix =
                    Core::Mat4Multiply(worldRotationMatrix, parentRotationInverse);
                Core::Vec3 ignoredPosition{};
                Core::Vec3 ignoredScale{};
                Core::Mat4DecomposeTRS(localRotationMatrix, ignoredPosition, local.rotation,
                                       ignoredScale);
                local.scale = {parentScale.x != 0.0f ? worldScale.x / parentScale.x
                                                      : worldScale.x,
                               parentScale.y != 0.0f ? worldScale.y / parentScale.y
                                                      : worldScale.y,
                               parentScale.z != 0.0f ? worldScale.z / parentScale.z
                                                      : worldScale.z};
            }
            pendingTransforms.push_back(PendingTransform{root, local});
        }
        // 計算結果に非有限値が混ざったら、シーンを変更せず失敗させる
        // （NaNを保存すると0化されて情報が失われるため、ここで止める）。
        for (const PendingTransform& pending : pendingTransforms) {
            const TransformComponent& t = pending.transform;
            const float values[] = {t.position.x, t.position.y, t.position.z, t.rotation.x,
                                    t.rotation.y, t.rotation.z, t.scale.x,    t.scale.y,
                                    t.scale.z};
            for (float value : values) {
                if (!std::isfinite(value)) {
                    return false;
                }
            }
        }
    }

    // 親と変換を適用する。
    for (std::uint32_t root : roots) {
        findEntity(root)->parentId = newParentId;
    }
    for (const PendingTransform& pending : pendingTransforms) {
        findEntity(pending.id)->transform = pending.transform;
    }

    // 兄弟順を反映する。対象のエントリを一覧から抜き、挿入位置へ入れる
    // （子孫のエントリは動かさない。兄弟順は同じ親同士の相対順で決まる）。
    std::vector<Entity> moved;
    std::vector<Entity> remaining;
    for (Entity& entity : m_entities) {
        if (isRoot(entity.id)) {
            moved.push_back(std::move(entity));
        } else {
            remaining.push_back(std::move(entity));
        }
    }
    std::size_t vectorInsertIndex = remaining.size();
    if (insertBeforeId != 0) {
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            if (remaining[i].id == insertBeforeId) {
                vectorInsertIndex = i;
                break;
            }
        }
    } else {
        // 末尾指定の場合は、その親の最後の子どもの直後へ入れる
        // （子どもがいなければ一覧の末尾）。
        for (std::size_t i = remaining.size(); i > 0; --i) {
            if (remaining[i - 1].parentId == newParentId) {
                vectorInsertIndex = i;
                break;
            }
        }
    }
    remaining.insert(remaining.begin() + static_cast<std::ptrdiff_t>(vectorInsertIndex),
                     std::make_move_iterator(moved.begin()),
                     std::make_move_iterator(moved.end()));
    m_entities = std::move(remaining);
    return true;
}

// ライトとメインカメラの選択はエンティティ一覧の順序ではなくID順（最小ID優先）
// で決める。Hierarchyの並び替えで一覧順が変わっても見た目が変わらないように
// するため。通常のシーンでは作成順＝ID順のため、従来の選択結果と同一になる。
const Entity* Scene::FindMainCamera() const {
    const Entity* best = nullptr;
    for (const Entity& entity : m_entities) {
        if (entity.camera && entity.camera->isMain &&
            (!best || entity.id < best->id)) {
            best = &entity;
        }
    }
    return best;
}

const Entity* Scene::FindLight() const {
    const Entity* best = nullptr;
    for (const Entity& entity : m_entities) {
        if (entity.light && (!best || entity.id < best->id)) {
            best = &entity;
        }
    }
    return best;
}

const Entity* Scene::FindDirectionalLight() const {
    const Entity* best = nullptr;
    for (const Entity& entity : m_entities) {
        if (entity.light && entity.light->type == LightType::Directional &&
            (!best || entity.id < best->id)) {
            best = &entity;
        }
    }
    return best;
}

const Entity* Scene::FindShadowLight() const {
    const Entity* best = nullptr;
    for (const Entity& entity : m_entities) {
        if (entity.light && entity.light->type == LightType::Directional &&
            entity.light->castShadow && (!best || entity.id < best->id)) {
            best = &entity;
        }
    }
    return best;
}

bool Scene::GetMainCameraProjection(float aspect, Core::Mat4& outView,
                                    Core::Mat4& outProjection) const {
    if (!std::isfinite(aspect) || aspect <= 0.0f) {
        return false;
    }
    const Entity* mainCamera = FindMainCamera();
    if (!mainCamera) {
        return false;
    }
    const Core::Mat4 world = GetWorldMatrix(*mainCamera);
    const Core::Vec3 position{world.m[3][0], world.m[3][1], world.m[3][2]};
    const Core::Vec3 forward =
        Core::Mat4TransformDirection(world, {0.0f, 0.0f, 1.0f}).Normalized();
    const Core::Vec3 up =
        Core::Mat4TransformDirection(world, {0.0f, 1.0f, 0.0f}).Normalized();
    outView = Core::Mat4LookAtLH(position, position + forward, up);
    // 非有限・範囲外のカメラ値でも投影行列が壊れないよう、ここでも丸める
    // （読み込み時の丸めに加え、コードから直接設定された場合の保険）。
    if (mainCamera->camera->orthographic) {
        float halfHeight = mainCamera->camera->orthoHalfHeight;
        if (!std::isfinite(halfHeight)) {
            halfHeight = 5.0f;
        }
        halfHeight = std::clamp(halfHeight, 0.01f, 100000.0f);
        outProjection = Core::Mat4OrthographicLH(halfHeight * 2.0f * aspect, halfHeight * 2.0f,
                                                 0.1f, 200.0f);
    } else {
        float fovY = mainCamera->camera->fovY;
        if (!std::isfinite(fovY)) {
            fovY = 1.0471975f;
        }
        fovY = std::clamp(fovY, 0.01f, 3.10f);
        outProjection = Core::Mat4PerspectiveFovLH(fovY, aspect, 0.1f, 200.0f);
    }
    return true;
}

void Scene::Update(float deltaTime) {
    // 非有限のdtで回転へNaNを伝播させない（物理側と同じ扱い）。
    if (!std::isfinite(deltaTime) || deltaTime < 0.0f) {
        return;
    }
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    for (Entity& entity : m_entities) {
        if (entity.rotator) {
            entity.transform.rotation.x += entity.rotator->degreesPerSecond.x * kDegToRad * deltaTime;
            entity.transform.rotation.y += entity.rotator->degreesPerSecond.y * kDegToRad * deltaTime;
            entity.transform.rotation.z += entity.rotator->degreesPerSecond.z * kDegToRad * deltaTime;
        }
    }
    StepPhysics(deltaTime);
}

namespace {

// 物理用のワールド空間コライダ。
struct WorldCollider {
    Entity* entity = nullptr;
    Entity* body = nullptr; // 自分または祖先のRigidbody所有者（押し戻し先）
    std::size_t entityIndex = 0; // PhysicsWorldCache 上の位置
    Core::Vec3 center{};
    Core::Vec3 halfExtents{}; // Box用
    float radius = 0.0f;      // Sphere用
    bool isSphere = false;
    bool isTrigger = false;
    bool isDynamic = false;   // bodyあり、または物理外で移動した（キネマティック）
    bool isValid = true;      // 非有限値を含む場合は判定から外す
};

bool IsFiniteVec3(Core::Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// 物理ステップ内のワールド行列キャッシュ。
// GetWorldMatrix は親を辿るたびに線形探索するため、深い階層では
// コライダ数×深さ×エンティティ数の計算になる。対応表とメモ化で
// 全エンティティ分を線形時間に収める。計算結果は GetWorldMatrix と
// 同じ合成順序（ローカル×親ワールド）で求める。
// エンティティの追加・削除がない物理ステップ内でのみ使う。
struct PhysicsWorldCache {
    Scene* scene = nullptr;
    std::unordered_map<std::uint32_t, std::size_t> indexById;
    std::vector<std::vector<std::size_t>> children; // エンティティ位置ごとの子位置列
    std::vector<Core::Mat4> worlds;
    std::vector<char> computed;

    void Build(Scene& targetScene) {
        scene = &targetScene;
        std::vector<Entity>& entities = scene->GetEntities();
        indexById.clear();
        indexById.reserve(entities.size());
        children.assign(entities.size(), {});
        worlds.assign(entities.size(), Core::Mat4Identity());
        computed.assign(entities.size(), 0);
        for (std::size_t i = 0; i < entities.size(); ++i) {
            indexById.emplace(entities[i].id, i);
        }
        for (std::size_t i = 0; i < entities.size(); ++i) {
            const auto it = indexById.find(entities[i].parentId);
            if (entities[i].parentId != 0 && it != indexById.end()) {
                children[it->second].push_back(i);
            }
        }
    }

    std::size_t IndexOf(const Entity& entity) const {
        const auto it = indexById.find(entity.id);
        return it != indexById.end() ? it->second : entitiesSize();
    }
    std::size_t entitiesSize() const { return worlds.size(); }

    // ワールド行列（メモ化）。循環した親子関係では GetWorldMatrix の
    // 「繰り返しで打ち切る」結果と一致させるため、その都度計算する。
    Core::Mat4 World(std::size_t index) {
        if (computed[index] != 0) {
            return worlds[index];
        }
        std::vector<Entity>& entities = scene->GetEntities();
        std::vector<std::size_t> path;
        std::unordered_set<std::size_t> pathSet;
        std::size_t cursor = index;
        bool cyclic = false;
        while (computed[cursor] == 0) {
            if (!pathSet.insert(cursor).second) {
                cyclic = true;
                break;
            }
            path.push_back(cursor);
            const std::uint32_t parentId = entities[cursor].parentId;
            if (parentId == 0) {
                break;
            }
            const auto it = indexById.find(parentId);
            if (it == indexById.end()) {
                break;
            }
            cursor = it->second;
        }
        if (cyclic) {
            return scene->GetWorldMatrix(entities[index]);
        }
        // 経路の末尾（ルート側）から順に合成してメモ化する。
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            const Entity& entity = entities[*it];
            Core::Mat4 world = Core::Mat4ComposeTRS(entity.transform.position,
                                                    entity.transform.rotation,
                                                    entity.transform.scale);
            const auto parentIt = indexById.find(entity.parentId);
            if (entity.parentId != 0 && parentIt != indexById.end()) {
                world = Core::Mat4Multiply(world, worlds[parentIt->second]);
            }
            worlds[*it] = world;
            computed[*it] = 1;
        }
        return worlds[index];
    }

    Core::Vec3 WorldPosition(std::size_t index) {
        const Core::Mat4 world = World(index);
        return {world.m[3][0], world.m[3][1], world.m[3][2]};
    }

    void InvalidateSubtree(std::size_t index) {
        std::vector<std::size_t> stack{index};
        while (!stack.empty()) {
            const std::size_t current = stack.back();
            stack.pop_back();
            computed[current] = 0;
            for (std::size_t child : children[current]) {
                stack.push_back(child);
            }
        }
    }

    // Scene::SetWorldPosition と同じ変換をキャッシュ経由で行い、
    // 動いたサブツリーのメモ化を捨てる。
    void SetWorldPosition(std::size_t index, Core::Vec3 worldPosition) {
        if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y) ||
            !std::isfinite(worldPosition.z)) {
            return;
        }
        Entity& entity = scene->GetEntities()[index];
        const auto parentIt = indexById.find(entity.parentId);
        if (entity.parentId != 0 && parentIt != indexById.end()) {
            entity.transform.position = Core::Mat4TransformPoint(
                Core::Mat4Inverse(World(parentIt->second)), worldPosition);
        } else {
            entity.transform.position = worldPosition;
        }
        InvalidateSubtree(index);
    }

    // 自分または祖先のうち、Rigidbodyを持つ最も近いエンティティの位置。
    // 見つからなければ entitiesSize() を返す。
    std::size_t FindBodyIndex(std::size_t index) {
        std::vector<Entity>& entities = scene->GetEntities();
        std::unordered_set<std::size_t> visited;
        std::size_t cursor = index;
        while (visited.insert(cursor).second) {
            if (entities[cursor].rigidbody) {
                return cursor;
            }
            const std::uint32_t parentId = entities[cursor].parentId;
            if (parentId == 0) {
                break;
            }
            const auto it = indexById.find(parentId);
            if (it == indexById.end()) {
                break;
            }
            cursor = it->second;
        }
        return entitiesSize();
    }
};

// コライダのワールド空間形状（物理とレイキャストで共通）。
struct ColliderGeometry {
    Core::Vec3 center{};
    Core::Vec3 halfExtents{}; // Box用（回転を含めた真のAABBの半幅）
    float radius = 0.0f;      // Sphere用
    bool isSphere = false;
    bool isValid = true; // 非有限値を含む場合は判定から外す
};

ColliderGeometry ComputeColliderGeometry(const Entity& entity, const Core::Mat4& world) {
    ColliderGeometry result;
    result.center = Core::Mat4TransformPoint(world, entity.collider->offset);
    const Core::Vec3 scale{
        Core::Vec3{world.m[0][0], world.m[0][1], world.m[0][2]}.Length(),
        Core::Vec3{world.m[1][0], world.m[1][1], world.m[1][2]}.Length(),
        Core::Vec3{world.m[2][0], world.m[2][1], world.m[2][2]}.Length(),
    };
    result.isSphere = entity.collider->shape == ColliderShape::Sphere;
    // 回転と非一様スケールを含めた真のAABB（|回転×スケール| × 半幅）。
    // 負の大きさ（Inspector直接入力等）は0として扱う。負のままでは
    // 半幅が負になり、判定ごとに食い違う挙動になるため。
    const Core::Vec3 half{std::max(entity.collider->size.x, 0.0f) * 0.5f,
                          std::max(entity.collider->size.y, 0.0f) * 0.5f,
                          std::max(entity.collider->size.z, 0.0f) * 0.5f};
    result.halfExtents = {
        half.x * std::abs(world.m[0][0]) + half.y * std::abs(world.m[1][0]) +
            half.z * std::abs(world.m[2][0]),
        half.x * std::abs(world.m[0][1]) + half.y * std::abs(world.m[1][1]) +
            half.z * std::abs(world.m[2][1]),
        half.x * std::abs(world.m[0][2]) + half.y * std::abs(world.m[1][2]) +
            half.z * std::abs(world.m[2][2]),
    };
    result.radius =
        std::max(entity.collider->radius, 0.0f) * std::max({scale.x, scale.y, scale.z});
    result.isValid = IsFiniteVec3(result.center) && IsFiniteVec3(result.halfExtents) &&
                     std::isfinite(result.radius);
    return result;
}

WorldCollider MakeWorldCollider(PhysicsWorldCache& cache, std::size_t entityIndex,
                                const std::set<std::uint32_t>& movedIds) {
    Entity& entity = cache.scene->GetEntities()[entityIndex];
    WorldCollider result;
    result.entity = &entity;
    result.entityIndex = entityIndex;
    const std::size_t bodyIndex = cache.FindBodyIndex(entityIndex);
    result.body = bodyIndex < cache.entitiesSize()
                      ? &cache.scene->GetEntities()[bodyIndex]
                      : nullptr;
    const ColliderGeometry geometry = ComputeColliderGeometry(entity, cache.World(entityIndex));
    result.center = geometry.center;
    result.halfExtents = geometry.halfExtents;
    result.radius = geometry.radius;
    result.isSphere = geometry.isSphere;
    result.isValid = geometry.isValid;
    result.isTrigger = entity.collider->isTrigger;
    // Rigidbodyがなくても、物理外（スクリプト等）で動いたコライダは解決対象にする。
    // 移動判定はステップ開始時に一度だけ行う（解決で戻された位置で判定が消えないように）。
    result.isDynamic = result.body != nullptr || movedIds.count(entity.id) != 0;
    return result;
}

float ComponentAt(Core::Vec3 v, int axis) {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

Core::Vec3 AxisVector(int axis, float sign) {
    Core::Vec3 result{};
    if (axis == 0) result.x = sign;
    if (axis == 1) result.y = sign;
    if (axis == 2) result.z = sign;
    return result;
}

// 球aと球b。normal は a を押し出す向き。
bool CollideSphereSphere(const WorldCollider& a, const WorldCollider& b, Core::Vec3& normal,
                         float& penetration, float slack) {
    const Core::Vec3 delta = a.center - b.center;
    const float distance = delta.Length();
    const float radiusSum = a.radius + b.radius;
    if (distance >= radiusSum + slack) {
        return false;
    }
    normal = distance > 1e-6f ? delta * (1.0f / distance) : Core::Vec3{0.0f, 1.0f, 0.0f};
    penetration = radiusSum - distance;
    return true;
}

// ボックスaとボックスb（軸平行）。normal は a を押し出す向き。
bool CollideBoxBox(const WorldCollider& a, const WorldCollider& b, Core::Vec3& normal,
                   float& penetration, float slack) {
    const Core::Vec3 delta = a.center - b.center;
    float minOverlap = 1e9f;
    int minAxis = 1;
    for (int axis = 0; axis < 3; ++axis) {
        const float overlap = ComponentAt(a.halfExtents, axis) +
                              ComponentAt(b.halfExtents, axis) -
                              std::abs(ComponentAt(delta, axis));
        if (overlap <= -slack) {
            return false;
        }
        if (overlap < minOverlap) {
            minOverlap = overlap;
            minAxis = axis;
        }
    }
    const float sign = ComponentAt(delta, minAxis) >= 0.0f ? 1.0f : -1.0f;
    normal = AxisVector(minAxis, sign);
    penetration = minOverlap;
    return true;
}

// 球とボックス。normal は球を押し出す向き。
bool CollideSphereBox(const WorldCollider& sphere, const WorldCollider& box, Core::Vec3& normal,
                      float& penetration, float slack) {
    const Core::Vec3 boxMin = box.center - box.halfExtents;
    const Core::Vec3 boxMax = box.center + box.halfExtents;
    const Core::Vec3 closest{std::clamp(sphere.center.x, boxMin.x, boxMax.x),
                             std::clamp(sphere.center.y, boxMin.y, boxMax.y),
                             std::clamp(sphere.center.z, boxMin.z, boxMax.z)};
    const Core::Vec3 delta = sphere.center - closest;
    const float distance = delta.Length();
    if (distance > 1e-6f) {
        if (distance >= sphere.radius + slack) {
            return false;
        }
        normal = delta * (1.0f / distance);
        penetration = sphere.radius - distance;
        return true;
    }
    // 球の中心がボックス内部にある場合は、最も近い面から押し出す。
    const Core::Vec3 offset = sphere.center - box.center;
    float minDistance = 1e9f;
    int minAxis = 1;
    for (int axis = 0; axis < 3; ++axis) {
        const float faceDistance =
            ComponentAt(box.halfExtents, axis) - std::abs(ComponentAt(offset, axis));
        if (faceDistance < minDistance) {
            minDistance = faceDistance;
            minAxis = axis;
        }
    }
    const float sign = ComponentAt(offset, minAxis) >= 0.0f ? 1.0f : -1.0f;
    normal = AxisVector(minAxis, sign);
    penetration = minDistance + sphere.radius;
    return true;
}

// aとbの衝突。normal は a を押し出す向き。
bool ComputeCollision(const WorldCollider& a, const WorldCollider& b, Core::Vec3& normal,
                      float& penetration, float slack = 0.0f) {
    if (!a.isValid || !b.isValid) {
        return false;
    }
    if (a.isSphere && b.isSphere) {
        return CollideSphereSphere(a, b, normal, penetration, slack);
    }
    if (!a.isSphere && !b.isSphere) {
        return CollideBoxBox(a, b, normal, penetration, slack);
    }
    if (a.isSphere) {
        return CollideSphereBox(a, b, normal, penetration, slack);
    }
    const bool hit = CollideSphereBox(b, a, normal, penetration, slack);
    normal = normal * -1.0f;
    return hit;
}

// 衝突しうるペアの候補をX軸の区間重なりで絞る（ブロードフェーズ）。
// ComputeCollision が真になりうるペアはX区間が重なるため、候補から
// 漏れることはない。候補は (i, j) の辞書順に並べ直すので、解決の
// 適用順序は全ペア走査と同一になる。slack は接触判定の余裕分。
std::vector<std::pair<std::size_t, std::size_t>> CandidatePairs(
    const std::vector<WorldCollider>& colliders, float slack) {
    struct Interval {
        float minX = 0.0f;
        float maxX = 0.0f;
        std::size_t index = 0;
    };
    std::vector<Interval> intervals;
    intervals.reserve(colliders.size());
    for (std::size_t i = 0; i < colliders.size(); ++i) {
        const WorldCollider& collider = colliders[i];
        if (!collider.isValid) {
            continue; // ComputeCollision が常に偽になるため候補に入れない
        }
        const float extentX = collider.isSphere ? collider.radius : collider.halfExtents.x;
        intervals.push_back(
            Interval{collider.center.x - extentX, collider.center.x + extentX, i});
    }
    std::sort(intervals.begin(), intervals.end(),
              [](const Interval& a, const Interval& b) { return a.minX < b.minX; });
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    std::vector<Interval> active;
    for (const Interval& current : intervals) {
        std::erase_if(active, [&current, slack](const Interval& other) {
            return other.maxX + slack < current.minX;
        });
        for (const Interval& other : active) {
            pairs.emplace_back(std::min(other.index, current.index),
                               std::max(other.index, current.index));
        }
        active.push_back(current);
    }
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    return pairs;
}

void ApplyVelocityResponse(Entity& entity, Core::Vec3 outwardNormal) {
    if (!entity.rigidbody) {
        return;
    }
    Core::Vec3& velocity = entity.rigidbody->velocity;
    const float vn = Core::Vec3Dot(velocity, outwardNormal);
    if (vn < 0.0f) {
        velocity = velocity - outwardNormal * ((1.0f + entity.rigidbody->bounciness) * vn);
    }
}

// レイとAABBの交差（スラブ法）。direction は正規化済み前提。
// 交点距離と面法線を返す。始点が内部にある場合はヒットしない
// （内部から表面までの距離が定まらず、足IKが誤った高さへ引き上げられるため。
// UnityのPhysics.Raycastと同じ扱い）。
bool RayVsBox(Core::Vec3 origin, Core::Vec3 direction, const ColliderGeometry& box,
              float& outDistance, Core::Vec3& outNormal) {
    // 進入距離の最大値から始点が内部かどうかを判定できるよう、
    // tMin は負の値から始める（内部では全軸の進入距離が負になる）。
    float tMin = -1e30f;
    float tMax = 1e30f;
    int hitAxis = -1;
    float hitSign = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const float o = ComponentAt(origin, axis);
        const float d = ComponentAt(direction, axis);
        const float center = ComponentAt(box.center, axis);
        const float half = ComponentAt(box.halfExtents, axis);
        if (std::abs(d) < 1e-8f) {
            if (o < center - half || o > center + half) {
                return false; // スラブの外を平行に進む
            }
            continue;
        }
        const float inv = 1.0f / d;
        float t1 = (center - half - o) * inv;
        float t2 = (center + half - o) * inv;
        float sign = -1.0f; // 手前面の法線はレイと逆向き
        if (t1 > t2) {
            std::swap(t1, t2);
            sign = 1.0f;
        }
        if (t1 > tMin) {
            tMin = t1;
            hitAxis = axis;
            hitSign = sign;
        }
        tMax = std::min(tMax, t2);
        if (tMin > tMax) {
            return false;
        }
    }
    if (tMax < 0.0f || tMin < 0.0f) {
        return false; // ボックスはレイの後方、または始点が内部
    }
    outDistance = tMin;
    outNormal = hitAxis >= 0 ? AxisVector(hitAxis, hitSign) : Core::Vec3{0.0f, 1.0f, 0.0f};
    return true;
}

// レイと球の交差。direction は正規化済み前提。
bool RayVsSphere(Core::Vec3 origin, Core::Vec3 direction, const ColliderGeometry& sphere,
                 float& outDistance, Core::Vec3& outNormal) {
    const Core::Vec3 toCenter = origin - sphere.center;
    const float b = Core::Vec3Dot(toCenter, direction);
    const float c = Core::Vec3Dot(toCenter, toCenter) - sphere.radius * sphere.radius;
    const float discriminant = b * b - c;
    if (discriminant < 0.0f) {
        return false;
    }
    const float sqrtDisc = std::sqrt(discriminant);
    const float t = -b - sqrtDisc;
    if (t < 0.0f) {
        return false; // 始点が球の内部（Boxと同じくヒットしない）
    }
    outDistance = t;
    const Core::Vec3 point = origin + direction * t;
    outNormal = sphere.radius > 0.0f ? (point - sphere.center) * (1.0f / sphere.radius)
                                      : Core::Vec3{0.0f, 1.0f, 0.0f};
    return true;
}

} // namespace

bool Scene::Raycast(Core::Vec3 origin, Core::Vec3 direction, float maxDistance,
                    std::uint32_t excludeEntityId, RaycastHit& outHit) const {
    // maxDistance の +inf は「無制限」として受け付ける（C# の Physics.Raycast で
    // float.PositiveInfinity を渡す書き方に対応する）。NaN と負値は無効。
    if (!IsFiniteVec3(origin) || !IsFiniteVec3(direction) || std::isnan(maxDistance) ||
        maxDistance < 0.0f) {
        return false;
    }
    if (std::isinf(maxDistance)) {
        maxDistance = 1e30f;
    }
    // 方向ベクトルは最大成分で割ってから正規化する。そのまま長さを取ると
    // 巨大な成分（1e30 等）で二乗が inf になり、微小な成分（1e-30 等）で
    // 0 に潰れて、正規化できる方向でもヒットしなくなるため。
    const float maxComponent = std::max(
        {std::abs(direction.x), std::abs(direction.y), std::abs(direction.z)});
    if (maxComponent <= 0.0f) {
        return false;
    }
    direction = direction * (1.0f / maxComponent);
    const float length = direction.Length();
    if (length <= 0.0f) {
        return false;
    }
    direction = direction * (1.0f / length);

    bool found = false;
    float bestDistance = maxDistance;
    // ワールド行列の計算をこの呼び出し内でキャッシュする。
    // GetWorldMatrix は親を辿るたびに線形探索するため、コライダ数が多いと
    // レイキャスト1回で O(n^2) になってしまう（足IKは毎フレーム複数回呼ぶ）。
    std::unordered_map<std::uint32_t, const Entity*> byId;
    byId.reserve(m_entities.size());
    for (const Entity& entity : m_entities) {
        byId[entity.id] = &entity;
    }
    std::unordered_map<std::uint32_t, Core::Mat4> worldCache;
    const auto worldMatrixOf = [&](const Entity& entity) {
        const auto cached = worldCache.find(entity.id);
        if (cached != worldCache.end()) {
            return cached->second;
        }
        // GetWorldMatrix と同じく、循環した親子関係ではそこで打ち切る。
        std::vector<Core::Mat4> locals;
        std::vector<std::uint32_t> visited;
        const Entity* current = &entity;
        while (current) {
            if (std::find(visited.begin(), visited.end(), current->id) != visited.end()) {
                break;
            }
            visited.push_back(current->id);
            // 無回転の場合は三角関数を含む合成を避ける（地面コライダの大半が該当）。
            const Core::Vec3& rotation = current->transform.rotation;
            if (rotation.x == 0.0f && rotation.y == 0.0f && rotation.z == 0.0f) {
                locals.push_back(Core::Mat4Multiply(
                    Core::Mat4Scaling(current->transform.scale.x, current->transform.scale.y,
                                      current->transform.scale.z),
                    Core::Mat4Translation(current->transform.position.x,
                                          current->transform.position.y,
                                          current->transform.position.z)));
            } else {
                locals.push_back(Core::Mat4ComposeTRS(current->transform.position, rotation,
                                                      current->transform.scale));
            }
            if (current->parentId == 0) {
                break;
            }
            const auto parentIt = byId.find(current->parentId);
            current = parentIt != byId.end() ? parentIt->second : nullptr;
        }
        Core::Mat4 world = Core::Mat4Identity();
        for (auto it = locals.rbegin(); it != locals.rend(); ++it) {
            world = Core::Mat4Multiply(*it, world);
        }
        worldCache[entity.id] = world;
        return world;
    };
    for (const Entity& entity : m_entities) {
        if (!entity.collider || entity.collider->isTrigger) {
            continue;
        }
        if (excludeEntityId != 0 &&
            (entity.id == excludeEntityId || IsDescendantOf(entity.id, excludeEntityId) ||
             IsDescendantOf(excludeEntityId, entity.id))) {
            continue; // 自分（とその子孫・祖先）のコライダは除外する
                      // （物理ルート＋子メッシュ構成で親のコライダへ誤ヒットしないため）
        }
        const ColliderGeometry geometry = ComputeColliderGeometry(entity, worldMatrixOf(entity));
        if (!geometry.isValid) {
            continue;
        }
        float distance = 0.0f;
        Core::Vec3 normal{};
        const bool hit = geometry.isSphere
                             ? RayVsSphere(origin, direction, geometry, distance, normal)
                             : RayVsBox(origin, direction, geometry, distance, normal);
        if (!hit || distance > bestDistance) {
            continue;
        }
        bestDistance = distance;
        outHit.point = origin + direction * distance;
        outHit.normal = normal;
        outHit.distance = distance;
        outHit.entityId = entity.id;
        found = true;
    }
    return found;
}

void Scene::StepPhysics(float deltaTime) {
    m_collisionEvents.clear();
    if (deltaTime <= 0.0f || !std::isfinite(deltaTime)) {
        return;
    }
    // 物理外で移動したコライダ（スクリプトの move 等）をステップ開始時に検出する。
    // 初回ステップ（前回位置なし）は基準作りとして移動扱いにしない。
    m_stepMovedIds.clear();
    PhysicsWorldCache cache;
    cache.Build(*this);
    if (!m_prevColliderCenters.empty()) {
        for (std::size_t i = 0; i < m_entities.size(); ++i) {
            Entity& entity = m_entities[i];
            if (!entity.collider) {
                continue;
            }
            const Core::Vec3 center =
                Core::Mat4TransformPoint(cache.World(i), entity.collider->offset);
            const auto it = m_prevColliderCenters.find(entity.id);
            if (it == m_prevColliderCenters.end() ||
                (center - it->second).Length() > 1e-6f) {
                m_stepMovedIds.insert(entity.id);
            }
        }
    }
    // 高速で動く物体が薄い壁をすり抜けないよう、速度とコライダ寸法から分割数を決める。
    float maxSpeed = 0.0f;
    for (const Entity& entity : m_entities) {
        if (entity.rigidbody && IsFiniteVec3(entity.rigidbody->velocity)) {
            maxSpeed = std::max(maxSpeed, entity.rigidbody->velocity.Length());
        }
    }
    float minExtent = 1.0f;
    for (std::size_t i = 0; i < m_entities.size(); ++i) {
        if (m_entities[i].collider) {
            const WorldCollider collider = MakeWorldCollider(cache, i, m_stepMovedIds);
            const float extent = collider.isSphere
                                     ? collider.radius
                                     : std::min({collider.halfExtents.x, collider.halfExtents.y,
                                                 collider.halfExtents.z});
            if (std::isfinite(extent) && extent > 0.0f) {
                minExtent = std::min(minExtent, extent);
            }
        }
    }
    const int baselineSubsteps =
        std::clamp(static_cast<int>(std::ceil(deltaTime * 240.0f)), 1, 64);
    const int speedSubsteps = std::clamp(
        static_cast<int>(std::ceil(maxSpeed * deltaTime / std::max(0.05f, minExtent * 0.5f))),
        1, 64);
    const int substeps = std::max(baselineSubsteps, speedSubsteps);
    const float subDeltaTime = deltaTime / static_cast<float>(substeps);

    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> seenPairs;
    for (int substep = 0; substep < substeps; ++substep) {
        StepPhysicsSubstep(subDeltaTime, seenPairs);
    }

    // 解決後の最終状態で接触集合を作り直し、前ステップとの差分で接触開始を通知する。
    // （解決で生じた接触や、ちょうど触れた状態の接触を取りこぼさないため）
    PhysicsWorldCache finalCache;
    finalCache.Build(*this);
    std::vector<WorldCollider> colliders;
    for (std::size_t i = 0; i < m_entities.size(); ++i) {
        if (m_entities[i].collider) {
            colliders.push_back(MakeWorldCollider(finalCache, i, m_stepMovedIds));
        }
    }
    constexpr float kContactSlack = 0.001f;
    std::set<std::pair<std::uint32_t, std::uint32_t>> finalPairs;
    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> finalPairTriggers;
    for (const auto& [i, j] : CandidatePairs(colliders, kContactSlack)) {
        {
            const WorldCollider& a = colliders[i];
            const WorldCollider& b = colliders[j];
            if (a.body && a.body == b.body) {
                continue; // 同じ剛体の中のコライダ同士は判定しない
            }
            if (!a.isDynamic && !b.isDynamic) {
                continue; // どちらも動いていないペアは接触イベントの対象外
            }
            Core::Vec3 normal;
            float penetration = 0.0f;
            if (!ComputeCollision(a, b, normal, penetration, kContactSlack)) {
                continue;
            }
            const auto key = std::make_pair(std::min(a.entity->id, b.entity->id),
                                            std::max(a.entity->id, b.entity->id));
            finalPairs.insert(key);
            finalPairTriggers[key] = a.isTrigger || b.isTrigger;
        }
    }
    // ステップ中に通過した接触（最終状態では離れている）も1回だけ通知する。
    for (const auto& [key, isTrigger] : seenPairs) {
        if (m_activePairs.count(key) == 0) {
            m_collisionEvents.push_back({key.first, key.second, isTrigger});
        }
    }
    for (const auto& [key, isTrigger] : finalPairTriggers) {
        if (m_activePairs.count(key) == 0 && seenPairs.count(key) == 0) {
            m_collisionEvents.push_back({key.first, key.second, isTrigger});
        }
    }
    m_activePairs = std::move(finalPairs);

    // 次ステップのスクリプト移動検出用に、解決後の中心を控える。
    m_prevColliderCenters.clear();
    for (const WorldCollider& collider : colliders) {
        if (collider.isValid) {
            m_prevColliderCenters[collider.entity->id] = collider.center;
        }
    }
}

void Scene::StepPhysicsSubstep(
    float deltaTime, std::map<std::pair<std::uint32_t, std::uint32_t>, bool>& seenPairs) {
    constexpr float kGravity = -9.8f;

    // ワールド行列はキャッシュ経由で求める（深い階層で線形探索が連鎖しない）。
    PhysicsWorldCache cache;
    cache.Build(*this);

    // 重力と速度で動かす。親子の剛体で重力が二重にならないよう、
    // 開始時点のワールド位置を控えてから「開始位置 + 自分の速度×dt」へ置く。
    std::vector<Core::Vec3> beforePositions;
    beforePositions.reserve(m_entities.size());
    for (std::size_t i = 0; i < m_entities.size(); ++i) {
        beforePositions.push_back(cache.WorldPosition(i));
    }
    for (std::size_t i = 0; i < m_entities.size(); ++i) {
        Entity& entity = m_entities[i];
        if (!entity.rigidbody) {
            continue;
        }
        if (!IsFiniteVec3(entity.rigidbody->velocity)) {
            entity.rigidbody->velocity = {}; // 非有限の速度は止めて回復する
            continue;
        }
        if (entity.rigidbody->useGravity) {
            entity.rigidbody->velocity.y += kGravity * deltaTime;
        }
        cache.SetWorldPosition(i, beforePositions[i] + entity.rigidbody->velocity * deltaTime);
    }

    // 解決を2回繰り返して、角に挟まった場合の押し戻し不足を減らす。
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<WorldCollider> colliders;
        for (std::size_t i = 0; i < m_entities.size(); ++i) {
            if (m_entities[i].collider) {
                colliders.push_back(MakeWorldCollider(cache, i, m_stepMovedIds));
            }
        }
        const auto refreshCenters = [&cache, &colliders](Entity* movedBody) {
            // 押し戻しで動いた剛体とその子孫のコライダ中心を作り直す。
            for (WorldCollider& collider : colliders) {
                if (collider.body == movedBody || collider.entity == movedBody) {
                    collider.center = Core::Mat4TransformPoint(
                        cache.World(collider.entityIndex), collider.entity->collider->offset);
                }
            }
        };
        for (const auto& [i, j] : CandidatePairs(colliders, 0.0f)) {
            {
                WorldCollider& a = colliders[i];
                WorldCollider& b = colliders[j];
                if (a.body && a.body == b.body) {
                    continue; // 同じ剛体の中のコライダ同士は判定しない
                }
                if (!a.isDynamic && !b.isDynamic) {
                    continue; // 静的同士は判定不要
                }
                Core::Vec3 normal;
                float penetration = 0.0f;
                if (!ComputeCollision(a, b, normal, penetration)) {
                    continue;
                }
                const bool triggerPair = a.isTrigger || b.isTrigger;
                if (pass == 0) {
                    const auto key = std::make_pair(std::min(a.entity->id, b.entity->id),
                                                    std::max(a.entity->id, b.entity->id));
                    seenPairs[key] = triggerPair;
                }
                if (triggerPair) {
                    continue; // トリガーは押し戻さない
                }
                // 押し戻し先は剛体の所有者（子コライダの場合は親）。キネマティックは自分。
                Entity* targetA = a.body ? a.body : a.entity;
                Entity* targetB = b.body ? b.body : b.entity;
                const std::size_t targetAIndex = cache.IndexOf(*targetA);
                const std::size_t targetBIndex = cache.IndexOf(*targetB);
                if (a.isDynamic && b.isDynamic) {
                    cache.SetWorldPosition(
                        targetAIndex,
                        cache.WorldPosition(targetAIndex) + normal * (penetration * 0.5f));
                    cache.SetWorldPosition(
                        targetBIndex,
                        cache.WorldPosition(targetBIndex) - normal * (penetration * 0.5f));
                } else if (a.isDynamic) {
                    cache.SetWorldPosition(targetAIndex,
                                           cache.WorldPosition(targetAIndex) +
                                               normal * penetration);
                } else if (b.isDynamic) {
                    cache.SetWorldPosition(targetBIndex,
                                           cache.WorldPosition(targetBIndex) -
                                               normal * penetration);
                }
                if (a.body) {
                    ApplyVelocityResponse(*a.body, normal);
                }
                if (b.body) {
                    ApplyVelocityResponse(*b.body, normal * -1.0f);
                }
                if (a.isDynamic) {
                    refreshCenters(targetA);
                }
                if (b.isDynamic) {
                    refreshCenters(targetB);
                }
            }
        }
    }
}

namespace {

// エンティティ1件をJSONへ変換する（シーン保存とプレハブ保存で共用）。
Json EntityToJson(const Entity& entity) {
    Json item;
    item["id"] = entity.id;
    item["name"] = entity.name;
    item["parent"] = entity.parentId;
    if (!entity.prefabPath.empty()) {
        item["prefab"] = entity.prefabPath;
    }
    item["position"] = Vec3ToJson(entity.transform.position);
    item["rotation"] = Vec3ToJson(entity.transform.rotation);
    item["scale"] = Vec3ToJson(entity.transform.scale);
    if (entity.meshRenderer) {
        item["mesh"] = {
            {"type", MeshTypeToString(entity.meshRenderer->mesh)},
            {"color", ColorToJson(entity.meshRenderer->color)},
            {"checker", entity.meshRenderer->checkerTexture},
            {"uvRepeat", entity.meshRenderer->uvRepeat},
            {"texture", entity.meshRenderer->texturePath},
            {"model", entity.meshRenderer->modelPath},
            {"materialRoughness",
             ClampMaterialOverride(entity.meshRenderer->materialRoughness, 1.0f, -1.0f)},
            {"materialMetallic",
             ClampMaterialOverride(entity.meshRenderer->materialMetallic, 1.0f, -1.0f)},
            {"emissiveColor", ColorToJson(entity.meshRenderer->emissiveColor)},
            {"emissiveIntensity", entity.meshRenderer->emissiveIntensity},
            {"emissiveTexture", entity.meshRenderer->emissiveTexturePath},
            {"normalTexture", entity.meshRenderer->normalTexturePath},
            {"materialNormalScale",
             ClampMaterialOverride(entity.meshRenderer->materialNormalScale, 4.0f, -1.0f)},
            {"roughnessTexture", entity.meshRenderer->roughnessTexturePath},
            {"metallicTexture", entity.meshRenderer->metallicTexturePath},
            {"materialAmbientOcclusion",
             ClampMaterialOverride(entity.meshRenderer->materialAmbientOcclusion, 1.0f,
                                   -1.0f)},
            {"ambientOcclusionTexture", entity.meshRenderer->ambientOcclusionTexturePath},
            {"material", entity.meshRenderer->materialPath},
            {"lodBias", ClampLodBias(entity.meshRenderer->lodBias)},
            {"forcedLod", std::clamp(entity.meshRenderer->forcedLod, -1, 2)},
        };
    }
    if (entity.spriteRenderer) {
        item["sprite"] = {
            {"texture", entity.spriteRenderer->texturePath},
            {"color", ColorToJson(entity.spriteRenderer->color)},
            {"size", Vec2ToJson(entity.spriteRenderer->size)},
            {"flipX", entity.spriteRenderer->flipX},
            {"flipY", entity.spriteRenderer->flipY},
            {"sortingOrder", entity.spriteRenderer->sortingOrder},
        };
    }
    if (entity.textRenderer) {
        item["text"] = {
            {"text", entity.textRenderer->text},
            {"font", entity.textRenderer->fontPath},
            {"size", entity.textRenderer->size},
            {"color", ColorToJson(entity.textRenderer->color)},
            {"alignment", static_cast<int>(entity.textRenderer->alignment)},
            {"sortingOrder", entity.textRenderer->sortingOrder},
        };
    }
    if (entity.audioSource) {
        item["audio"] = {
            {"clip", entity.audioSource->clipPath},
            {"volume", entity.audioSource->volume},
            {"pitch", entity.audioSource->pitch},
            {"loop", entity.audioSource->loop},
            {"playOnStart", entity.audioSource->playOnStart},
        };
    }
    if (entity.particleEmitter) {
        const ParticleEmitterComponent& particle = *entity.particleEmitter;
        item["particle"] = {
            {"texture", particle.texturePath},
            {"maxParticles", particle.maxParticles},
            {"emissionRate", particle.emissionRate},
            {"burstCount", particle.burstCount},
            {"lifetimeMin", particle.lifetimeMin},
            {"lifetimeMax", particle.lifetimeMax},
            {"speedMin", particle.speedMin},
            {"speedMax", particle.speedMax},
            {"direction", Vec3ToJson(particle.direction)},
            {"spreadAngle", particle.spreadAngle},
            {"gravity", Vec3ToJson(particle.gravity)},
            {"startSize", particle.startSize},
            {"endSize", particle.endSize},
            {"startColor", ColorToJson(particle.startColor)},
            {"endColor", ColorToJson(particle.endColor)},
            {"rotationSpeed", particle.rotationSpeed},
            {"loop", particle.loop},
            {"playOnStart", particle.playOnStart},
            {"worldSpace", particle.worldSpace},
            {"blendMode", static_cast<int>(particle.blendMode)},
            {"sortingOrder", particle.sortingOrder},
        };
    }
    if (entity.light) {
        // 保存時にも有効範囲へ丸める（壊れた値がファイルへ残らないようにする）。
        const LightComponent light = SanitizeLightComponent(*entity.light);
        item["light"] = {
            {"type", LightTypeToString(light.type)},
            {"color", ColorToJson(light.color)},
            {"intensity", light.intensity},
            {"range", light.range},
            {"spotInnerAngle", light.spotInnerAngle},
            {"spotOuterAngle", light.spotOuterAngle},
            {"castShadow", light.castShadow},
            {"shadowStrength", light.shadowStrength},
            {"shadowDistance", light.shadowDistance},
            {"shadowMapSize", light.shadowMapSize},
            {"ambientStrength", light.ambientStrength},
        };
    }
    if (entity.camera) {
        item["camera"] = {
            {"fovY", entity.camera->fovY},
            {"isMain", entity.camera->isMain},
            {"orthographic", entity.camera->orthographic},
            {"orthoHalfHeight", entity.camera->orthoHalfHeight},
        };
    }
    if (entity.rotator) {
        item["rotator"] = {
            {"degreesPerSecond", Vec3ToJson(entity.rotator->degreesPerSecond)},
        };
    }
    if (entity.collider) {
        item["collider"] = {
            {"shape", ColliderShapeToString(entity.collider->shape)},
            {"size", Vec3ToJson(entity.collider->size)},
            {"radius", entity.collider->radius},
            {"offset", Vec3ToJson(entity.collider->offset)},
            {"trigger", entity.collider->isTrigger},
        };
    }
    if (entity.rigidbody) {
        item["rigidbody"] = {
            {"velocity", Vec3ToJson(entity.rigidbody->velocity)},
            {"gravity", entity.rigidbody->useGravity},
            {"bounciness", entity.rigidbody->bounciness},
        };
    }
    if (entity.script) {
        item["script"] = {
            {"path", entity.script->scriptPath},
        };
    }
    if (entity.animator) {
        const AnimatorComponent& animator = *entity.animator;
        Json animatorJson = {
            {"idle", animator.idleEnabled},
            {"speed", animator.speed},
            {"blink", animator.blinkEnabled},
            {"motion", animator.motionPath},
            {"clip", animator.clipName},
            {"loop", animator.loop},
            {"playing", animator.playing},
            {"idleWithClip", animator.idleWithClip},
            {"springEnabled", animator.springEnabled},
            {"lookAtEnabled", animator.lookAtEnabled},
            {"lookAtTarget", animator.lookAtTargetName},
            {"lookAtWeight", animator.lookAtWeight},
            {"lookAtChestWeight", animator.lookAtChestWeight},
            {"lookAtNeckWeight", animator.lookAtNeckWeight},
            {"lookAtHeadWeight", animator.lookAtHeadWeight},
            {"lookAtMaxAngle", animator.lookAtMaxAngle},
            {"lookAtSmoothTime", animator.lookAtSmoothTime},
            {"footIkEnabled", animator.footIkEnabled},
            {"footRayLength", animator.footRayLength},
            {"footHeightOffset", animator.footHeightOffset},
            {"footPelvisAdjust", animator.footPelvisAdjust},
            {"footPlantHeight", animator.footPlantHeight},
            {"footPlantSpeed", animator.footPlantSpeed},
            {"rootMotionMode", static_cast<int>(animator.rootMotionMode)},
            {"rootMotionKeepY", animator.rootMotionKeepY},
        };
        if (!animator.ikChains.empty()) {
            Json ikChains = Json::array();
            for (const IkChain& chain : animator.ikChains) {
                ikChains.push_back({
                    {"root", chain.rootBoneName},
                    {"mid", chain.midBoneName},
                    {"end", chain.endBoneName},
                    {"target", chain.targetName},
                    {"weight", chain.weight},
                    {"enabled", chain.enabled},
                });
            }
            animatorJson["ikChains"] = std::move(ikChains);
        }
        if (!animator.springChains.empty() || !animator.springColliders.empty()) {
            Json springChains = Json::array();
            for (const SpringBoneChain& chain : animator.springChains) {
                springChains.push_back({
                    {"root", chain.rootBoneName},
                    {"stiffness", chain.stiffness},
                    {"damping", chain.damping},
                    {"gravityScale", chain.gravityScale},
                    {"radius", chain.radius},
                    {"enabled", chain.enabled},
                });
            }
            animatorJson["springChains"] = std::move(springChains);
            Json springColliders = Json::array();
            for (const SpringBoneCollider& collider : animator.springColliders) {
                springColliders.push_back({
                    {"bone", collider.boneName},
                    {"offset", Vec3ToJson(collider.offset)},
                    {"radius", collider.radius},
                });
            }
            animatorJson["springColliders"] = std::move(springColliders);
        }
        if (animator.HasStateMachine() || !animator.parameters.empty()) {
            animatorJson["defaultState"] = animator.defaultState;
            Json parameters = Json::array();
            for (const AnimatorParameter& parameter : animator.parameters) {
                parameters.push_back({
                    {"name", parameter.name},
                    {"type", static_cast<int>(parameter.type)},
                    {"float", parameter.defaultFloat},
                    {"bool", parameter.defaultBool},
                });
            }
            animatorJson["parameters"] = std::move(parameters);
            Json states = Json::array();
            for (const AnimationState& state : animator.states) {
                Json stateJson = {
                    {"name", state.name},
                    {"motion", state.motionPath},
                    {"clip", state.clipName},
                    {"speed", state.speed},
                    {"loop", state.loop},
                };
                if (state.rootMotionMode >= 0) {
                    stateJson["rootMotionMode"] = state.rootMotionMode;
                }
                states.push_back(std::move(stateJson));
            }
            animatorJson["states"] = std::move(states);
            Json transitions = Json::array();
            for (const AnimationTransition& transition : animator.transitions) {
                Json conditions = Json::array();
                for (const TransitionCondition& condition : transition.conditions) {
                    conditions.push_back({
                        {"parameter", condition.parameter},
                        {"kind", static_cast<int>(condition.kind)},
                        {"threshold", condition.threshold},
                    });
                }
                transitions.push_back({
                    {"from", transition.fromState},
                    {"to", transition.toState},
                    {"conditions", std::move(conditions)},
                    {"hasExitTime", transition.hasExitTime},
                    {"exitTime", transition.exitTime},
                    {"duration", transition.transitionDuration},
                    {"canInterrupt", transition.canInterrupt},
                });
            }
            animatorJson["transitions"] = std::move(transitions);
        }
        item["animator"] = std::move(animatorJson);
    }
    if (entity.uiElement) {
        const UiElementComponent& ui = *entity.uiElement;
        item["ui"] = {
            {"kind", static_cast<int>(ui.kind)},
            {"anchor", static_cast<int>(ui.anchor)},
            {"offset", Vec2ToJson(ui.offset)},
            {"size", Vec2ToJson(ui.size)},
            {"sortingOrder", ui.sortingOrder},
            {"visible", ui.visible},
            {"texture", ui.texturePath},
            {"color", ColorToJson(ui.color)},
            {"hoverColor", ColorToJson(ui.hoverColor)},
            {"pressedColor", ColorToJson(ui.pressedColor)},
            {"interactable", ui.interactable},
            {"text", ui.text},
            {"font", ui.fontPath},
            {"fontSize", ui.fontSize},
            {"textColor", ColorToJson(ui.textColor)},
            {"alignment", static_cast<int>(ui.alignment)},
        };
    }
    return item;
}

} // namespace

std::string Scene::Serialize() const {
    // シーン共通設定は読み込み時と同じ範囲へ丸めて書く。生の値を書くと
    // 範囲外・非有限値が往復で別の値に化ける（例: NaNのブルームしきい値が
    // 0として書かれ、再読み込みで全面ブルームになる）。
    PostProcessSettings clampedPost = postProcess;
    ClampPostProcessSettings(clampedPost);
    IblSettings clampedIbl = ibl;
    ClampIblSettings(clampedIbl);
    FogSettings clampedFog = fog;
    ClampFogSettings(clampedFog);
    const auto clampSkyColor = [](const Core::Color& color, const Core::Color& fallback) {
        return Core::Color{SkyClampFinite(color.r, 0.0f, 4.0f, fallback.r),
                           SkyClampFinite(color.g, 0.0f, 4.0f, fallback.g),
                           SkyClampFinite(color.b, 0.0f, 4.0f, fallback.b),
                           SkyClampFinite(color.a, 0.0f, 4.0f, fallback.a)};
    };
    const SkySettings skyDefaults;
    // デザイン解像度も読み込みと同じ規則で丸める（16〜16384、どちらかが
    // 非有限なら既定値の組 1280x720。読み込み側の Vec2FromJson が
    // 非有限成分を含む組を丸ごと既定値へ落とすのに合わせる）。
    // 生の値を書くと NaN が 0 として書かれ、再読み込みで 16 に化ける。
    const bool uiReferenceFinite =
        std::isfinite(uiReferenceWidth) && std::isfinite(uiReferenceHeight);
    const Core::Vec2 clampedUiReference =
        uiReferenceFinite
            ? Core::Vec2{std::clamp(uiReferenceWidth, 16.0f, 16384.0f),
                         std::clamp(uiReferenceHeight, 16.0f, 16384.0f)}
            : Core::Vec2{1280.0f, 720.0f};
    Json root;
    root["version"] = kSceneFormatVersion;
    root["name"] = name;
    root["uiReference"] = Vec2ToJson(clampedUiReference);
    root["sky"] = {
        {"enabled", sky.enabled},
        {"useTexture", sky.useTexture},
        {"texture", sky.texturePath},
        {"zenithColor", ColorToJson(clampSkyColor(sky.zenithColor, skyDefaults.zenithColor))},
        {"horizonColor",
         ColorToJson(clampSkyColor(sky.horizonColor, skyDefaults.horizonColor))},
        {"groundColor", ColorToJson(clampSkyColor(sky.groundColor, skyDefaults.groundColor))},
        {"gradientExponent", SkyClampFinite(sky.gradientExponent, 0.05f, 8.0f, 0.6f)},
        {"sunEnabled", sky.sunEnabled},
        {"sunSizeDegrees", SkyClampFinite(sky.sunSizeDegrees, 0.1f, 30.0f, 1.5f)},
        {"sunIntensity", SkyClampFinite(sky.sunIntensity, 0.0f, 10.0f, 1.0f)},
    };
    root["postProcess"] = {
        {"enabled", clampedPost.enabled},
        {"exposure", clampedPost.exposure},
        {"tonemapping", clampedPost.tonemapping},
        {"bloomEnabled", clampedPost.bloomEnabled},
        {"bloomThreshold", clampedPost.bloomThreshold},
        {"bloomIntensity", clampedPost.bloomIntensity},
    };
    root["ibl"] = {
        {"enabled", clampedIbl.enabled},
        {"intensity", clampedIbl.intensity},
    };
    root["fog"] = {
        {"enabled", clampedFog.enabled},
        {"mode", static_cast<int>(clampedFog.mode)},
        {"startDistance", clampedFog.startDistance},
        {"endDistance", clampedFog.endDistance},
        {"density", clampedFog.density},
        {"followHorizonColor", clampedFog.followHorizonColor},
        {"color", ColorToJson(clampedFog.color)},
    };
    root["entities"] = Json::array();

    for (const Entity& entity : m_entities) {
        root["entities"].push_back(EntityToJson(entity));
    }
    // 万一UTF-8でない文字列が混ざっても例外で落ちないよう、置換して出力する。
    return root.dump(2, ' ', false, Json::error_handler_t::replace);
}

namespace {

// JSONからエンティティ1件を読み込む（シーン読み込みとプレハブ読み込みで共用）。
// 型が合わない値では json ライブラリが例外を投げるため、呼び出し側で捕捉すること。
void EntityFromJson(const Json& item, Entity& entity) {
    // IDは厳密に読む（負数・非整数・真偽値などは無効なID 0 になる）。
    entity.id = IdFromJson(item, "id");
    // 名前も型確認付きで読む（数値等の型違いでシーン全体を失敗させない）。
    entity.name = StringFromJson(item, "name", std::string("Entity"));
    entity.parentId = IdFromJson(item, "parent");
    // プレハブリンク（v17以降。旧形式には無いので空＝通常エンティティ）。
    entity.prefabPath = StringFromJson(item, "prefab", std::string{});
    entity.transform.position = Vec3FromJson(item.value("position", Json()), {});
    entity.transform.rotation = Vec3FromJson(item.value("rotation", Json()), {});
    entity.transform.scale = Vec3FromJson(item.value("scale", Json()), {1.0f, 1.0f, 1.0f});
    if (item.contains("mesh") && item["mesh"].is_object()) {
        const Json& meshJson = item["mesh"];
        MeshRendererComponent mesh;
        mesh.mesh = MeshTypeFromString(StringFromJson(meshJson, "type", std::string("Cube")));
        mesh.color = ColorFromJson(meshJson.value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        mesh.checkerTexture = BoolFromJson(meshJson, "checker", false);
        mesh.uvRepeat = std::clamp(FloatFromJson(meshJson, "uvRepeat", 1.0f), -1000.0f, 1000.0f);
        mesh.texturePath = StringFromJson(meshJson, "texture", std::string{});
        mesh.modelPath = StringFromJson(meshJson, "model", std::string{});
        // v15以前にはマテリアル上書きが無いため、既定値（-1）で読む。
        mesh.materialRoughness = std::clamp(
            FloatFromJson(meshJson, "materialRoughness", -1.0f), -1.0f, 1.0f);
        mesh.materialMetallic = std::clamp(
            FloatFromJson(meshJson, "materialMetallic", -1.0f), -1.0f, 1.0f);
        // v21以前には発光設定が無いため、発光なしとして読む。
        mesh.emissiveColor =
            ColorFromJson(meshJson.value("emissiveColor", Json()), {0.0f, 0.0f, 0.0f, 1.0f});
        mesh.emissiveColor.r = ClampEmissiveColorChannel(mesh.emissiveColor.r);
        mesh.emissiveColor.g = ClampEmissiveColorChannel(mesh.emissiveColor.g);
        mesh.emissiveColor.b = ClampEmissiveColorChannel(mesh.emissiveColor.b);
        mesh.emissiveColor.a = 1.0f;
        mesh.emissiveIntensity =
            ClampEmissiveIntensity(FloatFromJson(meshJson, "emissiveIntensity", 0.0f));
        mesh.emissiveTexturePath = StringFromJson(meshJson, "emissiveTexture", std::string{});
        // v23以前にはPBRテクスチャ上書きとマテリアルアセット参照が無いため、
        // 既定値（上書きなし・参照なし）で読む。
        mesh.normalTexturePath = StringFromJson(meshJson, "normalTexture", std::string{});
        mesh.materialNormalScale = std::clamp(
            FloatFromJson(meshJson, "materialNormalScale", -1.0f), -1.0f, 4.0f);
        mesh.roughnessTexturePath =
            StringFromJson(meshJson, "roughnessTexture", std::string{});
        mesh.metallicTexturePath =
            StringFromJson(meshJson, "metallicTexture", std::string{});
        mesh.materialAmbientOcclusion = std::clamp(
            FloatFromJson(meshJson, "materialAmbientOcclusion", -1.0f), -1.0f, 1.0f);
        mesh.ambientOcclusionTexturePath =
            StringFromJson(meshJson, "ambientOcclusionTexture", std::string{});
        mesh.materialPath = StringFromJson(meshJson, "material", std::string{});
        mesh.lodBias = ClampLodBias(FloatFromJson(meshJson, "lodBias", 1.0f));
        mesh.forcedLod = std::clamp(IntFromJson(meshJson, "forcedLod", -1), -1, 2);
        entity.meshRenderer = mesh;
    }
    if (item.contains("sprite") && item["sprite"].is_object()) {
        const Json& spriteJson = item["sprite"];
        SpriteRendererComponent sprite;
        sprite.texturePath = StringFromJson(spriteJson, "texture", std::string{});
        sprite.color = ColorFromJson(spriteJson.value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        sprite.size = Vec2FromJson(spriteJson.value("size", Json()), {1.0f, 1.0f});
        sprite.flipX = BoolFromJson(spriteJson, "flipX", false);
        sprite.flipY = BoolFromJson(spriteJson, "flipY", false);
        sprite.sortingOrder = IntFromJson(spriteJson, "sortingOrder", 0);
        entity.spriteRenderer = sprite;
    }
    if (item.contains("text") && item["text"].is_object()) {
        const Json& textJson = item["text"];
        TextRendererComponent text;
        text.text = StringFromJson(textJson, "text", std::string{"Text"});
        text.fontPath = StringFromJson(textJson, "font", std::string{});
        text.size = std::clamp(FloatFromJson(textJson, "size", 0.5f), 0.01f, 100.0f);
        text.color = ColorFromJson(textJson.value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        const int alignment = IntFromJson(textJson, "alignment", 0);
        text.alignment = alignment == 1 ? TextAlignment::Center
                         : alignment == 2 ? TextAlignment::Right
                                          : TextAlignment::Left;
        text.sortingOrder = IntFromJson(textJson, "sortingOrder", 0);
        entity.textRenderer = text;
    }
    if (item.contains("audio") && item["audio"].is_object()) {
        const Json& audioJson = item["audio"];
        AudioSourceComponent audio;
        audio.clipPath = StringFromJson(audioJson, "clip", std::string{});
        audio.volume = std::clamp(FloatFromJson(audioJson, "volume", 1.0f), 0.0f, 4.0f);
        audio.pitch = std::clamp(FloatFromJson(audioJson, "pitch", 1.0f), 0.25f, 4.0f);
        audio.loop = BoolFromJson(audioJson, "loop", false);
        audio.playOnStart = BoolFromJson(audioJson, "playOnStart", true);
        entity.audioSource = audio;
    }
    if (item.contains("particle") && item["particle"].is_object()) {
        const Json& node = item["particle"];
        ParticleEmitterComponent particle;
        particle.texturePath = StringFromJson(node, "texture", std::string{});
        particle.maxParticles = std::clamp(IntFromJson(node, "maxParticles", 500), 1, 10000);
        particle.emissionRate =
            std::clamp(FloatFromJson(node, "emissionRate", 20.0f), 0.0f, 10000.0f);
        particle.burstCount = std::clamp(IntFromJson(node, "burstCount", 0), 0, 10000);
        particle.lifetimeMin =
            std::clamp(FloatFromJson(node, "lifetimeMin", 0.5f), 0.01f, 100.0f);
        particle.lifetimeMax =
            std::clamp(FloatFromJson(node, "lifetimeMax", 1.5f), particle.lifetimeMin, 100.0f);
        particle.speedMin = std::clamp(FloatFromJson(node, "speedMin", 1.0f), 0.0f, 1000.0f);
        particle.speedMax =
            std::clamp(FloatFromJson(node, "speedMax", 3.0f), particle.speedMin, 1000.0f);
        particle.direction = Vec3FromJson(node.value("direction", Json()), {0.0f, 1.0f, 0.0f});
        particle.spreadAngle =
            std::clamp(FloatFromJson(node, "spreadAngle", 30.0f), 0.0f, 180.0f);
        particle.gravity = Vec3FromJson(node.value("gravity", Json()), {0.0f, -2.0f, 0.0f});
        particle.startSize = std::clamp(FloatFromJson(node, "startSize", 0.3f), 0.0f, 100.0f);
        particle.endSize = std::clamp(FloatFromJson(node, "endSize", 0.0f), 0.0f, 100.0f);
        particle.startColor = ColorFromJson(node.value("startColor", Json()), {1.0f, 0.85f, 0.3f, 1.0f});
        particle.endColor = ColorFromJson(node.value("endColor", Json()), {1.0f, 0.4f, 0.1f, 0.0f});
        particle.rotationSpeed =
            std::clamp(FloatFromJson(node, "rotationSpeed", 0.0f), -3600.0f, 3600.0f);
        particle.loop = BoolFromJson(node, "loop", true);
        particle.playOnStart = BoolFromJson(node, "playOnStart", true);
        particle.worldSpace = BoolFromJson(node, "worldSpace", true);
        particle.blendMode = IntFromJson(node, "blendMode", 1) == 0 ? ParticleBlendMode::Alpha
                                                                    : ParticleBlendMode::Additive;
        particle.sortingOrder = IntFromJson(node, "sortingOrder", 10);
        entity.particleEmitter = particle;
    }
    if (item.contains("light") && item["light"].is_object()) {
        const Json& lightJson = item["light"];
        LightComponent light;
        // v24以前のシーンには種類が無いため、方向性ライトとして読む。
        light.type =
            LightTypeFromString(StringFromJson(lightJson, "type", std::string("Directional")));
        light.color = ColorFromJson(
            lightJson.is_object() ? lightJson.value("color", Json()) : Json(),
            {1.0f, 1.0f, 1.0f, 1.0f});
        light.intensity = FloatFromJson(lightJson, "intensity", 1.0f);
        light.range = FloatFromJson(lightJson, "range", 10.0f);
        light.spotInnerAngle = FloatFromJson(lightJson, "spotInnerAngle", 25.0f);
        light.spotOuterAngle = FloatFromJson(lightJson, "spotOuterAngle", 40.0f);
        // v14以前のシーンには影設定が無いため、既定値で読む。
        // ポイント／スポットは影の描画コストが高いため、指定が無ければ無効にする。
        light.castShadow = BoolFromJson(lightJson, "castShadow",
                                        light.type == LightType::Directional);
        light.shadowStrength = FloatFromJson(lightJson, "shadowStrength", 1.0f);
        light.shadowDistance = FloatFromJson(lightJson, "shadowDistance", 40.0f);
        light.shadowMapSize = IntFromJson(lightJson, "shadowMapSize", 2048);
        light.ambientStrength = FloatFromJson(lightJson, "ambientStrength", 1.0f);
        entity.light = SanitizeLightComponent(light);
    }
    if (item.contains("camera") && item["camera"].is_object()) {
        const Json& cameraJson = item["camera"];
        CameraComponent camera;
        camera.fovY = std::clamp(FloatFromJson(cameraJson, "fovY", 1.0471975f), 0.01f, 3.10f);
        camera.isMain = BoolFromJson(cameraJson, "isMain", false);
        camera.orthographic = BoolFromJson(cameraJson, "orthographic", false);
        camera.orthoHalfHeight =
            std::clamp(FloatFromJson(cameraJson, "orthoHalfHeight", 5.0f), 0.01f, 100000.0f);
        entity.camera = camera;
    }
    if (item.contains("rotator") && item["rotator"].is_object()) {
        RotatorComponent rotator;
        rotator.degreesPerSecond =
            Vec3FromJson(item["rotator"].value("degreesPerSecond", Json()), {0.0f, 90.0f, 0.0f});
        entity.rotator = rotator;
    }
    if (item.contains("collider") && item["collider"].is_object()) {
        const Json& colliderJson = item["collider"];
        ColliderComponent collider;
        collider.shape =
            ColliderShapeFromString(StringFromJson(colliderJson, "shape", std::string("Box")));
        collider.size = Vec3FromJson(colliderJson.value("size", Json()), {1.0f, 1.0f, 1.0f});
        collider.radius = FloatFromJson(colliderJson, "radius", 0.5f);
        collider.size = {std::max(collider.size.x, 0.0f),
                         std::max(collider.size.y, 0.0f),
                         std::max(collider.size.z, 0.0f)};
        if (collider.radius < 0.0f) {
            collider.radius = 0.5f;
        }
        collider.radius = std::min(collider.radius, 10000.0f);
        collider.offset = Vec3FromJson(colliderJson.value("offset", Json()), {});
        collider.isTrigger = BoolFromJson(colliderJson, "trigger", false);
        entity.collider = collider;
    }
    if (item.contains("rigidbody") && item["rigidbody"].is_object()) {
        const Json& rigidbodyJson = item["rigidbody"];
        RigidbodyComponent rigidbody;
        rigidbody.velocity = Vec3FromJson(rigidbodyJson.value("velocity", Json()), {});
        rigidbody.useGravity = BoolFromJson(rigidbodyJson, "gravity", true);
        rigidbody.bounciness =
            std::clamp(FloatFromJson(rigidbodyJson, "bounciness", 0.0f), 0.0f, 1.0f);
        entity.rigidbody = rigidbody;
    }
    if (item.contains("script") && item["script"].is_object()) {
        ScriptComponent script;
        script.scriptPath = StringFromJson(item["script"], "path", std::string{});
        entity.script = script;
    }
    if (item.contains("animator") && item["animator"].is_object()) {
        const Json& animatorJson = item["animator"];
        AnimatorComponent animator;
        animator.idleEnabled = BoolFromJson(animatorJson, "idle", true);
        animator.speed = std::clamp(FloatFromJson(animatorJson, "speed", 1.0f), 0.0f, 10.0f);
        animator.blinkEnabled = BoolFromJson(animatorJson, "blink", true);
        animator.motionPath = StringFromJson(animatorJson, "motion", std::string{});
        animator.clipName = StringFromJson(animatorJson, "clip", std::string{});
        animator.loop = BoolFromJson(animatorJson, "loop", true);
        animator.playing = BoolFromJson(animatorJson, "playing", true);
        animator.idleWithClip = BoolFromJson(animatorJson, "idleWithClip", false);
        // ステートマシン（v10以降。旧形式には無いので空のまま＝従来動作）。
        animator.defaultState = StringFromJson(animatorJson, "defaultState", std::string{});
        if (animatorJson.contains("parameters") &&
            animatorJson["parameters"].is_array()) {
            for (const Json& parameterJson : animatorJson["parameters"]) {
                if (!parameterJson.is_object()) {
                    continue;
                }
                AnimatorParameter parameter;
                parameter.name = StringFromJson(parameterJson, "name", std::string{});
                const int type = IntFromJson(parameterJson, "type", 0);
                parameter.type =
                    type == 1 ? AnimatorParameterType::Bool
                    : type == 2 ? AnimatorParameterType::Trigger
                                : AnimatorParameterType::Float;
                parameter.defaultFloat = std::clamp(
                    FloatFromJson(parameterJson, "float", 0.0f), -1.0e6f, 1.0e6f);
                parameter.defaultBool = BoolFromJson(parameterJson, "bool", false);
                animator.parameters.push_back(std::move(parameter));
            }
        }
        if (animatorJson.contains("states") && animatorJson["states"].is_array()) {
            for (const Json& stateJson : animatorJson["states"]) {
                if (!stateJson.is_object()) {
                    continue;
                }
                AnimationState state;
                state.name = StringFromJson(stateJson, "name", std::string{});
                state.motionPath = StringFromJson(stateJson, "motion", std::string{});
                state.clipName = StringFromJson(stateJson, "clip", std::string{});
                state.speed =
                    std::clamp(FloatFromJson(stateJson, "speed", 1.0f), 0.0f, 10.0f);
                state.loop = BoolFromJson(stateJson, "loop", true);
                state.rootMotionMode = std::clamp(
                    IntFromJson(stateJson, "rootMotionMode", -1), -1, 2);
                animator.states.push_back(std::move(state));
            }
        }
        if (animatorJson.contains("transitions") &&
            animatorJson["transitions"].is_array()) {
            for (const Json& transitionJson : animatorJson["transitions"]) {
                if (!transitionJson.is_object()) {
                    continue;
                }
                AnimationTransition transition;
                transition.fromState =
                    StringFromJson(transitionJson, "from", std::string{});
                transition.toState = StringFromJson(transitionJson, "to", std::string{});
                if (transitionJson.contains("conditions") &&
                    transitionJson["conditions"].is_array()) {
                    for (const Json& conditionJson :
                         transitionJson["conditions"]) {
                        if (!conditionJson.is_object()) {
                            continue;
                        }
                        TransitionCondition condition;
                        condition.parameter =
                            StringFromJson(conditionJson, "parameter", std::string{});
                        const int kind = IntFromJson(conditionJson, "kind", 4);
                        condition.kind =
                            kind == 0 ? TransitionConditionKind::FloatGreater
                            : kind == 1 ? TransitionConditionKind::FloatLess
                            : kind == 2 ? TransitionConditionKind::BoolTrue
                            : kind == 3 ? TransitionConditionKind::BoolFalse
                                        : TransitionConditionKind::Trigger;
                        condition.threshold = std::clamp(
                            FloatFromJson(conditionJson, "threshold", 0.0f), -1.0e6f, 1.0e6f);
                        transition.conditions.push_back(std::move(condition));
                    }
                }
                transition.hasExitTime =
                    BoolFromJson(transitionJson, "hasExitTime", false);
                transition.exitTime = std::clamp(
                    FloatFromJson(transitionJson, "exitTime", 1.0f), 0.0f, 1.0f);
                transition.transitionDuration = std::clamp(
                    FloatFromJson(transitionJson, "duration", 0.2f), 0.0f, 5.0f);
                // 割り込み可否（v14以降。旧形式には無いので false）。
                transition.canInterrupt =
                    BoolFromJson(transitionJson, "canInterrupt", false);
                animator.transitions.push_back(std::move(transition));
            }
        }
        // スプリングボーン（v11以降。旧形式には無いので空のまま＝無効）。
        animator.springEnabled = BoolFromJson(animatorJson, "springEnabled", true);
        if (animatorJson.contains("springChains") &&
            animatorJson["springChains"].is_array()) {
            for (const Json& chainJson : animatorJson["springChains"]) {
                if (!chainJson.is_object()) {
                    continue;
                }
                SpringBoneChain chain;
                chain.rootBoneName = StringFromJson(chainJson, "root", std::string{});
                chain.stiffness =
                    std::clamp(FloatFromJson(chainJson, "stiffness", 0.4f), 0.0f, 1.0f);
                chain.damping =
                    std::clamp(FloatFromJson(chainJson, "damping", 0.25f), 0.0f, 1.0f);
                chain.gravityScale = std::clamp(
                    FloatFromJson(chainJson, "gravityScale", 1.0f), -5.0f, 5.0f);
                chain.radius =
                    std::clamp(FloatFromJson(chainJson, "radius", 0.02f), 0.0f, 1.0f);
                chain.enabled = BoolFromJson(chainJson, "enabled", true);
                animator.springChains.push_back(std::move(chain));
            }
        }
        if (animatorJson.contains("springColliders") &&
            animatorJson["springColliders"].is_array()) {
            for (const Json& colliderJson : animatorJson["springColliders"]) {
                if (!colliderJson.is_object()) {
                    continue;
                }
                SpringBoneCollider collider;
                collider.boneName = StringFromJson(colliderJson, "bone", std::string{});
                collider.offset =
                    Vec3FromJson(colliderJson.value("offset", Json()), {});
                collider.radius =
                    std::clamp(FloatFromJson(colliderJson, "radius", 0.1f), 0.0f, 5.0f);
                animator.springColliders.push_back(std::move(collider));
            }
        }
        // IK（v12以降。旧形式には無いので既定値＝無効のまま）。
        // 型が合わない値は既定値へ落とし、シーン全体を失敗させない。
        animator.lookAtEnabled = BoolFromJson(animatorJson, "lookAtEnabled", false);
        animator.lookAtTargetName =
            StringFromJson(animatorJson, "lookAtTarget", std::string{});
        animator.lookAtWeight =
            std::clamp(FloatFromJson(animatorJson, "lookAtWeight", 1.0f), 0.0f, 1.0f);
        animator.lookAtChestWeight = std::clamp(
            FloatFromJson(animatorJson, "lookAtChestWeight", 0.2f), 0.0f, 1.0f);
        animator.lookAtNeckWeight = std::clamp(
            FloatFromJson(animatorJson, "lookAtNeckWeight", 0.3f), 0.0f, 1.0f);
        animator.lookAtHeadWeight = std::clamp(
            FloatFromJson(animatorJson, "lookAtHeadWeight", 0.5f), 0.0f, 1.0f);
        animator.lookAtMaxAngle = std::clamp(
            FloatFromJson(animatorJson, "lookAtMaxAngle", 60.0f), 0.0f, 180.0f);
        // 視線平滑化と歩行足IKの閾値（v14以降。旧形式は既定値）。
        animator.lookAtSmoothTime = std::clamp(
            FloatFromJson(animatorJson, "lookAtSmoothTime", 0.15f), 0.0f, 5.0f);
        animator.footIkEnabled = BoolFromJson(animatorJson, "footIkEnabled", false);
        animator.footRayLength =
            std::clamp(FloatFromJson(animatorJson, "footRayLength", 1.0f), 0.0f, 100.0f);
        animator.footHeightOffset = std::clamp(
            FloatFromJson(animatorJson, "footHeightOffset", 0.0f), -1.0f, 2.0f);
        animator.footPelvisAdjust =
            BoolFromJson(animatorJson, "footPelvisAdjust", true);
        animator.footPlantHeight = std::clamp(
            FloatFromJson(animatorJson, "footPlantHeight", 0.15f), 0.0f, 2.0f);
        animator.footPlantSpeed = std::clamp(
            FloatFromJson(animatorJson, "footPlantSpeed", 0.5f), 0.0f, 20.0f);
        // ルートモーションモードも型確認付きで読む
        // （型違いの手書きJSONでシーン全体を落とさない）。
        animator.rootMotionMode = static_cast<RootMotionMode>(std::clamp(
            IntFromJson(animatorJson, "rootMotionMode", 0), 0, 2));
        animator.rootMotionKeepY =
            BoolFromJson(animatorJson, "rootMotionKeepY", true);
        if (animatorJson.contains("ikChains") &&
            animatorJson["ikChains"].is_array()) {
            for (const Json& chainJson : animatorJson["ikChains"]) {
                if (!chainJson.is_object()) {
                    continue;
                }
                IkChain chain;
                chain.rootBoneName = StringFromJson(chainJson, "root", std::string{});
                chain.midBoneName = StringFromJson(chainJson, "mid", std::string{});
                chain.endBoneName = StringFromJson(chainJson, "end", std::string{});
                chain.targetName = StringFromJson(chainJson, "target", std::string{});
                chain.weight = std::clamp(
                    FloatFromJson(chainJson, "weight", 1.0f), 0.0f, 1.0f);
                chain.enabled = BoolFromJson(chainJson, "enabled", true);
                animator.ikChains.push_back(std::move(chain));
            }
        }
        entity.animator = animator;
    }
    if (item.contains("ui") && item["ui"].is_object()) {
        const Json& uiJson = item["ui"];
        UiElementComponent ui;
        const int kind = IntFromJson(uiJson, "kind", 0);
        ui.kind = kind == 1 ? UiElementKind::Text
                  : kind == 2 ? UiElementKind::Button
                              : UiElementKind::Image;
        ui.anchor = static_cast<UiAnchor>(std::clamp(IntFromJson(uiJson, "anchor", 0), 0, 8));
        ui.offset = Vec2FromJson(uiJson.value("offset", Json()), {});
        ui.size = Vec2FromJson(uiJson.value("size", Json()), {100.0f, 40.0f});
        ui.size = {std::clamp(ui.size.x, 0.0f, 100000.0f),
                   std::clamp(ui.size.y, 0.0f, 100000.0f)};
        ui.sortingOrder = IntFromJson(uiJson, "sortingOrder", 0);
        ui.visible = BoolFromJson(uiJson, "visible", true);
        ui.texturePath = StringFromJson(uiJson, "texture", std::string{});
        ui.color = ColorFromJson(uiJson.value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        ui.hoverColor =
            ColorFromJson(uiJson.value("hoverColor", Json()), {0.85f, 0.9f, 1.0f, 1.0f});
        ui.pressedColor =
            ColorFromJson(uiJson.value("pressedColor", Json()), {0.6f, 0.7f, 0.9f, 1.0f});
        ui.interactable = BoolFromJson(uiJson, "interactable", true);
        ui.text = StringFromJson(uiJson, "text", std::string{});
        ui.fontPath = StringFromJson(uiJson, "font", std::string{});
        ui.fontSize = std::clamp(FloatFromJson(uiJson, "fontSize", 24.0f), 1.0f, 1000.0f);
        ui.textColor =
            ColorFromJson(uiJson.value("textColor", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        const int alignment = IntFromJson(uiJson, "alignment", 0);
        ui.alignment = alignment == 1 ? TextAlignment::Center
                       : alignment == 2 ? TextAlignment::Right
                                        : TextAlignment::Left;
        entity.uiElement = ui;
    }
}

} // namespace

bool Scene::Deserialize(const std::string& jsonText) {
    Json root = ParseJsonText(jsonText);
    if (root.is_discarded() || !root.is_object()) {
        Core::LogError("Scene deserialize failed: invalid JSON");
        return false;
    }
    // 対応範囲外のバージョン（現行形式より新しいもの）は、誤って読んで
    // 保存時に未知キーを落とすより失敗として扱う。version が無い旧形式は
    // そのまま読む（キー有無で移行する従来方式）。
    if (root.contains("version")) {
        const Json& version = root["version"];
        const double versionValue = version.is_number() ? version.get<double>() : 0.0;
        if (!version.is_number() || !std::isfinite(versionValue) ||
            versionValue > static_cast<double>(kSceneFormatVersion)) {
            Core::LogError("Scene deserialize failed: unsupported version");
            return false;
        }
    }

    // 読み込みに失敗しても現在のシーンを壊さないよう、まず一時領域へ組み立てる。
    // 型の合わない値などは json ライブラリが例外を投げるため、捕捉して失敗として扱う。
    try {
        std::vector<Entity> loaded;
        if (root.contains("entities") && root["entities"].is_array()) {
            for (const Json& item : root["entities"]) {
                if (!item.is_object()) {
                    continue;
                }
                Entity entity;
                EntityFromJson(item, entity);
                loaded.push_back(std::move(entity));
            }
        }

        // IDの重複・欠落（0）を振り直す。振り直し先は元のID集合とも
        // 衝突しない空きIDにする（UINT32_MAX でも溢れない）。
        // 候補は単調に進める（毎回1から探すと重複の多いシーンで二乗時間になる）。
        std::unordered_set<std::uint32_t> originalIds;
        originalIds.reserve(loaded.size());
        for (const Entity& entity : loaded) {
            if (entity.id != 0) {
                originalIds.insert(entity.id);
            }
        }
        std::unordered_set<std::uint32_t> seenIds;
        seenIds.reserve(loaded.size());
        std::uint32_t nextCandidate = 1;
        for (Entity& entity : loaded) {
            if (entity.id == 0 || seenIds.count(entity.id) != 0) {
                while (nextCandidate == 0 || originalIds.count(nextCandidate) != 0 ||
                       seenIds.count(nextCandidate) != 0) {
                    ++nextCandidate;
                }
                entity.id = nextCandidate;
                ++nextCandidate;
            }
            seenIds.insert(entity.id);
        }

        // 親子関係を検証する。存在しない親・自己参照・循環はルート（親なし）に落とす。
        // ID→位置の対応表と「検証済み（祖先が循環なくルートへ届く）」の記録を使い、
        // 深い階層でも全体で線形時間に収める（線形探索の連鎖は三乗時間になる）。
        std::unordered_map<std::uint32_t, std::size_t> indexById;
        indexById.reserve(loaded.size());
        for (std::size_t i = 0; i < loaded.size(); ++i) {
            indexById.emplace(loaded[i].id, i);
        }
        std::vector<char> chainVerified(loaded.size(), 0);
        std::vector<std::uint32_t> path;
        std::unordered_set<std::uint32_t> pathSet;
        for (std::size_t i = 0; i < loaded.size(); ++i) {
            Entity& entity = loaded[i];
            if (entity.parentId == 0) {
                chainVerified[i] = 1;
                continue;
            }
            if (chainVerified[i] != 0) {
                continue;
            }
            // 直接の親が存在しない・自己参照の場合はここで落とす。
            const auto parentIt = indexById.find(entity.parentId);
            if (entity.parentId == entity.id || parentIt == indexById.end()) {
                Core::LogError("Scene deserialize: invalid parent link fixed");
                entity.parentId = 0;
                chainVerified[i] = 1;
                continue;
            }
            // 祖先を辿る。検証済みかルートへ届けば経路全体が検証済みになる。
            // 経路内で繰り返しが起きれば循環なので、起点の親を落とす
            // （循環の残りのメンバーは各自の番で落とされる）。
            // 祖先の親が存在しない場合はそこで辿るのを止める
            // （その祖先自身が後で落とされ、経路は循環なくルートへ届く）。
            path.clear();
            pathSet.clear();
            path.push_back(entity.id);
            pathSet.insert(entity.id);
            std::size_t cursorIndex = parentIt->second;
            bool cyclic = false;
            std::uint32_t danglingAncestorId = 0; // 親が存在しない祖先（検証済みにしない）
            while (true) {
                const Entity& cursor = loaded[cursorIndex];
                if (pathSet.count(cursor.id) != 0) {
                    cyclic = true;
                    break;
                }
                path.push_back(cursor.id);
                pathSet.insert(cursor.id);
                if (chainVerified[cursorIndex] != 0 || cursor.parentId == 0) {
                    break;
                }
                const auto nextIt = indexById.find(cursor.parentId);
                if (nextIt == indexById.end()) {
                    danglingAncestorId = cursor.id;
                    break;
                }
                cursorIndex = nextIt->second;
            }
            if (cyclic) {
                Core::LogError("Scene deserialize: invalid parent link fixed");
                entity.parentId = 0;
                chainVerified[i] = 1;
            } else {
                for (std::uint32_t pathId : path) {
                    if (pathId != danglingAncestorId) {
                        chainVerified[indexById[pathId]] = 1;
                    }
                }
            }
        }

        // 名前を一意にする。名前参照（IK対象・スクリプトの名前検索）は
        // 最初に一致したエンティティへ解決されるため、同名が複数あると
        // 参照先が曖昧になる。CreateEntity と同じ連番で後続を改名する
        // （先頭の解決先は変わらない）。
        {
            std::unordered_set<std::string> seenNames;
            seenNames.reserve(loaded.size());
            std::unordered_map<std::string, int> nextSuffixByBase;
            for (Entity& entity : loaded) {
                if (seenNames.insert(entity.name).second) {
                    continue;
                }
                const std::string baseName = entity.name;
                int& suffix = nextSuffixByBase[baseName];
                if (suffix < 1) {
                    suffix = 1;
                }
                std::string candidate;
                do {
                    candidate = baseName + " (" + std::to_string(suffix) + ")";
                    ++suffix;
                } while (seenNames.count(candidate) != 0);
                entity.name = candidate;
                seenNames.insert(candidate);
            }
        }

        name = StringFromJson(root, "name", std::string("Untitled"));
        // 画面固定UIのデザイン解像度（v18以降。旧形式は既定の1280x720）。
        const Core::Vec2 uiReference =
            Vec2FromJson(root.value("uiReference", Json()), {1280.0f, 720.0f});
        uiReferenceWidth = std::clamp(uiReference.x, 16.0f, 16384.0f);
        uiReferenceHeight = std::clamp(uiReference.y, 16.0f, 16384.0f);
        // スカイボックス（v19以降。旧形式は無効＝従来のクリア色表示）。
        // 前のシーンの設定を引き継がないよう、既定値から読み直す。
        sky = SkySettings{};
        if (root.contains("sky") && root["sky"].is_object()) {
            const Json& skyJson = root["sky"];
            sky.enabled = BoolFromJson(skyJson, "enabled", false);
            sky.useTexture = BoolFromJson(skyJson, "useTexture", false);
            sky.texturePath = StringFromJson(skyJson, "texture", std::string{});
            sky.zenithColor =
                ColorFromJson(skyJson.value("zenithColor", Json()), sky.zenithColor);
            sky.horizonColor =
                ColorFromJson(skyJson.value("horizonColor", Json()), sky.horizonColor);
            sky.groundColor =
                ColorFromJson(skyJson.value("groundColor", Json()), sky.groundColor);
            sky.gradientExponent =
                std::clamp(FloatFromJson(skyJson, "gradientExponent", 0.6f), 0.05f, 8.0f);
            sky.sunEnabled = BoolFromJson(skyJson, "sunEnabled", true);
            sky.sunSizeDegrees =
                std::clamp(FloatFromJson(skyJson, "sunSizeDegrees", 1.5f), 0.1f, 30.0f);
            sky.sunIntensity =
                std::clamp(FloatFromJson(skyJson, "sunIntensity", 1.0f), 0.0f, 10.0f);
        }
        // ポストプロセス（v20以降。旧形式は無効＝従来の見た目を保つ）。
        postProcess = PostProcessSettings{};
        postProcess.enabled = false;
        if (root.contains("postProcess") && root["postProcess"].is_object()) {
            const Json& postJson = root["postProcess"];
            postProcess.enabled = BoolFromJson(postJson, "enabled", true);
            postProcess.exposure =
                std::clamp(FloatFromJson(postJson, "exposure", 1.0f), 0.05f, 8.0f);
            postProcess.tonemapping = BoolFromJson(postJson, "tonemapping", true);
            postProcess.bloomEnabled = BoolFromJson(postJson, "bloomEnabled", true);
            postProcess.bloomThreshold =
                std::clamp(FloatFromJson(postJson, "bloomThreshold", 1.0f), 0.0f, 4.0f);
            postProcess.bloomIntensity =
                std::clamp(FloatFromJson(postJson, "bloomIntensity", 0.6f), 0.0f, 3.0f);
        }
        // スカイからの環境光（v21以降。旧形式は有効・強さ1.0で、
        // 従来の半球環境光に近い明るさの既定にする）。
        ibl = IblSettings{};
        if (root.contains("ibl") && root["ibl"].is_object()) {
            const Json& iblJson = root["ibl"];
            ibl.enabled = BoolFromJson(iblJson, "enabled", true);
            ibl.intensity = std::clamp(FloatFromJson(iblJson, "intensity", 1.0f), 0.0f, 4.0f);
        }
        // 距離フォグ（v23以降。旧形式は無効＝従来の見た目を保つ）。
        fog = FogSettings{};
        if (root.contains("fog") && root["fog"].is_object()) {
            const Json& fogJson = root["fog"];
            fog.enabled = BoolFromJson(fogJson, "enabled", false);
            fog.mode = IntFromJson(fogJson, "mode", 0) == 1 ? FogMode::Exponential
                                                             : FogMode::Linear;
            fog.startDistance = FloatFromJson(fogJson, "startDistance", fog.startDistance);
            fog.endDistance = FloatFromJson(fogJson, "endDistance", fog.endDistance);
            fog.density = FloatFromJson(fogJson, "density", fog.density);
            fog.followHorizonColor = BoolFromJson(fogJson, "followHorizonColor", true);
            fog.color = ColorFromJson(fogJson.value("color", Json()), fog.color);
            // 開始>終了や範囲外の値でも壊れないよう、有限な範囲へ丸める。
            ClampFogSettings(fog);
        }
        // 次のID候補は最大IDの次にする。最大値そのものがある場合は
        // 1へ戻し、AllocateId が使用中IDを飛ばして発行する。
        std::uint32_t maxId = 0;
        for (const Entity& entity : loaded) {
            maxId = std::max(maxId, entity.id);
        }
        m_entities = std::move(loaded);
        m_nextId = maxId == std::numeric_limits<std::uint32_t>::max() ? 1 : maxId + 1;
        // シーンを差し替えたら接触状態も初期化する（Stop→Playで接触開始が再発火するように）。
        m_collisionEvents.clear();
        m_activePairs.clear();
        m_prevColliderCenters.clear();
        return true;
    } catch (const std::exception&) {
        Core::LogError("Scene deserialize failed: invalid value types");
        return false;
    }
}

namespace {

// プレハブパスの比較用正規化（区切りを '/' に統一し、小文字化する）。
// "./" や重なった区切り、".." の表記ゆれも畳み、循環検出をすり抜けられないようにする。
std::string NormalizePrefabPath(const std::string& path) {
    std::string unified = path;
    for (char& c : unified) {
        if (c == '\\') {
            c = '/';
        } else if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= unified.size()) {
        const std::size_t slash = unified.find('/', start);
        const std::string segment = unified.substr(
            start, slash == std::string::npos ? std::string::npos : slash - start);
        if (segment == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else {
                parts.push_back(segment);
            }
        } else if (!segment.empty() && segment != ".") {
            parts.push_back(segment);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    std::string result;
    for (const std::string& part : parts) {
        if (!result.empty()) {
            result += '/';
        }
        result += part;
    }
    return result;
}

// 保存用に区切りだけ '/' へ統一する（大文字小文字は保持）。
std::string UnifyPrefabPathSeparators(const std::string& path) {
    std::string result = path;
    for (char& c : result) {
        if (c == '\\') {
            c = '/';
        }
    }
    return result;
}

// 一覧からサブツリーのIDを親が先に来る順序で集める（循環でも止まる）。
// 親→子の対応表で辿る（全件走査の連鎖は大きなサブツリーで二乗時間になる）。
// 子の並びは一覧順を保つ（対応表は一覧順に積むため、幅優先の順序が従来と一致する）。
std::vector<std::uint32_t> CollectSubtreeIds(const std::vector<Entity>& entities,
                                             std::uint32_t rootId) {
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> childrenByParent;
    childrenByParent.reserve(entities.size());
    for (const Entity& entity : entities) {
        childrenByParent[entity.parentId].push_back(entity.id);
    }
    std::vector<std::uint32_t> ids{rootId};
    std::unordered_set<std::uint32_t> seen{rootId};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto it = childrenByParent.find(ids[i]);
        if (it == childrenByParent.end()) {
            continue;
        }
        for (std::uint32_t childId : it->second) {
            if (seen.insert(childId).second) {
                ids.push_back(childId);
            }
        }
    }
    return ids;
}

const Entity* FindInList(const std::vector<Entity>& entities, std::uint32_t id) {
    for (const Entity& entity : entities) {
        if (entity.id == id) {
            return &entity;
        }
    }
    return nullptr;
}

// プレハブJSONをエンティティ一覧へ変換する。ルートは親なしの1件でなければならない。
// ルート自身のプレハブリンクは外す（プレハブが自分自身を指す形にしないため）。
// 存在しない親を指すエンティティはルートの子として扱う。
bool ParsePrefabEntities(const std::string& jsonText, std::vector<Entity>& outEntities,
                         std::uint32_t& outRootId) {
    Json root = ParseJsonText(jsonText);
    if (root.is_discarded() || !root.is_object() || !root.contains("entities") ||
        !root["entities"].is_array()) {
        Core::LogError("Prefab parse failed: invalid JSON");
        return false;
    }
    // 対応範囲外のバージョン（SerializePrefab が書く version 1 より新しい形式）は
    // 誤って読むより失敗として扱う。version が無い旧形式はそのまま読む。
    if (root.contains("version")) {
        const Json& version = root["version"];
        if (!version.is_number()) {
            Core::LogError("Prefab parse failed: invalid version");
            return false;
        }
        const double versionValue = version.get<double>();
        if (!std::isfinite(versionValue) || versionValue > 1.0) {
            Core::LogError("Prefab parse failed: unsupported version");
            return false;
        }
    }
    try {
        std::vector<Entity> loaded;
        for (const Json& item : root["entities"]) {
            if (!item.is_object()) {
                continue;
            }
            Entity entity;
            EntityFromJson(item, entity);
            loaded.push_back(std::move(entity));
        }
        if (loaded.empty()) {
            Core::LogError("Prefab parse failed: no entities");
            return false;
        }
        // IDの重複・欠落（0）は親子関係を壊すため失敗として扱う
        // （プレハブファイルはエディタが生成する前提）。
        std::uint32_t rootId = 0;
        std::unordered_set<std::uint32_t> seenIds;
        seenIds.reserve(loaded.size());
        for (const Entity& entity : loaded) {
            if (entity.id == 0) {
                Core::LogError("Prefab parse failed: entity with id 0");
                return false;
            }
            if (!seenIds.insert(entity.id).second) {
                Core::LogError("Prefab parse failed: duplicated entity id");
                return false;
            }
            if (entity.parentId == 0) {
                if (rootId != 0) {
                    Core::LogError("Prefab parse failed: multiple roots");
                    return false;
                }
                rootId = entity.id;
            }
        }
        if (rootId == 0) {
            Core::LogError("Prefab parse failed: no root entity");
            return false;
        }
        // 親子関係を検証する。循環は失敗、存在しない親はルートの子に落とす。
        // 対応表と検証済み記録で線形時間にする（深いプレハブで二乗時間にならない）。
        std::unordered_map<std::uint32_t, std::size_t> indexById;
        indexById.reserve(loaded.size());
        for (std::size_t i = 0; i < loaded.size(); ++i) {
            indexById.emplace(loaded[i].id, i);
        }
        std::vector<char> chainVerified(loaded.size(), 0);
        chainVerified[indexById[rootId]] = 1;
        std::vector<std::uint32_t> path;
        std::unordered_set<std::uint32_t> pathSet;
        for (std::size_t i = 0; i < loaded.size(); ++i) {
            Entity& entity = loaded[i];
            if (entity.id == rootId) {
                entity.prefabPath.clear();
                continue;
            }
            if (entity.parentId == 0 || indexById.count(entity.parentId) == 0) {
                entity.parentId = rootId;
                chainVerified[i] = 1;
                continue;
            }
            if (chainVerified[i] != 0) {
                continue;
            }
            path.clear();
            pathSet.clear();
            path.push_back(entity.id);
            pathSet.insert(entity.id);
            std::size_t cursorIndex = indexById[entity.parentId];
            bool cyclic = false;
            std::uint32_t danglingAncestorId = 0;
            while (true) {
                const Entity& cursor = loaded[cursorIndex];
                if (pathSet.count(cursor.id) != 0) {
                    cyclic = true;
                    break;
                }
                path.push_back(cursor.id);
                pathSet.insert(cursor.id);
                if (chainVerified[cursorIndex] != 0) {
                    break;
                }
                if (cursor.parentId == 0) {
                    break; // ルートへ届いた（ルートは検証済みのはずだが念のため）
                }
                const auto nextIt = indexById.find(cursor.parentId);
                if (nextIt == indexById.end()) {
                    danglingAncestorId = cursor.id;
                    break;
                }
                cursorIndex = nextIt->second;
            }
            if (cyclic) {
                Core::LogError("Prefab parse failed: cyclic parent link");
                return false;
            }
            for (std::uint32_t pathId : path) {
                if (pathId != danglingAncestorId) {
                    chainVerified[indexById[pathId]] = 1;
                }
            }
        }
        outEntities = std::move(loaded);
        outRootId = rootId;
        return true;
    } catch (const std::exception&) {
        Core::LogError("Prefab parse failed: invalid value types");
        return false;
    }
}

// ネストしたプレハブインスタンスを展開する。展開したインスタンスのルートは
// リンクを保持したまま残す（Apply / Revert の対象になるため）。
// stack は展開中のプレハブパス（循環検出用）。
// 挿入されたエンティティは再帰展開済みのため、全IDを展開済みとして登録し、
// 各インスタンスを1回だけ展開する（登録しないと再展開で指数的に増える）。
bool ExpandNestedPrefabs(std::vector<Entity>& entities, const Scene::PrefabLoader& loader,
                         std::vector<std::string> stack, int depth) {
    if (depth > 32) {
        Core::LogError("Prefab expand failed: nesting too deep");
        return false;
    }
    std::set<std::uint32_t> expandedRoots;
    while (true) {
        // 未展開のインスタンス（プレハブリンク持ち）を探す。
        const Entity* candidate = nullptr;
        for (const Entity& entity : entities) {
            if (!entity.prefabPath.empty() &&
                expandedRoots.find(entity.id) == expandedRoots.end()) {
                candidate = &entity;
                break;
            }
        }
        if (!candidate) {
            return true;
        }
        const std::string linkPath = candidate->prefabPath;
        const std::string normalized = NormalizePrefabPath(linkPath);
        if (std::find(stack.begin(), stack.end(), normalized) != stack.end()) {
            Core::LogError("Prefab expand failed: cyclic prefab reference: " + linkPath);
            return false;
        }
        if (!loader) {
            Core::LogError("Prefab expand failed: no loader for nested prefab: " + linkPath);
            return false;
        }
        std::string nestedJson;
        bool loaded = false;
        try {
            loaded = loader(linkPath, nestedJson);
        } catch (const std::exception&) {
            Core::LogError("Prefab expand failed: loader threw for nested prefab: " + linkPath);
            return false;
        }
        if (!loaded) {
            Core::LogError("Prefab expand failed: could not load nested prefab: " + linkPath);
            return false;
        }
        std::vector<Entity> nested;
        std::uint32_t nestedRootId = 0;
        if (!ParsePrefabEntities(nestedJson, nested, nestedRootId)) {
            return false;
        }
        std::vector<std::string> nestedStack = stack;
        nestedStack.push_back(normalized);
        if (!ExpandNestedPrefabs(nested, loader, nestedStack, depth + 1)) {
            return false;
        }

        // インスタンス側の配置情報（名前・親・Transform・リンク）を保持して置き換える。
        const std::uint32_t candidateId = candidate->id;
        const std::string keptName = candidate->name;
        const std::uint32_t keptParentId = candidate->parentId;
        const TransformComponent keptTransform = candidate->transform;
        const std::vector<std::uint32_t> oldSubtree = CollectSubtreeIds(entities, candidateId);
        // 外側の参照を張り替えるため、展開前の並び（名前解決の順序）と
        // 旧サブツリーの名前（親が先に来る順序）を控える。
        std::vector<std::pair<std::string, std::uint32_t>> preOrder;
        preOrder.reserve(entities.size());
        for (const Entity& entity : entities) {
            preOrder.emplace_back(entity.name, entity.id);
        }
        std::vector<std::pair<std::uint32_t, std::string>> oldMembers;
        for (std::uint32_t oldId : oldSubtree) {
            if (oldId == candidateId) {
                continue;
            }
            if (const Entity* oldEntity = FindInList(entities, oldId)) {
                oldMembers.emplace_back(oldId, oldEntity->name);
            }
        }
        std::erase_if(entities, [&oldSubtree](const Entity& entity) {
            return std::find(oldSubtree.begin(), oldSubtree.end(), entity.id) != oldSubtree.end();
        });

        // 展開先の一覧内でIDが衝突しないよう新しいIDを割り当てる。
        // 使用中のIDと 0 を避けるため、UINT32_MAX があっても溢れない。
        std::set<std::uint32_t> usedIds;
        for (const Entity& entity : entities) {
            usedIds.insert(entity.id);
        }
        constexpr std::uint32_t kIdMax = std::numeric_limits<std::uint32_t>::max();
        std::uint32_t nextCandidate = 1;
        for (const Entity& entity : entities) {
            if (entity.id != kIdMax) {
                nextCandidate = std::max(nextCandidate, entity.id + 1);
            }
        }
        const auto allocateId = [&usedIds, &nextCandidate]() {
            while (usedIds.count(nextCandidate) != 0) {
                nextCandidate = nextCandidate == kIdMax ? 1 : nextCandidate + 1;
            }
            const std::uint32_t allocated = nextCandidate;
            usedIds.insert(allocated);
            nextCandidate = allocated == kIdMax ? 1 : allocated + 1;
            return allocated;
        };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> idMap;
        for (const Entity& entity : nested) {
            idMap.emplace_back(entity.id, allocateId());
        }
        const auto mapId = [&idMap](std::uint32_t oldId) {
            for (const auto& [oldId2, newId] : idMap) {
                if (oldId2 == oldId) {
                    return newId;
                }
            }
            return oldId;
        };
        // 名前解決用に、展開前の名前→新しいIDの対応を残す。
        std::vector<std::pair<std::string, std::uint32_t>> nameToNewId;
        for (const Entity& entity : nested) {
            nameToNewId.emplace_back(entity.name, mapId(entity.id));
        }
        std::vector<Entity> inserted;
        for (const Entity& source : nested) {
            Entity copy = source;
            copy.id = mapId(source.id);
            if (source.id == nestedRootId) {
                copy.parentId = keptParentId;
                copy.name = keptName;
                copy.transform = keptTransform;
                copy.prefabPath = UnifyPrefabPathSeparators(linkPath);
            } else {
                copy.parentId = mapId(copy.parentId);
            }
            inserted.push_back(std::move(copy));
        }
        // 名前を一覧内で一意にし、展開内を指すIK対象を張り替える。
        for (Entity& copy : inserted) {
            const auto nameTaken = [&](const std::string& name) {
                for (const Entity& other : entities) {
                    if (other.name == name) {
                        return true;
                    }
                }
                for (const Entity& other : inserted) {
                    if (&other != &copy && other.name == name) {
                        return true;
                    }
                }
                return false;
            };
            if (nameTaken(copy.name)) {
                const std::string baseName = copy.name;
                for (int suffix = 1;; ++suffix) {
                    const std::string renamed = baseName + " (" + std::to_string(suffix) + ")";
                    if (!nameTaken(renamed)) {
                        copy.name = renamed;
                        break;
                    }
                }
            }
        }
        const auto remapTargetName = [&](std::string& targetName) {
            if (targetName.empty()) {
                return;
            }
            for (const auto& [name, newId] : nameToNewId) {
                if (name != targetName) {
                    continue;
                }
                for (const Entity& copy : inserted) {
                    if (copy.id == newId) {
                        targetName = copy.name;
                        return;
                    }
                }
                return;
            }
        };
        for (Entity& copy : inserted) {
            if (!copy.animator) {
                continue;
            }
            remapTargetName(copy.animator->lookAtTargetName);
            for (IkChain& chain : copy.animator->ikChains) {
                remapTargetName(chain.targetName);
            }
        }
        // 旧サブツリー→挿入エンティティの対応を名前の出現順で作る。
        // SerializePrefab が生成するプレースホルダはネスト先と同名・同順になる。
        std::map<std::uint32_t, std::uint32_t> oldToNewId;
        oldToNewId[candidateId] = mapId(nestedRootId);
        {
            std::map<std::string, std::vector<std::uint32_t>> nestedByName;
            for (const Entity& entity : nested) {
                if (entity.id != nestedRootId) {
                    nestedByName[entity.name].push_back(mapId(entity.id));
                }
            }
            std::map<std::string, std::size_t> counters;
            for (const auto& [oldId, oldName] : oldMembers) {
                const auto it = nestedByName.find(oldName);
                if (it == nestedByName.end()) {
                    continue;
                }
                const std::size_t index = counters[oldName]++;
                if (index < it->second.size()) {
                    oldToNewId[oldId] = it->second[index];
                }
            }
        }
        // 外側の参照のうち、展開前に旧サブツリーへ解決されていたものを
        // 対応する挿入エンティティの名前へ張り替える（展開で名前が
        // 一意化されても、参照先が別の同名エンティティへ移らないように）。
        const auto insertedName = [&inserted](std::uint32_t newId) -> const std::string* {
            for (const Entity& copy : inserted) {
                if (copy.id == newId) {
                    return &copy.name;
                }
            }
            return nullptr;
        };
        const auto remapOuterTargetName = [&](std::string& targetName) {
            if (targetName.empty()) {
                return;
            }
            std::uint32_t resolvedId = 0;
            bool found = false;
            for (const auto& [name, id] : preOrder) {
                if (name == targetName) {
                    resolvedId = id;
                    found = true;
                    break;
                }
            }
            if (!found) {
                return;
            }
            const auto it = oldToNewId.find(resolvedId);
            if (it == oldToNewId.end()) {
                return;
            }
            if (const std::string* newName = insertedName(it->second)) {
                targetName = *newName;
            }
        };
        for (Entity& outer : entities) {
            if (!outer.animator) {
                continue;
            }
            remapOuterTargetName(outer.animator->lookAtTargetName);
            for (IkChain& chain : outer.animator->ikChains) {
                remapOuterTargetName(chain.targetName);
            }
        }
        // 挿入した全エンティティを展開済みとして登録する。再帰展開で
        // ネスト先のネストも済んでいるため、二度と展開対象にしない。
        for (Entity& copy : inserted) {
            expandedRoots.insert(copy.id);
            entities.push_back(std::move(copy));
        }
        if (entities.size() > 20000) {
            Core::LogError("Prefab expand failed: too many entities");
            return false;
        }
    }
}

} // namespace

std::string Scene::SerializePrefab(std::uint32_t rootId) const {
    const Entity* root = FindEntity(rootId);
    if (!root) {
        return {};
    }
    Json prefab;
    prefab["version"] = 1;
    prefab["name"] = root->name;
    prefab["entities"] = Json::array();
    for (std::uint32_t id : CollectSubtreeIds(m_entities, rootId)) {
        Entity copy = *FindEntity(id);
        if (id == rootId) {
            copy.parentId = 0;
            copy.prefabPath.clear();
        }
        prefab["entities"].push_back(EntityToJson(copy));
    }
    return prefab.dump(2, ' ', false, Json::error_handler_t::replace);
}

std::uint32_t Scene::InstantiatePrefab(const std::string& prefabJsonText,
                                       const std::string& prefabPath, std::uint32_t parentId,
                                       const PrefabLoader& loader) {
    // 空のパスではリンク付きインスタンスを作れないため失敗として扱う。
    if (prefabPath.empty()) {
        Core::LogError("InstantiatePrefab failed: empty prefab path");
        return 0;
    }
    std::vector<Entity> entities;
    std::uint32_t rootId = 0;
    if (!ParsePrefabEntities(prefabJsonText, entities, rootId)) {
        return 0;
    }
    if (!ExpandNestedPrefabs(entities, loader, {NormalizePrefabPath(prefabPath)}, 0)) {
        return 0;
    }
    // 存在しない親への配置は AppendSubtreeCopy 側でルート配置に落とす。
    // 配置に失敗した場合はシーンを変更しない（AppendSubtreeCopy が保証する）。
    const std::uint32_t newRootId = AppendSubtreeCopy(entities, rootId, parentId);
    if (newRootId == 0) {
        Core::LogError("InstantiatePrefab failed: could not place prefab entities");
        return 0;
    }
    if (Entity* placed = FindEntity(newRootId)) {
        placed->prefabPath = UnifyPrefabPathSeparators(prefabPath);
    }
    return newRootId;
}

std::uint32_t Scene::ReplacePrefabInstance(std::uint32_t instanceRootId,
                                           const std::string& prefabJsonText,
                                           const PrefabLoader& loader) {
    const Entity* current = FindEntity(instanceRootId);
    if (!current || current->prefabPath.empty()) {
        return 0;
    }
    // 置き換えに失敗しても元のインスタンスを残せるよう、先に展開まで済ませる。
    std::vector<Entity> entities;
    std::uint32_t rootId = 0;
    if (!ParsePrefabEntities(prefabJsonText, entities, rootId)) {
        return 0;
    }
    const std::string prefabPath = current->prefabPath;
    if (!ExpandNestedPrefabs(entities, loader, {NormalizePrefabPath(prefabPath)}, 0)) {
        return 0;
    }
    const std::string keptName = current->name;
    const std::uint32_t keptParentId = current->parentId;
    const TransformComponent keptTransform = current->transform;

    // 置き換え前にインスタンス内へ解決されていた外部参照を控える
    // （置き換え後に同じ相手を指し続けるよう張り替えるため）。
    const std::vector<std::uint32_t> oldSubtree = CollectSubtreeIds(m_entities, instanceRootId);
    const std::set<std::uint32_t> oldSubtreeSet(oldSubtree.begin(), oldSubtree.end());
    struct ExternalRef {
        std::uint32_t entityId = 0;
        bool isChain = false;
        std::size_t chainIndex = 0;
        std::uint32_t resolvedOldId = 0;
    };
    std::vector<ExternalRef> externalRefs;
    std::vector<std::pair<std::uint32_t, std::string>> oldMembers;
    for (std::uint32_t oldId : oldSubtree) {
        if (const Entity* oldEntity = FindEntity(oldId)) {
            oldMembers.emplace_back(oldId, oldEntity->name);
        }
    }
    for (const Entity& entity : m_entities) {
        if (oldSubtreeSet.count(entity.id) != 0 || !entity.animator) {
            continue;
        }
        const auto recordRef = [this, &externalRefs, &oldSubtreeSet](
                                   std::uint32_t entityId, bool isChain, std::size_t chainIndex,
                                   const std::string& targetName) {
            if (targetName.empty()) {
                return;
            }
            const Entity* resolved = FindEntityByName(targetName);
            if (resolved && oldSubtreeSet.count(resolved->id) != 0) {
                externalRefs.push_back({entityId, isChain, chainIndex, resolved->id});
            }
        };
        recordRef(entity.id, false, 0, entity.animator->lookAtTargetName);
        for (std::size_t i = 0; i < entity.animator->ikChains.size(); ++i) {
            recordRef(entity.id, true, i, entity.animator->ikChains[i].targetName);
        }
    }
    // 配置に失敗した場合に元へ戻せるよう、旧インスタンスを控える。
    std::vector<Entity> backup;
    for (std::uint32_t oldId : oldSubtree) {
        if (const Entity* oldEntity = FindEntity(oldId)) {
            backup.push_back(*oldEntity);
        }
    }
    const std::uint32_t savedNextId = m_nextId;

    DestroyEntity(instanceRootId);
    const std::uint32_t newRootId = AppendSubtreeCopy(entities, rootId, keptParentId);
    if (newRootId == 0) {
        // 失敗時は元のインスタンスを復元し、シーンを変更しない。
        for (Entity& entity : backup) {
            m_entities.push_back(std::move(entity));
        }
        m_nextId = savedNextId;
        Core::LogError("ReplacePrefabInstance failed: original instance restored");
        return 0;
    }
    Entity* placed = FindEntity(newRootId);
    if (!placed) {
        return 0;
    }
    const std::string copiedRootName = placed->name;
    // 保持名が別のエンティティと衝突する場合は連番で一意化する。
    std::string finalName = keptName;
    const auto nameTakenByOther = [this, newRootId](const std::string& candidate) {
        for (const Entity& other : m_entities) {
            if (other.id != newRootId && other.name == candidate) {
                return true;
            }
        }
        return false;
    };
    if (nameTakenByOther(finalName)) {
        for (int suffix = 1;; ++suffix) {
            const std::string candidate = keptName + " (" + std::to_string(suffix) + ")";
            if (!nameTakenByOther(candidate)) {
                finalName = candidate;
                break;
            }
        }
    }
    placed->name = finalName;
    placed->transform = keptTransform;
    placed->prefabPath = prefabPath;
    // ルート名を戻したことで切れる内部参照を、保持名へ追随させる。
    if (finalName != copiedRootName) {
        for (std::uint32_t id : CollectSubtreeIds(m_entities, newRootId)) {
            Entity* entity = FindEntity(id);
            if (!entity || !entity->animator) {
                continue;
            }
            if (entity->animator->lookAtTargetName == copiedRootName) {
                entity->animator->lookAtTargetName = finalName;
            }
            for (IkChain& chain : entity->animator->ikChains) {
                if (chain.targetName == copiedRootName) {
                    chain.targetName = finalName;
                }
            }
        }
    }
    // 外部参照を、対応する新しいエンティティの名前へ張り替える。
    // 対応は名前の出現順で作る（配置元の並びと配置後の並びは同じ順序になる）。
    if (!externalRefs.empty()) {
        const std::vector<std::uint32_t> sourceBfs = CollectSubtreeIds(entities, rootId);
        const std::vector<std::uint32_t> newBfs = CollectSubtreeIds(m_entities, newRootId);
        if (sourceBfs.size() == newBfs.size()) {
            std::map<std::string, std::vector<std::uint32_t>> newBySourceName;
            for (std::size_t i = 0; i < sourceBfs.size(); ++i) {
                if (const Entity* source = FindInList(entities, sourceBfs[i])) {
                    newBySourceName[source->name].push_back(newBfs[i]);
                }
            }
            std::map<std::uint32_t, std::uint32_t> oldToNewId;
            oldToNewId[instanceRootId] = newRootId;
            std::map<std::string, std::size_t> counters;
            for (const auto& [oldId, oldName] : oldMembers) {
                if (oldId == instanceRootId) {
                    continue;
                }
                const auto it = newBySourceName.find(oldName);
                if (it == newBySourceName.end()) {
                    continue;
                }
                const std::size_t index = counters[oldName]++;
                if (index < it->second.size()) {
                    oldToNewId[oldId] = it->second[index];
                }
            }
            for (const ExternalRef& ref : externalRefs) {
                const auto it = oldToNewId.find(ref.resolvedOldId);
                if (it == oldToNewId.end()) {
                    continue;
                }
                Entity* entity = FindEntity(ref.entityId);
                const Entity* target = FindEntity(it->second);
                if (!entity || !entity->animator || !target) {
                    continue;
                }
                if (ref.isChain) {
                    if (ref.chainIndex < entity->animator->ikChains.size()) {
                        entity->animator->ikChains[ref.chainIndex].targetName = target->name;
                    }
                } else {
                    entity->animator->lookAtTargetName = target->name;
                }
            }
        }
    }
    return newRootId;
}

bool Scene::UnpackPrefabInstance(std::uint32_t instanceRootId) {
    Entity* entity = FindEntity(instanceRootId);
    if (!entity || entity->prefabPath.empty()) {
        return false;
    }
    entity->prefabPath.clear();
    return true;
}

std::uint32_t Scene::FindPrefabInstanceRoot(std::uint32_t id) const {
    std::vector<std::uint32_t> visited;
    const Entity* current = FindEntity(id);
    while (current) {
        if (std::find(visited.begin(), visited.end(), current->id) != visited.end()) {
            break;
        }
        visited.push_back(current->id);
        if (!current->prefabPath.empty()) {
            return current->id;
        }
        current = current->parentId != 0 ? FindEntity(current->parentId) : nullptr;
    }
    return 0;
}

void Scene::CreateDefaultScene() {
    Clear();
    name = "Untitled";

    Entity& camera = CreateEntity("Main Camera");
    camera.transform.position = {0.0f, 3.0f, -8.0f};
    camera.transform.rotation = {0.26f, 0.0f, 0.0f};
    camera.camera = CameraComponent{1.0471975f, true};

    Entity& light = CreateEntity("Directional Light");
    light.transform.rotation = {0.9f, -0.5f, 0.0f};
    light.light = LightComponent{};

    Entity& ground = CreateEntity("Ground");
    ground.transform.scale = {20.0f, 1.0f, 20.0f};
    ground.meshRenderer = MeshRendererComponent{MeshType::Plane, {0.9f, 0.95f, 1.0f, 1.0f}, true, 10.0f};
    // 地面の当たり判定（上面が y=0 になるよう少し下に置く。大きさはscaleで拡縮される）。
    ColliderComponent groundCollider;
    groundCollider.size = {1.0f, 0.5f, 1.0f};
    groundCollider.offset = {0.0f, -0.25f, 0.0f};
    ground.collider = groundCollider;

    Entity& cube = CreateEntity("Cube");
    cube.transform.position = {0.0f, 0.5f, 0.0f};
    cube.meshRenderer = MeshRendererComponent{MeshType::Cube, {0.9f, 0.35f, 0.3f, 1.0f}, false, 1.0f};
    cube.collider = ColliderComponent{};

    Entity& child = CreateEntity("Child Cube", cube.id);
    child.transform.position = {1.2f, 0.8f, 0.0f};
    child.transform.scale = {0.5f, 0.5f, 0.5f};
    child.meshRenderer = MeshRendererComponent{MeshType::Cube, {0.35f, 0.85f, 0.45f, 1.0f}, false, 1.0f};

    Entity& sphere = CreateEntity("Sphere");
    sphere.transform.position = {2.2f, 0.5f, 1.0f};
    sphere.meshRenderer = MeshRendererComponent{MeshType::Sphere, {0.35f, 0.55f, 0.95f, 1.0f}, false, 1.0f};

    Entity& coin = CreateEntity("Coin");
    coin.transform.position = {-2.2f, 0.9f, -1.0f};
    coin.transform.rotation = {1.57f, 0.4f, 0.0f};
    coin.transform.scale = {1.0f, 0.12f, 1.0f};
    coin.meshRenderer = MeshRendererComponent{MeshType::Cylinder, {1.0f, 0.82f, 0.25f, 1.0f}, false, 1.0f};
    coin.rotator = RotatorComponent{{0.0f, 120.0f, 0.0f}};
    // コインはトリガー（触れたことをスクリプトで検出できる）。
    ColliderComponent coinCollider;
    coinCollider.shape = ColliderShape::Sphere;
    coinCollider.radius = 0.6f;
    coinCollider.isTrigger = true;
    coin.collider = coinCollider;

    // テキスト描画のサンプル。
    Entity& titleText = CreateEntity("Title Text");
    titleText.transform.position = {-2.5f, 2.2f, 0.0f};
    TextRendererComponent title;
    title.text = "MuDX Engine";
    title.size = 0.6f;
    title.color = {1.0f, 1.0f, 1.0f, 1.0f};
    titleText.textRenderer = title;

    // パーティクルのサンプル: 噴水のように吹き上がる。
    Entity& fountain = CreateEntity("Fountain");
    fountain.transform.position = {-2.2f, 0.1f, 1.5f};
    ParticleEmitterComponent fountainEmitter;
    fountainEmitter.emissionRate = 30.0f;
    fountainEmitter.speedMin = 2.5f;
    fountainEmitter.speedMax = 4.0f;
    fountainEmitter.spreadAngle = 12.0f;
    fountainEmitter.gravity = {0.0f, -5.0f, 0.0f};
    fountainEmitter.startColor = {0.4f, 0.7f, 1.0f, 0.9f};
    fountainEmitter.endColor = {0.2f, 0.4f, 1.0f, 0.0f};
    fountainEmitter.startSize = 0.18f;
    fountainEmitter.endSize = 0.05f;
    fountain.particleEmitter = fountainEmitter;

    // 物理のサンプル: Playすると落下して跳ねるボール。
    Entity& ball = CreateEntity("Ball");
    ball.transform.position = {0.5f, 3.0f, 2.0f};
    ball.meshRenderer = MeshRendererComponent{MeshType::Sphere, {0.95f, 0.5f, 0.85f, 1.0f}, false, 1.0f};
    ColliderComponent ballCollider;
    ballCollider.shape = ColliderShape::Sphere;
    ballCollider.radius = 0.5f;
    ball.collider = ballCollider;
    RigidbodyComponent ballBody;
    ballBody.bounciness = 0.45f;
    ball.rigidbody = ballBody;

    // 2Dスプライトのサンプル（テクスチャなしの色付き四角形）。
    Entity& sprite = CreateEntity("Sprite");
    sprite.transform.position = {0.8f, 1.7f, -1.5f};
    SpriteRendererComponent spriteRenderer;
    spriteRenderer.color = {1.0f, 0.9f, 0.4f, 1.0f};
    spriteRenderer.size = {1.6f, 1.6f};
    sprite.spriteRenderer = spriteRenderer;
}

} // namespace MuDX::Engine
