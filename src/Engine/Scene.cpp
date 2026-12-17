#include "Scene.h"

#include <algorithm>
#include <cmath>

#include "../Core/Log.h"
#include "nlohmann/json.hpp"

namespace MuDX::Engine {

namespace {

using Json = nlohmann::json;

Json Vec3ToJson(Core::Vec3 v) {
    return Json::array({v.x, v.y, v.z});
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
    return value;
}

Json Vec2ToJson(Core::Vec2 v) {
    return Json::array({v.x, v.y});
}

// 型が合わない値で例外にならないよう、型を確認してから読む（手書きJSON対策）。
float FloatFromJson(const Json& json, const char* key, float fallback) {
    if (!json.is_object() || !json.contains(key) || !json[key].is_number()) {
        return fallback;
    }
    const float value = json[key].get<float>();
    return std::isfinite(value) ? value : fallback;
}

// 整数値を型確認付きで読む（型違いの手書きJSONでシーン全体を落とさない）。
int IntFromJson(const Json& json, const char* key, int fallback) {
    const auto it = json.find(key);
    if (it == json.end() || !it->is_number()) {
        return fallback;
    }
    return it->get<int>();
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
    return value;
}

Json ColorToJson(Core::Color c) {
    return Json::array({c.r, c.g, c.b, c.a});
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

} // namespace

Entity& Scene::CreateEntity(const std::string& name, std::uint32_t parentId) {
    Entity entity;
    entity.id = m_nextId++;
    // 名前参照（IK対象・スクリプトの名前検索）が曖昧にならないよう、
    // 既存の名前と重なる場合は " (1)" 形式の連番を付けて一意にする。
    entity.name = name;
    if (FindEntityByName(entity.name)) {
        for (int suffix = 1;; ++suffix) {
            const std::string candidate = name + " (" + std::to_string(suffix) + ")";
            if (!FindEntityByName(candidate)) {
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
// 参照は「最初に一致したエンティティ」へ解決されるため、改名対象が
// その解決先である場合だけ参照を書き換える（同名が複数ある場合に、
// 別の同名エンティティへの参照を誤って付け替えないため）。
void Scene::RenameEntity(std::uint32_t id, const std::string& newName) {
    Entity* entity = FindEntity(id);
    if (!entity || entity->name == newName) {
        return;
    }
    const std::string oldName = entity->name;
    const Entity* resolved = FindEntityByName(oldName);
    const bool followsReferences = resolved && resolved->id == id;
    entity->name = newName;
    if (!followsReferences) {
        return;
    }
    for (Entity& other : m_entities) {
        if (!other.animator) {
            continue;
        }
        if (other.animator->lookAtTargetName == oldName) {
            other.animator->lookAtTargetName = newName;
        }
        for (IkChain& chain : other.animator->ikChains) {
            if (chain.targetName == oldName) {
                chain.targetName = newName;
            }
        }
    }
}

std::uint32_t Scene::AppendSubtreeCopy(const std::vector<Entity>& sourceEntities,
                                       std::uint32_t sourceRootId, std::uint32_t parentId) {
    const auto findSource = [&sourceEntities](std::uint32_t id) -> const Entity* {
        for (const Entity& entity : sourceEntities) {
            if (entity.id == id) {
                return &entity;
            }
        }
        return nullptr;
    };
    if (!findSource(sourceRootId)) {
        return 0;
    }
    // 対象と子孫を集める（親が先に来る順序で。循環でも重複で増えないよう防ぐ）。
    std::vector<std::uint32_t> sources{sourceRootId};
    for (std::size_t i = 0; i < sources.size(); ++i) {
        for (const Entity& entity : sourceEntities) {
            if (entity.parentId == sources[i] &&
                std::find(sources.begin(), sources.end(), entity.id) == sources.end()) {
                sources.push_back(entity.id);
            }
        }
    }
    // 新しいIDを割り当て、親子関係を張り替える。ルートの親は指定された親にする。
    std::vector<std::pair<std::uint32_t, std::uint32_t>> idMap;
    for (std::uint32_t sourceId : sources) {
        idMap.emplace_back(sourceId, m_nextId++);
    }
    const auto mapId = [&idMap](std::uint32_t oldId) {
        for (const auto& [oldId2, newId] : idMap) {
            if (oldId2 == oldId) {
                return newId;
            }
        }
        return oldId;
    };
    std::vector<Entity> copies;
    for (std::uint32_t sourceId : sources) {
        Entity copy = *findSource(sourceId);
        copy.id = mapId(sourceId);
        copy.parentId = sourceId == sourceRootId ? parentId : mapId(copy.parentId);
        copies.push_back(std::move(copy));
    }
    // 複製側の名前を一意にする。同名のままだと名前参照（IK対象等）が
    // 元のエンティティへ解決されてしまい、複製側を指せなくなるため。
    for (Entity& copy : copies) {
        const auto nameTaken = [&](const std::string& candidate) {
            if (FindEntityByName(candidate)) {
                return true;
            }
            for (const Entity& other : copies) {
                if (&other != &copy && other.name == candidate) {
                    return true;
                }
            }
            return false;
        };
        if (nameTaken(copy.name)) {
            const std::string baseName = copy.name;
            for (int suffix = 1;; ++suffix) {
                const std::string candidate = baseName + " (" + std::to_string(suffix) + ")";
                if (!nameTaken(candidate)) {
                    copy.name = candidate;
                    break;
                }
            }
        }
    }
    // サブツリー内のエンティティを指していたIK対象を、複製側へ張り替える。
    // 参照名は複製元の一覧で解決し、その解決先が複製対象に含まれる場合だけ張り替える
    // （対象外への参照は名前のまま残し、配置先シーンで解決される）。
    const auto remapTargetName = [&](std::string& targetName) {
        if (targetName.empty()) {
            return;
        }
        const Entity* resolved = nullptr;
        for (const Entity& entity : sourceEntities) {
            if (entity.name == targetName) {
                resolved = &entity;
                break;
            }
        }
        if (!resolved) {
            return;
        }
        const std::uint32_t mappedId = mapId(resolved->id);
        if (mappedId == resolved->id) {
            return; // 複製対象外への参照はそのまま
        }
        for (const Entity& copy : copies) {
            if (copy.id == mappedId) {
                targetName = copy.name;
                return;
            }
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
    // 子孫を集めてから一括で消す。循環した親子関係でも無限に増えないよう重複を防ぐ。
    std::vector<std::uint32_t> toRemove{id};
    for (std::size_t i = 0; i < toRemove.size(); ++i) {
        for (const Entity& entity : m_entities) {
            if (entity.parentId == toRemove[i] &&
                std::find(toRemove.begin(), toRemove.end(), entity.id) == toRemove.end()) {
                toRemove.push_back(entity.id);
            }
        }
    }
    std::erase_if(m_entities, [&toRemove](const Entity& entity) {
        return std::find(toRemove.begin(), toRemove.end(), entity.id) != toRemove.end();
    });
}

void Scene::Clear() {
    m_entities.clear();
    m_nextId = 1;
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

const Entity* Scene::FindMainCamera() const {
    for (const Entity& entity : m_entities) {
        if (entity.camera && entity.camera->isMain) {
            return &entity;
        }
    }
    return nullptr;
}

const Entity* Scene::FindLight() const {
    for (const Entity& entity : m_entities) {
        if (entity.light) {
            return &entity;
        }
    }
    return nullptr;
}

const Entity* Scene::FindShadowLight() const {
    for (const Entity& entity : m_entities) {
        if (entity.light && entity.light->castShadow) {
            return &entity;
        }
    }
    return nullptr;
}

bool Scene::GetMainCameraProjection(float aspect, Core::Mat4& outView,
                                    Core::Mat4& outProjection) const {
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
    if (mainCamera->camera->orthographic) {
        const float halfHeight = std::max(mainCamera->camera->orthoHalfHeight, 0.01f);
        outProjection = Core::Mat4OrthographicLH(halfHeight * 2.0f * aspect, halfHeight * 2.0f,
                                                 0.1f, 200.0f);
    } else {
        outProjection = Core::Mat4PerspectiveFovLH(mainCamera->camera->fovY, aspect, 0.1f, 200.0f);
    }
    return true;
}

void Scene::Update(float deltaTime) {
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

// 自分または祖先のうち、Rigidbodyを持つ最も近いエンティティを探す。
Entity* FindBody(Scene& scene, Entity& entity) {
    for (Entity* current = &entity; current; current = scene.FindEntity(current->parentId)) {
        if (current->rigidbody) {
            return current;
        }
        if (current->parentId == 0) {
            break;
        }
    }
    return nullptr;
}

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
    const Core::Vec3 half{entity.collider->size.x * 0.5f, entity.collider->size.y * 0.5f,
                          entity.collider->size.z * 0.5f};
    result.halfExtents = {
        half.x * std::abs(world.m[0][0]) + half.y * std::abs(world.m[1][0]) +
            half.z * std::abs(world.m[2][0]),
        half.x * std::abs(world.m[0][1]) + half.y * std::abs(world.m[1][1]) +
            half.z * std::abs(world.m[2][1]),
        half.x * std::abs(world.m[0][2]) + half.y * std::abs(world.m[1][2]) +
            half.z * std::abs(world.m[2][2]),
    };
    result.radius = entity.collider->radius * std::max({scale.x, scale.y, scale.z});
    result.isValid = IsFiniteVec3(result.center) && IsFiniteVec3(result.halfExtents) &&
                     std::isfinite(result.radius);
    return result;
}

WorldCollider MakeWorldCollider(Scene& scene, Entity& entity,
                                const std::set<std::uint32_t>& movedIds) {
    WorldCollider result;
    result.entity = &entity;
    result.body = FindBody(scene, entity);
    const ColliderGeometry geometry = ComputeColliderGeometry(entity, scene.GetWorldMatrix(entity));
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
    if (!m_prevColliderCenters.empty()) {
        for (Entity& entity : m_entities) {
            if (!entity.collider) {
                continue;
            }
            const Core::Mat4 world = GetWorldMatrix(entity);
            const Core::Vec3 center =
                Core::Mat4TransformPoint(world, entity.collider->offset);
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
    for (Entity& entity : m_entities) {
        if (entity.collider) {
            const WorldCollider collider = MakeWorldCollider(*this, entity, m_stepMovedIds);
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
    std::vector<WorldCollider> colliders;
    for (Entity& entity : m_entities) {
        if (entity.collider) {
            colliders.push_back(MakeWorldCollider(*this, entity, m_stepMovedIds));
        }
    }
    constexpr float kContactSlack = 0.001f;
    std::set<std::pair<std::uint32_t, std::uint32_t>> finalPairs;
    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> finalPairTriggers;
    for (std::size_t i = 0; i < colliders.size(); ++i) {
        for (std::size_t j = i + 1; j < colliders.size(); ++j) {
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

    // 重力と速度で動かす。親子の剛体で重力が二重にならないよう、
    // 開始時点のワールド位置を控えてから「開始位置 + 自分の速度×dt」へ置く。
    std::vector<Core::Vec3> beforePositions;
    beforePositions.reserve(m_entities.size());
    for (const Entity& entity : m_entities) {
        beforePositions.push_back(GetWorldPosition(entity));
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
        SetWorldPosition(entity, beforePositions[i] + entity.rigidbody->velocity * deltaTime);
    }

    // 解決を2回繰り返して、角に挟まった場合の押し戻し不足を減らす。
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<WorldCollider> colliders;
        for (Entity& entity : m_entities) {
            if (entity.collider) {
                colliders.push_back(MakeWorldCollider(*this, entity, m_stepMovedIds));
            }
        }
        const auto refreshCenters = [this, &colliders](Entity* movedBody) {
            // 押し戻しで動いた剛体とその子孫のコライダ中心を作り直す。
            for (WorldCollider& collider : colliders) {
                if (collider.body == movedBody || collider.entity == movedBody) {
                    const Core::Mat4 world = GetWorldMatrix(*collider.entity);
                    collider.center =
                        Core::Mat4TransformPoint(world, collider.entity->collider->offset);
                }
            }
        };
        for (std::size_t i = 0; i < colliders.size(); ++i) {
            for (std::size_t j = i + 1; j < colliders.size(); ++j) {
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
                if (a.isDynamic && b.isDynamic) {
                    SetWorldPosition(*targetA,
                                     GetWorldPosition(*targetA) + normal * (penetration * 0.5f));
                    SetWorldPosition(*targetB,
                                     GetWorldPosition(*targetB) - normal * (penetration * 0.5f));
                } else if (a.isDynamic) {
                    SetWorldPosition(*targetA,
                                     GetWorldPosition(*targetA) + normal * penetration);
                } else if (b.isDynamic) {
                    SetWorldPosition(*targetB,
                                     GetWorldPosition(*targetB) - normal * penetration);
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
            {"materialRoughness", entity.meshRenderer->materialRoughness},
            {"materialMetallic", entity.meshRenderer->materialMetallic},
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
        item["light"] = {
            {"color", ColorToJson(entity.light->color)},
            {"intensity", entity.light->intensity},
            {"castShadow", entity.light->castShadow},
            {"shadowStrength", entity.light->shadowStrength},
            {"shadowDistance", entity.light->shadowDistance},
            {"shadowMapSize", entity.light->shadowMapSize},
            {"ambientStrength", entity.light->ambientStrength},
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
    return item;
}

} // namespace

std::string Scene::Serialize() const {
    Json root;
    root["version"] = 17;
    root["name"] = name;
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
    entity.id = item.value("id", 0u);
    entity.name = item.value("name", std::string("Entity"));
    entity.parentId = item.value("parent", 0u);
    // プレハブリンク（v17以降。旧形式には無いので空＝通常エンティティ）。
    entity.prefabPath = StringFromJson(item, "prefab", std::string{});
    entity.transform.position = Vec3FromJson(item.value("position", Json()), {});
    entity.transform.rotation = Vec3FromJson(item.value("rotation", Json()), {});
    entity.transform.scale = Vec3FromJson(item.value("scale", Json()), {1.0f, 1.0f, 1.0f});
    if (item.contains("mesh")) {
        MeshRendererComponent mesh;
        mesh.mesh = MeshTypeFromString(item["mesh"].value("type", std::string("Cube")));
        mesh.color = ColorFromJson(item["mesh"].value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        mesh.checkerTexture = item["mesh"].value("checker", false);
        mesh.uvRepeat = item["mesh"].value("uvRepeat", 1.0f);
        mesh.texturePath = item["mesh"].value("texture", std::string{});
        mesh.modelPath = item["mesh"].value("model", std::string{});
        // v15以前にはマテリアル上書きが無いため、既定値（-1）で読む。
        mesh.materialRoughness = std::clamp(
            FloatFromJson(item["mesh"], "materialRoughness", -1.0f), -1.0f, 1.0f);
        mesh.materialMetallic = std::clamp(
            FloatFromJson(item["mesh"], "materialMetallic", -1.0f), -1.0f, 1.0f);
        entity.meshRenderer = mesh;
    }
    if (item.contains("sprite")) {
        SpriteRendererComponent sprite;
        sprite.texturePath = item["sprite"].value("texture", std::string{});
        sprite.color = ColorFromJson(item["sprite"].value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        sprite.size = Vec2FromJson(item["sprite"].value("size", Json()), {1.0f, 1.0f});
        sprite.flipX = item["sprite"].value("flipX", false);
        sprite.flipY = item["sprite"].value("flipY", false);
        sprite.sortingOrder = item["sprite"].value("sortingOrder", 0);
        entity.spriteRenderer = sprite;
    }
    if (item.contains("text")) {
        TextRendererComponent text;
        text.text = item["text"].value("text", std::string{"Text"});
        text.fontPath = item["text"].value("font", std::string{});
        text.size = std::clamp(item["text"].value("size", 0.5f), 0.01f, 100.0f);
        text.color = ColorFromJson(item["text"].value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
        const int alignment = item["text"].value("alignment", 0);
        text.alignment = alignment == 1 ? TextAlignment::Center
                         : alignment == 2 ? TextAlignment::Right
                                          : TextAlignment::Left;
        text.sortingOrder = item["text"].value("sortingOrder", 0);
        entity.textRenderer = text;
    }
    if (item.contains("audio")) {
        AudioSourceComponent audio;
        audio.clipPath = item["audio"].value("clip", std::string{});
        audio.volume = std::clamp(item["audio"].value("volume", 1.0f), 0.0f, 4.0f);
        audio.pitch = std::clamp(item["audio"].value("pitch", 1.0f), 0.25f, 4.0f);
        audio.loop = item["audio"].value("loop", false);
        audio.playOnStart = item["audio"].value("playOnStart", true);
        entity.audioSource = audio;
    }
    if (item.contains("particle")) {
        const Json& node = item["particle"];
        ParticleEmitterComponent particle;
        particle.texturePath = node.value("texture", std::string{});
        particle.maxParticles = std::clamp(node.value("maxParticles", 500), 1, 10000);
        particle.emissionRate = std::clamp(node.value("emissionRate", 20.0f), 0.0f, 10000.0f);
        particle.burstCount = std::clamp(node.value("burstCount", 0), 0, 10000);
        particle.lifetimeMin = std::clamp(node.value("lifetimeMin", 0.5f), 0.01f, 100.0f);
        particle.lifetimeMax = std::clamp(node.value("lifetimeMax", 1.5f), particle.lifetimeMin, 100.0f);
        particle.speedMin = std::clamp(node.value("speedMin", 1.0f), 0.0f, 1000.0f);
        particle.speedMax = std::clamp(node.value("speedMax", 3.0f), particle.speedMin, 1000.0f);
        particle.direction = Vec3FromJson(node.value("direction", Json()), {0.0f, 1.0f, 0.0f});
        particle.spreadAngle = std::clamp(node.value("spreadAngle", 30.0f), 0.0f, 180.0f);
        particle.gravity = Vec3FromJson(node.value("gravity", Json()), {0.0f, -2.0f, 0.0f});
        particle.startSize = std::clamp(node.value("startSize", 0.3f), 0.0f, 100.0f);
        particle.endSize = std::clamp(node.value("endSize", 0.0f), 0.0f, 100.0f);
        particle.startColor = ColorFromJson(node.value("startColor", Json()), {1.0f, 0.85f, 0.3f, 1.0f});
        particle.endColor = ColorFromJson(node.value("endColor", Json()), {1.0f, 0.4f, 0.1f, 0.0f});
        particle.rotationSpeed = std::clamp(node.value("rotationSpeed", 0.0f), -3600.0f, 3600.0f);
        particle.loop = node.value("loop", true);
        particle.playOnStart = node.value("playOnStart", true);
        particle.worldSpace = node.value("worldSpace", true);
        particle.blendMode = node.value("blendMode", 1) == 0 ? ParticleBlendMode::Alpha
                                                             : ParticleBlendMode::Additive;
        particle.sortingOrder = node.value("sortingOrder", 10);
        entity.particleEmitter = particle;
    }
    if (item.contains("light")) {
        const Json& lightJson = item["light"];
        LightComponent light;
        light.color = ColorFromJson(
            lightJson.is_object() ? lightJson.value("color", Json()) : Json(),
            {1.0f, 1.0f, 1.0f, 1.0f});
        light.intensity = std::clamp(FloatFromJson(lightJson, "intensity", 1.0f), 0.0f, 5.0f);
        // v14以前のシーンには影設定が無いため、既定値（影あり）で読む。
        light.castShadow = BoolFromJson(lightJson, "castShadow", true);
        light.shadowStrength =
            std::clamp(FloatFromJson(lightJson, "shadowStrength", 1.0f), 0.0f, 1.0f);
        light.shadowDistance =
            std::clamp(FloatFromJson(lightJson, "shadowDistance", 40.0f), 1.0f, 500.0f);
        const int requestedMapSize = IntFromJson(lightJson, "shadowMapSize", 2048);
        light.shadowMapSize = requestedMapSize <= 1024 ? 1024
                              : requestedMapSize <= 2048 ? 2048
                                                         : 4096;
        light.ambientStrength =
            std::clamp(FloatFromJson(lightJson, "ambientStrength", 1.0f), 0.0f, 3.0f);
        entity.light = light;
    }
    if (item.contains("camera")) {
        CameraComponent camera;
        camera.fovY = item["camera"].value("fovY", 1.0471975f);
        camera.isMain = item["camera"].value("isMain", false);
        camera.orthographic = item["camera"].value("orthographic", false);
        camera.orthoHalfHeight = item["camera"].value("orthoHalfHeight", 5.0f);
        entity.camera = camera;
    }
    if (item.contains("rotator")) {
        RotatorComponent rotator;
        rotator.degreesPerSecond =
            Vec3FromJson(item["rotator"].value("degreesPerSecond", Json()), {0.0f, 90.0f, 0.0f});
        entity.rotator = rotator;
    }
    if (item.contains("collider")) {
        ColliderComponent collider;
        collider.shape =
            ColliderShapeFromString(item["collider"].value("shape", std::string("Box")));
        collider.size = Vec3FromJson(item["collider"].value("size", Json()), {1.0f, 1.0f, 1.0f});
        collider.radius = item["collider"].value("radius", 0.5f);
        collider.size = {std::max(collider.size.x, 0.0f),
                         std::max(collider.size.y, 0.0f),
                         std::max(collider.size.z, 0.0f)};
        if (!std::isfinite(collider.radius) || collider.radius < 0.0f) {
            collider.radius = 0.5f;
        }
        collider.offset = Vec3FromJson(item["collider"].value("offset", Json()), {});
        collider.isTrigger = item["collider"].value("trigger", false);
        entity.collider = collider;
    }
    if (item.contains("rigidbody")) {
        RigidbodyComponent rigidbody;
        rigidbody.velocity = Vec3FromJson(item["rigidbody"].value("velocity", Json()), {});
        rigidbody.useGravity = item["rigidbody"].value("gravity", true);
        rigidbody.bounciness = item["rigidbody"].value("bounciness", 0.0f);
        if (!std::isfinite(rigidbody.bounciness)) {
            rigidbody.bounciness = 0.0f;
        }
        rigidbody.bounciness = std::clamp(rigidbody.bounciness, 0.0f, 1.0f);
        entity.rigidbody = rigidbody;
    }
    if (item.contains("script")) {
        ScriptComponent script;
        script.scriptPath = item["script"].value("path", std::string{});
        entity.script = script;
    }
    if (item.contains("animator")) {
        const Json& animatorJson = item["animator"];
        AnimatorComponent animator;
        animator.idleEnabled = animatorJson.value("idle", true);
        animator.speed = std::clamp(animatorJson.value("speed", 1.0f), 0.0f, 10.0f);
        if (!std::isfinite(animator.speed)) {
            animator.speed = 1.0f; // clampはNaNを通すため個別に弾く
        }
        animator.blinkEnabled = animatorJson.value("blink", true);
        animator.motionPath = animatorJson.value("motion", std::string{});
        animator.clipName = animatorJson.value("clip", std::string{});
        animator.loop = animatorJson.value("loop", true);
        animator.playing = animatorJson.value("playing", true);
        animator.idleWithClip = animatorJson.value("idleWithClip", false);
        // ステートマシン（v10以降。旧形式には無いので空のまま＝従来動作）。
        animator.defaultState = animatorJson.value("defaultState", std::string{});
        if (animatorJson.contains("parameters") &&
            animatorJson["parameters"].is_array()) {
            for (const Json& parameterJson : animatorJson["parameters"]) {
                if (!parameterJson.is_object()) {
                    continue;
                }
                AnimatorParameter parameter;
                parameter.name = parameterJson.value("name", std::string{});
                const int type = parameterJson.value("type", 0);
                parameter.type =
                    type == 1 ? AnimatorParameterType::Bool
                    : type == 2 ? AnimatorParameterType::Trigger
                                : AnimatorParameterType::Float;
                parameter.defaultFloat = parameterJson.value("float", 0.0f);
                if (!std::isfinite(parameter.defaultFloat)) {
                    parameter.defaultFloat = 0.0f;
                }
                parameter.defaultBool = parameterJson.value("bool", false);
                animator.parameters.push_back(std::move(parameter));
            }
        }
        if (animatorJson.contains("states") && animatorJson["states"].is_array()) {
            for (const Json& stateJson : animatorJson["states"]) {
                if (!stateJson.is_object()) {
                    continue;
                }
                AnimationState state;
                state.name = stateJson.value("name", std::string{});
                state.motionPath = stateJson.value("motion", std::string{});
                state.clipName = stateJson.value("clip", std::string{});
                state.speed =
                    std::clamp(stateJson.value("speed", 1.0f), 0.0f, 10.0f);
                if (!std::isfinite(state.speed)) {
                    state.speed = 1.0f;
                }
                state.loop = stateJson.value("loop", true);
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
                    transitionJson.value("from", std::string{});
                transition.toState = transitionJson.value("to", std::string{});
                if (transitionJson.contains("conditions") &&
                    transitionJson["conditions"].is_array()) {
                    for (const Json& conditionJson :
                         transitionJson["conditions"]) {
                        if (!conditionJson.is_object()) {
                            continue;
                        }
                        TransitionCondition condition;
                        condition.parameter =
                            conditionJson.value("parameter", std::string{});
                        const int kind = conditionJson.value("kind", 4);
                        condition.kind =
                            kind == 0 ? TransitionConditionKind::FloatGreater
                            : kind == 1 ? TransitionConditionKind::FloatLess
                            : kind == 2 ? TransitionConditionKind::BoolTrue
                            : kind == 3 ? TransitionConditionKind::BoolFalse
                                        : TransitionConditionKind::Trigger;
                        condition.threshold =
                            conditionJson.value("threshold", 0.0f);
                        if (!std::isfinite(condition.threshold)) {
                            condition.threshold = 0.0f;
                        }
                        transition.conditions.push_back(std::move(condition));
                    }
                }
                transition.hasExitTime =
                    transitionJson.value("hasExitTime", false);
                transition.exitTime = std::clamp(
                    transitionJson.value("exitTime", 1.0f), 0.0f, 1.0f);
                if (!std::isfinite(transition.exitTime)) {
                    transition.exitTime = 1.0f;
                }
                transition.transitionDuration = std::clamp(
                    transitionJson.value("duration", 0.2f), 0.0f, 5.0f);
                if (!std::isfinite(transition.transitionDuration)) {
                    transition.transitionDuration = 0.2f;
                }
                // 割り込み可否（v14以降。旧形式には無いので false）。
                transition.canInterrupt =
                    BoolFromJson(transitionJson, "canInterrupt", false);
                animator.transitions.push_back(std::move(transition));
            }
        }
        // スプリングボーン（v11以降。旧形式には無いので空のまま＝無効）。
        animator.springEnabled = animatorJson.value("springEnabled", true);
        if (animatorJson.contains("springChains") &&
            animatorJson["springChains"].is_array()) {
            for (const Json& chainJson : animatorJson["springChains"]) {
                if (!chainJson.is_object()) {
                    continue;
                }
                SpringBoneChain chain;
                chain.rootBoneName = chainJson.value("root", std::string{});
                chain.stiffness =
                    std::clamp(chainJson.value("stiffness", 0.4f), 0.0f, 1.0f);
                chain.damping =
                    std::clamp(chainJson.value("damping", 0.25f), 0.0f, 1.0f);
                chain.gravityScale = std::clamp(
                    chainJson.value("gravityScale", 1.0f), -5.0f, 5.0f);
                chain.radius =
                    std::clamp(chainJson.value("radius", 0.02f), 0.0f, 1.0f);
                chain.enabled = chainJson.value("enabled", true);
                if (!std::isfinite(chain.stiffness) ||
                    !std::isfinite(chain.damping) ||
                    !std::isfinite(chain.gravityScale) ||
                    !std::isfinite(chain.radius)) {
                    continue;
                }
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
                collider.boneName = colliderJson.value("bone", std::string{});
                collider.offset =
                    Vec3FromJson(colliderJson.value("offset", Json()), {});
                collider.radius =
                    std::clamp(colliderJson.value("radius", 0.1f), 0.0f, 5.0f);
                if (!std::isfinite(collider.radius)) {
                    continue;
                }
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
}

} // namespace

bool Scene::Deserialize(const std::string& jsonText) {
    Json root = Json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        Core::LogError("Scene deserialize failed: invalid JSON");
        return false;
    }

    // 読み込みに失敗しても現在のシーンを壊さないよう、まず一時領域へ組み立てる。
    // 型の合わない値などは json ライブラリが例外を投げるため、捕捉して失敗として扱う。
    try {
        std::vector<Entity> loaded;
        std::uint32_t maxId = 0;
        if (root.contains("entities") && root["entities"].is_array()) {
            for (const Json& item : root["entities"]) {
                Entity entity;
                EntityFromJson(item, entity);
                maxId = std::max(maxId, entity.id);
                loaded.push_back(std::move(entity));
            }
        }

        // IDの重複・欠落（0）を振り直す。
        std::vector<std::uint32_t> seenIds;
        for (Entity& entity : loaded) {
            if (entity.id == 0 ||
                std::find(seenIds.begin(), seenIds.end(), entity.id) != seenIds.end()) {
                entity.id = ++maxId;
            }
            seenIds.push_back(entity.id);
        }

        // 親子関係を検証する。存在しない親・自己参照・循環はルート（親なし）に落とす。
        const auto findLoaded = [&loaded](std::uint32_t id) -> const Entity* {
            for (const Entity& entity : loaded) {
                if (entity.id == id) {
                    return &entity;
                }
            }
            return nullptr;
        };
        for (Entity& entity : loaded) {
            if (entity.parentId == 0) {
                continue;
            }
            bool valid = entity.parentId != entity.id && findLoaded(entity.parentId) != nullptr;
            std::vector<std::uint32_t> chain{entity.id};
            const Entity* cursor = valid ? findLoaded(entity.parentId) : nullptr;
            while (valid && cursor) {
                if (std::find(chain.begin(), chain.end(), cursor->id) != chain.end()) {
                    valid = false;
                    break;
                }
                chain.push_back(cursor->id);
                cursor = cursor->parentId != 0 ? findLoaded(cursor->parentId) : nullptr;
            }
            if (!valid) {
                Core::LogError("Scene deserialize: invalid parent link fixed");
                entity.parentId = 0;
            }
        }

        name = root.value("name", std::string("Untitled"));
        m_entities = std::move(loaded);
        m_nextId = maxId + 1;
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
std::string NormalizePrefabPath(const std::string& path) {
    std::string result = path;
    for (char& c : result) {
        if (c == '\\') {
            c = '/';
        } else if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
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
std::vector<std::uint32_t> CollectSubtreeIds(const std::vector<Entity>& entities,
                                             std::uint32_t rootId) {
    std::vector<std::uint32_t> ids{rootId};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        for (const Entity& entity : entities) {
            if (entity.parentId == ids[i] &&
                std::find(ids.begin(), ids.end(), entity.id) == ids.end()) {
                ids.push_back(entity.id);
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
    Json root = Json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("entities") ||
        !root["entities"].is_array()) {
        Core::LogError("Prefab parse failed: invalid JSON");
        return false;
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
        for (const Entity& entity : loaded) {
            if (entity.id == 0) {
                Core::LogError("Prefab parse failed: entity with id 0");
                return false;
            }
            int sameIdCount = 0;
            for (const Entity& other : loaded) {
                if (other.id == entity.id) {
                    ++sameIdCount;
                }
            }
            if (sameIdCount > 1) {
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
        for (Entity& entity : loaded) {
            if (entity.id == rootId) {
                entity.prefabPath.clear();
                continue;
            }
            if (entity.parentId == 0 || !FindInList(loaded, entity.parentId)) {
                entity.parentId = rootId;
                continue;
            }
            std::vector<std::uint32_t> chain{entity.id};
            const Entity* cursor = FindInList(loaded, entity.parentId);
            bool cyclic = false;
            while (cursor) {
                if (std::find(chain.begin(), chain.end(), cursor->id) != chain.end()) {
                    cyclic = true;
                    break;
                }
                chain.push_back(cursor->id);
                cursor = cursor->parentId != 0 ? FindInList(loaded, cursor->parentId) : nullptr;
            }
            if (cyclic) {
                Core::LogError("Prefab parse failed: cyclic parent link");
                return false;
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
bool ExpandNestedPrefabs(std::vector<Entity>& entities, const Scene::PrefabLoader& loader,
                         std::vector<std::string> stack, int depth) {
    if (depth > 32) {
        Core::LogError("Prefab expand failed: nesting too deep");
        return false;
    }
    std::set<std::uint32_t> expandedRoots;
    for (int guard = 0; guard < 1000; ++guard) {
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
        if (!loader(linkPath, nestedJson)) {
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
        std::erase_if(entities, [&oldSubtree](const Entity& entity) {
            return std::find(oldSubtree.begin(), oldSubtree.end(), entity.id) != oldSubtree.end();
        });

        // 展開先の一覧内でIDが衝突しないよう新しいIDを割り当てる。
        std::uint32_t nextId = 1;
        for (const Entity& entity : entities) {
            nextId = std::max(nextId, entity.id + 1);
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> idMap;
        for (const Entity& entity : nested) {
            idMap.emplace_back(entity.id, nextId++);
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
        const std::uint32_t insertedRootId = mapId(nestedRootId);
        for (Entity& copy : inserted) {
            entities.push_back(std::move(copy));
        }
        if (entities.size() > 20000) {
            Core::LogError("Prefab expand failed: too many entities");
            return false;
        }
        expandedRoots.insert(insertedRootId);
    }
    Core::LogError("Prefab expand failed: too many nested instances");
    return false;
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
    std::vector<Entity> entities;
    std::uint32_t rootId = 0;
    if (!ParsePrefabEntities(prefabJsonText, entities, rootId)) {
        return 0;
    }
    if (!ExpandNestedPrefabs(entities, loader, {NormalizePrefabPath(prefabPath)}, 0)) {
        return 0;
    }
    const std::uint32_t newRootId = AppendSubtreeCopy(entities, rootId, parentId);
    if (newRootId == 0) {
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

    DestroyEntity(instanceRootId);
    const std::uint32_t newRootId = AppendSubtreeCopy(entities, rootId, keptParentId);
    if (newRootId == 0) {
        return 0;
    }
    if (Entity* placed = FindEntity(newRootId)) {
        placed->name = keptName;
        placed->transform = keptTransform;
        placed->prefabPath = prefabPath;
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
