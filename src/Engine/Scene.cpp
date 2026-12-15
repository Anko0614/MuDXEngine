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
    if (!json.is_array() || json.size() < 3) {
        return fallback;
    }
    return {json[0].get<float>(), json[1].get<float>(), json[2].get<float>()};
}

Json ColorToJson(Core::Color c) {
    return Json::array({c.r, c.g, c.b, c.a});
}

Core::Color ColorFromJson(const Json& json, Core::Color fallback) {
    if (!json.is_array() || json.size() < 4) {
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
    }
    return "Cube";
}

MeshType MeshTypeFromString(const std::string& text) {
    if (text == "Plane") return MeshType::Plane;
    if (text == "Cylinder") return MeshType::Cylinder;
    if (text == "Sphere") return MeshType::Sphere;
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
    // 子孫を集めてから一括で消す。
    std::vector<std::uint32_t> toRemove{id};
    for (std::size_t i = 0; i < toRemove.size(); ++i) {
        for (const Entity& entity : m_entities) {
            if (entity.parentId == toRemove[i]) {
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
    Core::Mat4 local = Core::Mat4ComposeTRS(entity.transform.position, entity.transform.rotation,
                                            entity.transform.scale);
    if (entity.parentId == 0) {
        return local;
    }
    const Entity* parent = FindEntity(entity.parentId);
    if (!parent) {
        return local;
    }
    return Core::Mat4Multiply(local, GetWorldMatrix(*parent));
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

bool Scene::GetMainCameraView(Core::Mat4& outView, float& outFovY) const {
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
    outFovY = mainCamera->camera->fovY;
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
    root["version"] = 1;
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

    Clear();
    name = root.value("name", std::string("Untitled"));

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
                entity.meshRenderer = mesh;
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
                entity.camera = camera;
            }
            if (item.contains("rotator")) {
                RotatorComponent rotator;
                rotator.degreesPerSecond =
                    Vec3FromJson(item["rotator"].value("degreesPerSecond", Json()), {0.0f, 90.0f, 0.0f});
                entity.rotator = rotator;
            }
            maxId = std::max(maxId, entity.id);
            m_entities.push_back(std::move(entity));
        }
    }
    m_nextId = maxId + 1;
    return true;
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
}

} // namespace MuDX::Engine
