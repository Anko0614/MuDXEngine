#include "Scene.h"

#include <algorithm>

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
    return {json[0].get<float>(), json[1].get<float>(), json[2].get<float>()};
}

Json Vec2ToJson(Core::Vec2 v) {
    return Json::array({v.x, v.y});
}

Core::Vec2 Vec2FromJson(const Json& json, Core::Vec2 fallback) {
    if (!json.is_array() || json.size() < 2 || !json[0].is_number() || !json[1].is_number()) {
        return fallback;
    }
    return {json[0].get<float>(), json[1].get<float>()};
}

Json ColorToJson(Core::Color c) {
    return Json::array({c.r, c.g, c.b, c.a});
}

Core::Color ColorFromJson(const Json& json, Core::Color fallback) {
    if (!json.is_array() || json.size() < 4 || !json[0].is_number() || !json[1].is_number() ||
        !json[2].is_number() || !json[3].is_number()) {
        return fallback;
    }
    return {json[0].get<float>(), json[1].get<float>(), json[2].get<float>(), json[3].get<float>()};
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

} // namespace

Entity& Scene::CreateEntity(const std::string& name, std::uint32_t parentId) {
    Entity entity;
    entity.id = m_nextId++;
    entity.name = name;
    entity.parentId = parentId;
    m_entities.push_back(std::move(entity));
    return m_entities.back();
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

bool Scene::IsDescendantOf(std::uint32_t id, std::uint32_t ancestorId) const {
    const Entity* current = FindEntity(id);
    while (current && current->parentId != 0) {
        if (current->parentId == ancestorId) {
            return true;
        }
        current = FindEntity(current->parentId);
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
}

std::string Scene::Serialize() const {
    Json root;
    root["version"] = 3;
    root["name"] = name;
    root["entities"] = Json::array();

    for (const Entity& entity : m_entities) {
        Json item;
        item["id"] = entity.id;
        item["name"] = entity.name;
        item["parent"] = entity.parentId;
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
        if (entity.light) {
            item["light"] = {
                {"color", ColorToJson(entity.light->color)},
                {"intensity", entity.light->intensity},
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
        root["entities"].push_back(std::move(item));
    }
    return root.dump(2);
}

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
                entity.id = item.value("id", 0u);
                entity.name = item.value("name", std::string("Entity"));
                entity.parentId = item.value("parent", 0u);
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
                if (item.contains("light")) {
                    LightComponent light;
                    light.color = ColorFromJson(item["light"].value("color", Json()), {1.0f, 1.0f, 1.0f, 1.0f});
                    light.intensity = item["light"].value("intensity", 1.0f);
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
        return true;
    } catch (const std::exception&) {
        Core::LogError("Scene deserialize failed: invalid value types");
        return false;
    }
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

    Entity& cube = CreateEntity("Cube");
    cube.transform.position = {0.0f, 0.5f, 0.0f};
    cube.meshRenderer = MeshRendererComponent{MeshType::Cube, {0.9f, 0.35f, 0.3f, 1.0f}, false, 1.0f};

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

    // 2Dスプライトのサンプル（テクスチャなしの色付き四角形）。
    Entity& sprite = CreateEntity("Sprite");
    sprite.transform.position = {0.8f, 1.7f, -1.5f};
    SpriteRendererComponent spriteRenderer;
    spriteRenderer.color = {1.0f, 0.9f, 0.4f, 1.0f};
    spriteRenderer.size = {1.6f, 1.6f};
    sprite.spriteRenderer = spriteRenderer;
}

} // namespace MuDX::Engine
