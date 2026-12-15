#include "Scene.h"

#include <algorithm>

namespace MuDX::Engine {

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

void Scene::CreateDefaultScene() {
    Clear();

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
}

} // namespace MuDX::Engine
