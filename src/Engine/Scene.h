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
    Custom, // OBJモデルファイル（modelPath）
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
    std::string texturePath; // テクスチャ画像の相対パス（空なら色のみ）
    std::string modelPath;   // OBJモデルの相対パス（Custom時のみ）
};

struct LightComponent {
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
};

struct CameraComponent {
    float fovY = 1.0471975f; // 60度（透視投影時）
    bool isMain = false;
    bool orthographic = false;   // 平行投影（2Dゲーム用）
    float orthoHalfHeight = 5.0f; // 平行投影時の画面半分の高さ（ワールド単位）
};

// 2Dスプライト。エンティティのXY平面にテクスチャ付き四角形を描く。
// ライティングなしで、アルファブレンドで重ね描きされる。
struct SpriteRendererComponent {
    std::string texturePath; // テクスチャ画像の相対パス（空なら色のみ）
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    Core::Vec2 size{1.0f, 1.0f}; // 四角形の大きさ（ワールド単位）
    bool flipX = false;
    bool flipY = false;
    int sortingOrder = 0; // 小さいほど先（奥）に描く
};

// ゲーム実行中（Play / Player）にエンティティを回し続けるコンポーネント。
struct RotatorComponent {
    Core::Vec3 degreesPerSecond{0.0f, 90.0f, 0.0f};
};

struct Entity {
    std::uint32_t id = 0;       // 0は無効
    std::string name;
    std::uint32_t parentId = 0; // 0はルート
    TransformComponent transform;
    std::optional<MeshRendererComponent> meshRenderer;
    std::optional<SpriteRendererComponent> spriteRenderer;
    std::optional<LightComponent> light;
    std::optional<CameraComponent> camera;
    std::optional<RotatorComponent> rotator;
};

class Scene {
public:
    std::string name = "Untitled";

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
    // メインカメラのビュー行列と投影行列を取得する。メインカメラがなければ false。
    // 投影はカメラの透視/平行設定と画面アスペクト比から作る。
    bool GetMainCameraProjection(float aspect, Core::Mat4& outView,
                                 Core::Mat4& outProjection) const;

    // ゲーム実行中の更新（Rotatorなど）。エディタの編集モードでは呼ばない。
    void Update(float deltaTime);

    // JSON形式で保存・読み込みする（形式バージョン3。旧バージョンも読める）。
    std::string Serialize() const;
    bool Deserialize(const std::string& jsonText);

    // エディタの初期表示用デモシーンを作る。
    void CreateDefaultScene();

private:
    std::vector<Entity> m_entities;
    std::uint32_t m_nextId = 1;
};

} // namespace MuDX::Engine
