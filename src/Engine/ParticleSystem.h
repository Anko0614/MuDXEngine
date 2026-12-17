#pragma once

#include <cstdint>
#include <map>
#include <random>
#include <vector>

#include "../Core/Math.h"
#include "Scene.h"

namespace MuDX::Engine {

// パーティクルの実行時状態。コンポーネント（設定）とは分けて保持する。
struct Particle {
    Core::Vec3 position; // worldSpace のときはワールド座標、そうでなければローカル座標
    Core::Vec3 velocity;
    float age = 0.0f;
    float lifetime = 1.0f;
    float rotation = 0.0f;      // ラジアン
    float rotationSpeed = 0.0f; // ラジアン/秒
};

// 全エミッタのパーティクルをシミュレーションする。
// エディタ（編集プレビュー含む）と Player の両方で使う。
class ParticleSystem {
public:
    // シーン開始時: 状態を初期化し、playOnStart のエミッタを開始する。
    void StartScene(const Scene& scene);
    // 状態をすべて破棄する（シーン切り替え時）。
    void Reset();
    void Update(const Scene& scene, float deltaTime);

    // 指定エンティティのエミッタから一度に放出する。
    void Emit(const Scene& scene, std::uint32_t entityId, int count);
    void SetEmission(std::uint32_t entityId, bool enabled);

    const std::vector<Particle>* GetParticles(std::uint32_t entityId) const;

    // 全エミッタの生存パーティクル総数（統計表示用）。
    std::size_t GetTotalParticleCount() const;

    // テスト・描画用: 年齢に応じたサイズと色。
    static float EvaluateSize(const ParticleEmitterComponent& emitter, const Particle& particle);
    static Core::Color EvaluateColor(const ParticleEmitterComponent& emitter,
                                     const Particle& particle);

private:
    struct EmitterState {
        std::vector<Particle> particles;
        float emissionAccumulator = 0.0f;
        bool emitting = false;
        bool started = false;
        // Play中のInspector編集に追随するための前回値（切り替えの立ち上がり検出用）。
        bool lastLoop = false;
        bool lastPlayOnStart = false;
        std::mt19937 random{12345};
    };

    EmitterState& GetState(std::uint32_t entityId);
    void SpawnParticle(const Scene& scene, const Entity& entity, EmitterState& state);
    void EmitBurst(const Scene& scene, const Entity& entity, EmitterState& state, int count);

    std::map<std::uint32_t, EmitterState> m_states;
};

} // namespace MuDX::Engine
