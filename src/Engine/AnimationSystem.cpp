#include "AnimationSystem.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "../Core/Log.h"

namespace MuDX::Engine {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.28318531f;
constexpr float kFadeDuration = 0.2f; // クロスフェード時間（秒）

// 名前空間プレフィックス（"mixamorig:Chest" など）を除いたボーン名を返す。
std::string BoneBaseName(const std::string& name) {
    const std::size_t colon = name.rfind(':');
    return colon == std::string::npos ? name : name.substr(colon + 1);
}

// 手続き的アイドルのボーン回転（Euler角、ラジアン）。対象でないボーンはゼロ。
Core::Vec3 IdleRotation(const std::string& baseName, float time) {
    if (baseName == "Chest" || baseName == "UpperChest") {
        // 呼吸: 胸をゆっくり前後させる。
        return {0.035f * std::sin(kTwoPi * 0.22f * time), 0.0f,
                0.010f * std::sin(kTwoPi * 0.22f * time + 0.7f)};
    }
    if (baseName == "Spine") {
        return {0.018f * std::sin(kTwoPi * 0.22f * time + 0.4f), 0.0f, 0.0f};
    }
    if (baseName == "Neck") {
        return {0.020f * std::sin(kTwoPi * 0.13f * time + 1.1f),
                0.035f * std::sin(kTwoPi * 0.09f * time + 0.5f), 0.0f};
    }
    if (baseName == "Head") {
        // 頭のゆるい揺れ（見回し＋うなずき）。
        return {0.035f * std::sin(kTwoPi * 0.13f * time + 0.6f),
                0.060f * std::sin(kTwoPi * 0.09f * time),
                0.020f * std::sin(kTwoPi * 0.07f * time + 2.0f)};
    }
    if (baseName == "Hips") {
        return {0.0f, 0.010f * std::sin(kTwoPi * 0.09f * time + 1.0f), 0.0f};
    }
    return {};
}

// ポーズ（ローカル行列列）へアイドル回転を加算する。
void ApplyIdle(const ModelSkeleton& skeleton, float time, std::vector<BonePose>& poses) {
    for (std::size_t i = 0; i < skeleton.bones.size() && i < poses.size(); ++i) {
        const std::string baseName = BoneBaseName(skeleton.bones[i].name);
        const Core::Vec3 rotation = IdleRotation(baseName, time);
        if (rotation.x != 0.0f || rotation.y != 0.0f || rotation.z != 0.0f) {
            // ボーン原点まわりの回転としてローカル行列の前に掛ける。
            poses[i].local = Core::Mat4Multiply(
                Core::Mat4ComposeTRS({0.0f, 0.0f, 0.0f}, rotation, {1.0f, 1.0f, 1.0f}),
                poses[i].local);
        }
        if (baseName == "Hips") {
            // 呼吸に合わせたわずかな上下動。
            const float bob = 0.002f * std::sin(kTwoPi * 0.44f * time);
            poses[i].local =
                Core::Mat4Multiply(poses[i].local, Core::Mat4Translation(0.0f, bob, 0.0f));
        }
    }
}

// ポーズからパレットを計算する。
void PalettesFromPose(const ModelSkeleton& skeleton, const std::vector<BonePose>& poses,
                      std::vector<Core::Mat4>& outPalettes,
                      std::vector<Core::Mat4>& outNormalPalettes) {
    const std::size_t boneCount = skeleton.bones.size();
    outPalettes.assign(boneCount, Core::Mat4Identity());
    outNormalPalettes.assign(boneCount, Core::Mat4Identity());
    std::vector<Core::Mat4> boneWorlds(boneCount, Core::Mat4Identity());
    for (std::size_t i = 0; i < boneCount; ++i) {
        const ModelBone& bone = skeleton.bones[i];
        const Core::Mat4 local = i < poses.size() ? poses[i].local : bone.bindLocal;
        boneWorlds[i] = bone.parent >= 0
                            ? Core::Mat4Multiply(local, boneWorlds[bone.parent])
                            : local;
        outPalettes[i] = Core::Mat4Multiply(bone.inverseBind, boneWorlds[i]);
        outNormalPalettes[i] = Core::Mat4NormalMatrix(outPalettes[i]);
    }
}

} // namespace

std::wstring AnimationSystem::ResolveAssetPath(const std::string& relativePath) const {
    const std::filesystem::path relative =
        std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
    if (relative.is_absolute() || m_assetBaseDirectory.empty()) {
        return relative.wstring();
    }
    return (std::filesystem::path(m_assetBaseDirectory) / relative).wstring();
}

const MotionData* AnimationSystem::GetMotion(const std::string& motionPath) const {
    if (motionPath.empty()) {
        return nullptr;
    }
    const auto it = m_motionCache.find(motionPath);
    if (it != m_motionCache.end()) {
        return &it->second;
    }
    if (m_failedMotions.count(motionPath) > 0) {
        return nullptr;
    }
    MotionData motion;
    if (!LoadMotionFbx(ResolveAssetPath(motionPath), motion)) {
        Core::LogError("AnimationSystem: motion load failed: " + motionPath);
        m_failedMotions.insert(motionPath);
        return nullptr;
    }
    return &m_motionCache.emplace(motionPath, std::move(motion)).first->second;
}

const RetargetMap& AnimationSystem::GetRetargetMap(State& state, const std::string& motionPath,
                                                   const ModelSkeleton& skeleton,
                                                   const MotionData& motion) const {
    if (state.mappedSkeleton != &skeleton || state.mappedMotionPath != motionPath) {
        state.retargetMap = BuildRetargetMap(skeleton, motion.skeleton);
        state.mappedSkeleton = &skeleton;
        state.mappedMotionPath = motionPath;
    }
    return state.retargetMap;
}

void AnimationSystem::StartScene(const Scene& scene) {
    m_states.clear();
    for (const Entity& entity : scene.GetEntities()) {
        if (entity.animator) {
            State state;
            state.motionPath = entity.animator->motionPath;
            state.playing = entity.animator->playing && !entity.animator->motionPath.empty();
            state.clipName = entity.animator->clipName;
            m_states[entity.id] = std::move(state);
        }
    }
}

void AnimationSystem::Reset() {
    m_states.clear();
}

void AnimationSystem::Update(const Scene& scene, float deltaTime) {
    const float dt = std::clamp(deltaTime, 0.0f, 0.25f);
    for (const Entity& entity : scene.GetEntities()) {
        if (!entity.animator) {
            continue;
        }
        State& state = m_states[entity.id];
        state.motionPath = entity.animator->motionPath;
        state.time += dt * entity.animator->speed;
        state.blinkWeight = entity.animator->blinkEnabled ? ComputeBlinkWeight(state.time) : 0.0f;
        if (state.fadeElapsed < kFadeDuration) {
            state.fadeElapsed += dt;
        }
        if (state.playing && !state.clipFinished) {
            state.clipTime += dt * entity.animator->speed;
            if (const MotionData* motion = GetMotion(entity.animator->motionPath)) {
                const std::string clipName =
                    state.clipName.empty() ? entity.animator->clipName : state.clipName;
                if (const AnimationClipData* clip = motion->FindClip(clipName)) {
                    if (clip->duration > 0.0f && state.clipTime >= clip->duration) {
                        if (entity.animator->loop) {
                            state.clipTime = std::fmod(state.clipTime, clip->duration);
                        } else {
                            state.clipTime = clip->duration;
                            state.clipFinished = true;
                        }
                    }
                }
            }
        }
    }
    // シーンに無いエンティティの状態を掃除する。
    for (auto it = m_states.begin(); it != m_states.end();) {
        if (!scene.FindEntity(it->first)) {
            it = m_states.erase(it);
        } else {
            ++it;
        }
    }
}

float AnimationSystem::GetTime(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() ? it->second.time : 0.0f;
}

float AnimationSystem::GetBlinkWeight(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() ? it->second.blinkWeight : 0.0f;
}

void AnimationSystem::SetBlendShape(std::uint32_t entityId, const std::string& name,
                                    float weight) {
    m_states[entityId].weights[name] = weight;
}

float AnimationSystem::GetBlendShape(std::uint32_t entityId, const std::string& name) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return 0.0f;
    }
    const auto weightIt = it->second.weights.find(name);
    float weight = weightIt != it->second.weights.end() ? weightIt->second : 0.0f;
    if (name == "eye_close") {
        weight = std::max(weight, it->second.blinkWeight);
    }
    return weight;
}

const std::map<std::string, float>* AnimationSystem::GetBlendWeights(
    std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() ? &it->second.weights : nullptr;
}

void AnimationSystem::PlayAnimation(std::uint32_t entityId, const std::string& clipName) {
    State& state = m_states[entityId];
    state.fadeFromPlaying = state.playing && !state.clipFinished;
    state.fadeFromClipName = state.clipName;
    state.fadeFromClipTime = state.clipTime;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.fadeElapsed = 0.0f;
    state.playing = true;
    state.clipFinished = false;
    state.clipTime = 0.0f;
    if (!clipName.empty()) {
        state.clipName = clipName;
    }
}

void AnimationSystem::StopAnimation(std::uint32_t entityId) {
    State& state = m_states[entityId];
    state.fadeFromPlaying = state.playing && !state.clipFinished;
    state.fadeFromClipName = state.clipName;
    state.fadeFromClipTime = state.clipTime;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.fadeElapsed = 0.0f;
    state.playing = false;
    state.clipFinished = false;
}

bool AnimationSystem::IsAnimationPlaying(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() && it->second.playing && !it->second.clipFinished &&
           !it->second.motionPath.empty();
}

std::vector<std::string> AnimationSystem::GetMotionClipNames(const std::string& motionPath) {
    std::vector<std::string> names;
    if (const MotionData* motion = GetMotion(motionPath)) {
        for (const AnimationClipData& clip : motion->clips) {
            names.push_back(clip.name);
        }
    }
    return names;
}

void AnimationSystem::ComputePalettes(const Entity& entity, const ModelSkeleton& skeleton,
                                      std::vector<Core::Mat4>& outPalettes,
                                      std::vector<Core::Mat4>& outNormalPalettes) const {
    AnimatorComponent animator;
    animator.idleEnabled = false;
    animator.blinkEnabled = false;
    if (entity.animator) {
        animator = *entity.animator;
    }
    State& state = m_states[entity.id];

    // 現在のポーズを求める（クリップ再生中はリターゲット、それ以外はレスト）。
    std::vector<BonePose> pose;
    bool clipActive = false;
    const MotionData* motion = GetMotion(animator.motionPath);
    const AnimationClipData* clip = nullptr;
    if (motion) {
        const std::string clipName =
            state.clipName.empty() ? animator.clipName : state.clipName;
        clip = motion->FindClip(clipName);
    }
    const bool fading = state.fadeElapsed < kFadeDuration;
    if (motion && clip && (state.playing || fading)) {
        const RetargetMap& map = GetRetargetMap(state, animator.motionPath, skeleton, *motion);
        if (state.playing) {
            EvaluateRetargetedPose(skeleton, *motion, map, *clip, state.clipTime, pose);
            clipActive = true;
        } else {
            EvaluateRestPose(skeleton, pose);
        }
        if (fading) {
            // フェード開始時点のポーズを1回だけ評価して保持する。
            if (state.fadeSkeleton != &skeleton || state.fadeFromPose.size() != skeleton.bones.size()) {
                if (state.fadeFromPlaying) {
                    const AnimationClipData* fromClip = motion->FindClip(
                        state.fadeFromClipName.empty() ? animator.clipName
                                                      : state.fadeFromClipName);
                    if (fromClip) {
                        EvaluateRetargetedPose(skeleton, *motion, map, *fromClip,
                                               state.fadeFromClipTime, state.fadeFromPose);
                    } else {
                        EvaluateRestPose(skeleton, state.fadeFromPose);
                    }
                } else {
                    EvaluateRestPose(skeleton, state.fadeFromPose);
                }
                state.fadeSkeleton = &skeleton;
            }
            std::vector<BonePose> blended;
            BlendPoses(state.fadeFromPose, pose, state.fadeElapsed / kFadeDuration, blended);
            pose = std::move(blended);
            clipActive = true;
        }
    } else {
        EvaluateRestPose(skeleton, pose);
    }

    if (animator.idleEnabled && (!clipActive || animator.idleWithClip)) {
        ApplyIdle(skeleton, state.time, pose);
    }
    PalettesFromPose(skeleton, pose, outPalettes, outNormalPalettes);
}

float ComputeBlinkWeight(float time) {
    constexpr float kBlinkPeriod = 3.7f;    // 瞬きの周期（秒）
    constexpr float kBlinkDuration = 0.24f; // 閉じて開くまでの時間（秒）
    float phase = std::fmod(time, kBlinkPeriod);
    if (phase < 0.0f) {
        phase += kBlinkPeriod;
    }
    if (phase >= kBlinkDuration) {
        return 0.0f;
    }
    const float s = std::sin(kPi * phase / kBlinkDuration);
    // smoothstepで滑らかにし、中央で1に達する。
    return s * s * (3.0f - 2.0f * s);
}

void ComputeBonePalettes(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float time, std::vector<Core::Mat4>& outPalettes,
                         std::vector<Core::Mat4>& outNormalPalettes) {
    std::vector<BonePose> pose;
    EvaluateRestPose(skeleton, pose);
    if (animator.idleEnabled) {
        ApplyIdle(skeleton, time, pose);
    }
    PalettesFromPose(skeleton, pose, outPalettes, outNormalPalettes);
}

void ComputeMorphWeights(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float blinkWeight,
                         const std::map<std::string, float>* scriptWeights,
                         std::vector<float>& outWeights) {
    outWeights.assign(skeleton.blendShapes.size(), 0.0f);
    for (std::size_t i = 0; i < skeleton.blendShapes.size(); ++i) {
        outWeights[i] = skeleton.blendShapes[i].defaultWeight;
    }
    if (scriptWeights) {
        for (const auto& [name, weight] : *scriptWeights) {
            const int index = skeleton.FindBlendShape(name);
            if (index >= 0) {
                outWeights[index] = weight;
            }
        }
    }
    if (animator.blinkEnabled && blinkWeight > 0.0f) {
        const int index = skeleton.FindBlendShape("eye_close");
        if (index >= 0) {
            outWeights[index] = std::max(outWeights[index], blinkWeight);
        }
    }
}

} // namespace MuDX::Engine
