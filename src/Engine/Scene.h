#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Engine {

// エディタ化フェーズのシーンモデル。
// シーンはエンティティの集合で、各エンティティはTransformと任意のコンポーネントを持つ。
// 親子関係によりワールド行列が合成される（UnityのGameObject階層に相当）。

enum class MeshType {
    Cube,
    Plane,
    Cylinder,
    Sphere,
};

struct TransformComponent {
    Core::Vec3 position{};
    Core::Vec3 rotation{}; // Euler角（ラジアン）
    Core::Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct MeshRendererComponent {
    MeshType mesh = MeshType::Cube;
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    bool checkerTexture = false; // 市松模様テクスチャを使うか
    float uvRepeat = 1.0f;
};

struct LightComponent {
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
};

struct CameraComponent {
    float fovY = 1.0471975f; // 60度
    bool isMain = false;
};

struct Entity {
    std::uint32_t id = 0;       // 0は無効
    std::string name;
    std::uint32_t parentId = 0; // 0はルート
    TransformComponent transform;
    std::optional<MeshRendererComponent> meshRenderer;
    std::optional<LightComponent> light;
    std::optional<CameraComponent> camera;
};

class Scene {
public:
    Entity& CreateEntity(const std::string& name, std::uint32_t parentId = 0);
    // エンティティとその子孫を削除する。
    void DestroyEntity(std::uint32_t id);
    void Clear();

    Entity* FindEntity(std::uint32_t id);
    const Entity* FindEntity(std::uint32_t id) const;
    std::vector<Entity>& GetEntities() { return m_entities; }
    const std::vector<Entity>& GetEntities() const { return m_entities; }

    // 親子を辿ってワールド行列を合成する。
    Core::Mat4 GetWorldMatrix(const Entity& entity) const;
    Core::Vec3 GetWorldPosition(const Entity& entity) const;
    // ancestorId が id の祖先かどうか（循環する親子付けの防止に使う）。
    bool IsDescendantOf(std::uint32_t id, std::uint32_t ancestorId) const;

    // メインカメラとして指定されたエンティティ（なければ nullptr）。
    const Entity* FindMainCamera() const;
    // 最初のライトエンティティ（なければ nullptr）。
    const Entity* FindLight() const;

    // エディタの初期表示用デモシーンを作る。
    void CreateDefaultScene();

private:
    std::vector<Entity> m_entities;
    std::uint32_t m_nextId = 1;
};

} // namespace MuDX::Engine
