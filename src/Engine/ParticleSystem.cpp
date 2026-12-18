#include "ParticleSystem.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace MuDX::Engine {

namespace {

float RandomRange(std::mt19937& random, float minValue, float maxValue) {
    // 非有限の範囲は分布の前提を壊すため0へ落とす。
    if (!std::isfinite(minValue)) {
        minValue = 0.0f;
    }
    if (!std::isfinite(maxValue)) {
        maxValue = 0.0f;
    }
    // uniform_real_distribution は min <= max が前提のため、逆転していたら入れ替える
    // （Inspectorで Min を Max より大きくした場合など）。
    if (maxValue < minValue) {
        std::swap(minValue, maxValue);
    }
    std::uniform_real_distribution<float> distribution(minValue, maxValue);
    return distribution(random);
}

Core::Color LerpColor(const Core::Color& a, const Core::Color& b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

} // namespace

ParticleSystem::EmitterState& ParticleSystem::GetState(std::uint32_t entityId) {
    auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        it = m_states.emplace(entityId, EmitterState{}).first;
        it->second.random.seed(12345u + entityId * 2654435761u);
    }
    return it->second;
}

void ParticleSystem::Reset() {
    m_states.clear();
}

void ParticleSystem::StartScene(const Scene& scene) {
    Reset();
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.particleEmitter) {
            continue;
        }
        EmitterState& state = GetState(entity.id);
        state.started = true;
        state.lastLoop = entity.particleEmitter->loop;
        state.lastPlayOnStart = entity.particleEmitter->playOnStart;
        if (entity.particleEmitter->playOnStart) {
            state.emitting = entity.particleEmitter->loop;
            if (entity.particleEmitter->burstCount > 0) {
                EmitBurst(scene, entity, state, entity.particleEmitter->burstCount);
            }
        }
    }
}

void ParticleSystem::SpawnParticle(const Scene& scene, const Entity& entity, EmitterState& state) {
    const ParticleEmitterComponent& emitter = *entity.particleEmitter;
    if (static_cast<int>(state.particles.size()) >= emitter.maxParticles) {
        return;
    }
    Particle particle;
    particle.lifetime = RandomRange(state.random, emitter.lifetimeMin, emitter.lifetimeMax);
    particle.rotation = RandomRange(state.random, 0.0f, 6.2831853f);
    const float rotationSign = RandomRange(state.random, 0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
    particle.rotationSpeed = emitter.rotationSpeed * 0.017453292f * rotationSign;

    // 方向: 基準方向をランダムな軸で spreadAngle 以内だけ傾ける。
    Core::Vec3 direction = emitter.direction.Normalized();
    if (Core::Vec3Dot(direction, direction) < 0.0001f) {
        direction = {0.0f, 1.0f, 0.0f};
    }
    const float spreadRadians = emitter.spreadAngle * 0.017453292f;
    if (spreadRadians > 0.0f) {
        // 方向に直交するランダムな軸を作る。
        Core::Vec3 randomVector{RandomRange(state.random, -1.0f, 1.0f),
                                RandomRange(state.random, -1.0f, 1.0f),
                                RandomRange(state.random, -1.0f, 1.0f)};
        Core::Vec3 axis = Core::Vec3Cross(direction, randomVector);
        if (Core::Vec3Dot(axis, axis) < 0.0001f) {
            axis = Core::Vec3Cross(direction, {1.0f, 0.0f, 0.0f});
        }
        axis = axis.Normalized();
        const float angle = RandomRange(state.random, 0.0f, spreadRadians);
        // ロドリゲスの回転公式。
        const float cosAngle = std::cos(angle);
        const float sinAngle = std::sin(angle);
        direction = direction * cosAngle + Core::Vec3Cross(axis, direction) * sinAngle +
                    axis * (Core::Vec3Dot(axis, direction) * (1.0f - cosAngle));
    }
    const float speed = RandomRange(state.random, emitter.speedMin, emitter.speedMax);
    Core::Vec3 velocity = direction * speed;

    if (emitter.worldSpace) {
        const Core::Mat4 world = scene.GetWorldMatrix(entity);
        particle.position = Core::Mat4TransformPoint(world, {0.0f, 0.0f, 0.0f});
        particle.velocity = Core::Mat4TransformDirection(world, velocity);
    } else {
        particle.position = {0.0f, 0.0f, 0.0f};
        particle.velocity = velocity;
    }
    state.particles.push_back(particle);
}

void ParticleSystem::EmitBurst(const Scene& scene, const Entity& entity, EmitterState& state,
                               int count) {
    // 上限を超える分は SpawnParticle が捨てるため、残り容量までに留める
    // （巨大な count で空回りして凍結しないようにする）。
    const int capacity = std::max(entity.particleEmitter->maxParticles, 0);
    const int remaining = capacity - static_cast<int>(state.particles.size());
    count = std::min(count, std::max(remaining, 0));
    for (int i = 0; i < count; ++i) {
        SpawnParticle(scene, entity, state);
    }
}

void ParticleSystem::Emit(const Scene& scene, std::uint32_t entityId, int count) {
    const Entity* entity = scene.FindEntity(entityId);
    if (!entity || !entity->particleEmitter || count <= 0) {
        return;
    }
    EmitterState& state = GetState(entityId);
    state.started = true;
    EmitBurst(scene, *entity, state, count);
}

void ParticleSystem::SetEmission(std::uint32_t entityId, bool enabled) {
    EmitterState& state = GetState(entityId);
    state.emitting = enabled;
    state.started = true;
}

const std::vector<Particle>* ParticleSystem::GetParticles(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it == m_states.end() ? nullptr : &it->second.particles;
}

std::size_t ParticleSystem::GetTotalParticleCount() const {
    std::size_t total = 0;
    for (const auto& [entityId, state] : m_states) {
        (void)entityId;
        total += state.particles.size();
    }
    return total;
}

float ParticleSystem::EvaluateSize(const ParticleEmitterComponent& emitter,
                                   const Particle& particle) {
    const float t = particle.lifetime > 0.0f
                        ? std::clamp(particle.age / particle.lifetime, 0.0f, 1.0f)
                        : 1.0f;
    return emitter.startSize + (emitter.endSize - emitter.startSize) * t;
}

Core::Color ParticleSystem::EvaluateColor(const ParticleEmitterComponent& emitter,
                                          const Particle& particle) {
    const float t = particle.lifetime > 0.0f
                        ? std::clamp(particle.age / particle.lifetime, 0.0f, 1.0f)
                        : 1.0f;
    return LerpColor(emitter.startColor, emitter.endColor, t);
}

void ParticleSystem::Update(const Scene& scene, float deltaTime) {
    // シーンから消えたエミッタ（エンティティ削除・コンポーネント除去）の
    // 状態を掃除する。残すと粒子は描かれず寿命も進まないまま凍結し、
    // 生存数の集計に幽霊粒子が含まれ続ける。一時停止中（dt=0）の削除にも
    // 追随するため、dtの判定より前に行う。
    if (!m_states.empty()) {
        std::unordered_set<std::uint32_t> liveEmitterIds;
        for (const Entity& entity : scene.GetEntities()) {
            if (entity.particleEmitter) {
                liveEmitterIds.insert(entity.id);
            }
        }
        for (auto it = m_states.begin(); it != m_states.end();) {
            if (liveEmitterIds.count(it->first) == 0) {
                it = m_states.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!std::isfinite(deltaTime) || deltaTime <= 0.0f) {
        return;
    }
    // 時間進行は固定ステップ（1/60秒）以下のチャンクに分割して進める。
    // 一括で進めると大きなdtで放出と寿命判定が飛び、物理時間とずれるため。
    // 上限1秒は SimulationClock のステップ上限（60ステップ）に対応する。
    deltaTime = std::min(deltaTime, 1.0f);
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.particleEmitter) {
            continue;
        }
        const ParticleEmitterComponent& emitter = *entity.particleEmitter;
        EmitterState& state = GetState(entity.id);
        if (!state.started) {
            // StartScene を経ていない場合（エディタで新規追加直後など）は開始扱いにする。
            state.started = true;
            state.lastLoop = emitter.loop;
            state.lastPlayOnStart = emitter.playOnStart;
            state.emitting = emitter.playOnStart && emitter.loop;
            if (emitter.playOnStart && emitter.burstCount > 0) {
                EmitBurst(scene, entity, state, emitter.burstCount);
            }
        }

        // Play中にInspectorでLoop / Play On Startを切り替えた場合に追随する。
        // スクリプトの SetEmission による停止は上書きしない（値が変わった瞬間だけ効く）。
        if (emitter.loop != state.lastLoop) {
            state.lastLoop = emitter.loop;
            state.emitting = emitter.loop;
        }
        if (emitter.playOnStart != state.lastPlayOnStart) {
            state.lastPlayOnStart = emitter.playOnStart;
            if (emitter.playOnStart) {
                state.emitting = emitter.loop;
                if (emitter.burstCount > 0) {
                    EmitBurst(scene, entity, state, emitter.burstCount);
                }
            } else {
                // Play On Start を外したら放出も止める（音声側の停止と揃える）。
                state.emitting = false;
            }
        }
        // 最大数を下げた場合は古い粒子から間引く（新しい放出は SpawnParticle 側で止まる）。
        const int maxParticles = std::max(emitter.maxParticles, 0);
        if (static_cast<int>(state.particles.size()) > maxParticles) {
            const std::size_t excess =
                state.particles.size() - static_cast<std::size_t>(maxParticles);
            state.particles.erase(state.particles.begin(),
                                  state.particles.begin() + static_cast<std::ptrdiff_t>(excess));
        }

        // 放出と粒子更新はチャンクごとに進める（大きなdtでも寿命判定が飛ばない）。
        constexpr float kChunkDt = 1.0f / 60.0f;
        float remaining = deltaTime;
        while (remaining > 0.0f) {
            const float dt = std::min(remaining, kChunkDt);
            remaining -= dt;
            if (state.emitting && emitter.loop) {
                // 極端な放出率（Inspector直接入力等）で蓄積が溢れないよう
                // 率と蓄積の両方に上限を付ける。上限超過分は捨てる
                // （粒子数自体も maxParticles で頭打ちになるため見た目は変わらない）。
                const float rate = std::isfinite(emitter.emissionRate)
                                       ? std::clamp(emitter.emissionRate, 0.0f, 100000.0f)
                                       : 0.0f;
                state.emissionAccumulator += rate * dt;
                if (!std::isfinite(state.emissionAccumulator) ||
                    state.emissionAccumulator > 100000.0f) {
                    state.emissionAccumulator = 100000.0f;
                }
                const int count = static_cast<int>(state.emissionAccumulator);
                if (count > 0) {
                    state.emissionAccumulator -= static_cast<float>(count);
                    EmitBurst(scene, entity, state, count);
                }
            }

            const Core::Vec3 gravity = emitter.gravity;
            for (Particle& particle : state.particles) {
                particle.age += dt;
                particle.velocity = particle.velocity + gravity * dt;
                particle.position = particle.position + particle.velocity * dt;
                particle.rotation += particle.rotationSpeed * dt;
            }
            state.particles.erase(
                std::remove_if(state.particles.begin(), state.particles.end(),
                               [](const Particle& particle) {
                                   return particle.age >= particle.lifetime;
                               }),
                state.particles.end());
        }
    }
}

} // namespace MuDX::Engine
