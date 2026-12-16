#include "AnimationSystem.h"

#include <algorithm>
#include <cctype>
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

// 名前でボーンを探す（完全一致、無ければ名前空間を除いた名前で一致）。
int FindBoneByName(const ModelSkeleton& skeleton, const std::string& name) {
    const int exact = skeleton.FindBone(name);
    if (exact >= 0) {
        return exact;
    }
    const std::string base = BoneBaseName(name);
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
        if (BoneBaseName(skeleton.bones[i].name) == base) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// 行列の平行移動成分を取り出す。
Core::Vec3 Mat4TranslationOf(const Core::Mat4& m) {
    return {m.m[3][0], m.m[3][1], m.m[3][2]};
}

// 行列の回転成分だけを取り出す（基底ベクトルを正規化する）。
Core::Mat4 Mat4RotationOf(const Core::Mat4& m) {
    Core::Mat4 result = Core::Mat4Identity();
    for (int r = 0; r < 3; ++r) {
        Core::Vec3 row{m.m[r][0], m.m[r][1], m.m[r][2]};
        const float length = std::sqrt(Core::Vec3Dot(row, row));
        if (length > 0.0f) {
            row = row * (1.0f / length);
        }
        result.m[r][0] = row.x;
        result.m[r][1] = row.y;
        result.m[r][2] = row.z;
    }
    return result;
}

// from 方向を to 方向へ回すクォータニオン（最短弧）。
Core::Quat QuatFromTo(Core::Vec3 from, Core::Vec3 to) {
    const float fromLength = std::sqrt(Core::Vec3Dot(from, from));
    const float toLength = std::sqrt(Core::Vec3Dot(to, to));
    if (fromLength <= 0.0f || toLength <= 0.0f) {
        return Core::Quat{};
    }
    from = from * (1.0f / fromLength);
    to = to * (1.0f / toLength);
    const float dot = std::clamp(Core::Vec3Dot(from, to), -1.0f, 1.0f);
    if (dot > 0.99999f) {
        return Core::Quat{};
    }
    if (dot < -0.99999f) {
        Core::Vec3 axis = Core::Vec3Cross(from, {0.0f, 1.0f, 0.0f});
        if (Core::Vec3Dot(axis, axis) < 0.0001f) {
            axis = Core::Vec3Cross(from, {1.0f, 0.0f, 0.0f});
        }
        axis = axis.Normalized();
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const Core::Vec3 axis = Core::Vec3Cross(from, to);
    const float s = std::sqrt((1.0f + dot) * 2.0f);
    const float invS = 1.0f / s;
    return Core::QuatNormalize({axis.x * invS, axis.y * invS, axis.z * invS, s * 0.5f});
}

// スプリングチェーン設定の一致判定（実行時再構築の要否）。
bool SpringChainsEqual(const std::vector<SpringBoneChain>& a,
                       const std::vector<SpringBoneChain>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].rootBoneName != b[i].rootBoneName || a[i].stiffness != b[i].stiffness ||
            a[i].damping != b[i].damping || a[i].gravityScale != b[i].gravityScale ||
            a[i].radius != b[i].radius || a[i].enabled != b[i].enabled) {
            return false;
        }
    }
    return true;
}

bool SpringCollidersEqual(const std::vector<SpringBoneCollider>& a,
                          const std::vector<SpringBoneCollider>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].boneName != b[i].boneName || a[i].radius != b[i].radius ||
            a[i].offset.x != b[i].offset.x || a[i].offset.y != b[i].offset.y ||
            a[i].offset.z != b[i].offset.z) {
            return false;
        }
    }
    return true;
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
    if (state.mappedSkeleton != &skeleton) {
        state.retargetMaps.clear();
        state.mappedSkeleton = &skeleton;
    }
    const auto it = state.retargetMaps.find(motionPath);
    if (it != state.retargetMaps.end()) {
        return it->second;
    }
    return state.retargetMaps
        .emplace(motionPath, BuildRetargetMap(skeleton, motion.skeleton))
        .first->second;
}

void AnimationSystem::StartScene(const Scene& scene) {
    m_states.clear();
    for (const Entity& entity : scene.GetEntities()) {
        if (entity.animator) {
            State state;
            state.motionPath = entity.animator->motionPath;
            state.clipName = entity.animator->clipName;
            state.animator = *entity.animator;
            state.hasAnimator = true;
            if (entity.animator->HasStateMachine()) {
                InitializeStateMachine(state, *entity.animator, true);
                state.playing = entity.animator->playing;
            } else {
                state.playing =
                    entity.animator->playing && !entity.animator->motionPath.empty();
            }
            m_states[entity.id] = std::move(state);
        }
    }
}

void AnimationSystem::InitializeStateMachine(State& state, const AnimatorComponent& animator,
                                             bool resetParameters) {
    if (resetParameters) {
        state.floatParameters.clear();
        state.boolParameters.clear();
        state.triggerParameters.clear();
    }
    // 既定値で補う（保持モードではスクリプト等が設定済みの値を上書きしない）。
    for (const AnimatorParameter& parameter : animator.parameters) {
        if (parameter.type == AnimatorParameterType::Float &&
            state.floatParameters.count(parameter.name) == 0) {
            state.floatParameters[parameter.name] = parameter.defaultFloat;
        } else if (parameter.type == AnimatorParameterType::Bool &&
                   state.boolParameters.count(parameter.name) == 0) {
            state.boolParameters[parameter.name] = parameter.defaultBool;
        }
    }
    const AnimationState* defaultState = animator.DefaultState();
    state.currentStateName = defaultState ? defaultState->name : std::string{};
    state.clipTime = 0.0f;
    state.clipFinished = false;
    state.stateNormalizedTime = 0.0f;
    state.fadeElapsed = 1e9f;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.stateMachineStarted = true;
}

void AnimationSystem::EnterState(State& state, const AnimatorComponent& animator,
                                 const std::string& stateName, float fadeDuration) {
    // 遷移元ポーズの情報を保持する（実評価は ComputePalettes で行う）。
    const AnimationState* fromDef = animator.FindState(state.currentStateName);
    state.fadeFromPlaying = state.stateMachineStarted;
    state.fadeFromMotionPath =
        fromDef && !fromDef->motionPath.empty() ? fromDef->motionPath : animator.motionPath;
    state.fadeFromClipName = fromDef ? fromDef->clipName : state.clipName;
    state.fadeFromClipTime = state.clipTime;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.fadeDuration = std::max(fadeDuration, 0.0f);
    state.fadeElapsed = state.fadeDuration > 0.0f ? 0.0f : 1e9f;
    state.currentStateName = stateName;
    state.clipTime = 0.0f;
    state.clipFinished = false;
    state.stateNormalizedTime = 0.0f;
    state.playing = true;
    state.stateMachineStarted = true;
}

bool AnimationSystem::ConditionHolds(const State& state, const AnimatorComponent& animator,
                                     const TransitionCondition& condition) {
    // 定義済みパラメータと条件の型が食い違う場合は成立させない
    // （Boolパラメータへの FloatLess 等が常時成立してしまうのを防ぐ）。
    // 未定義パラメータは従来どおり既定値（0 / false / 未設定）で評価する。
    for (const AnimatorParameter& parameter : animator.parameters) {
        if (parameter.name != condition.parameter) {
            continue;
        }
        const bool matches =
            (parameter.type == AnimatorParameterType::Float &&
             (condition.kind == TransitionConditionKind::FloatGreater ||
              condition.kind == TransitionConditionKind::FloatLess)) ||
            (parameter.type == AnimatorParameterType::Bool &&
             (condition.kind == TransitionConditionKind::BoolTrue ||
              condition.kind == TransitionConditionKind::BoolFalse)) ||
            (parameter.type == AnimatorParameterType::Trigger &&
             condition.kind == TransitionConditionKind::Trigger);
        if (!matches) {
            return false;
        }
        break;
    }
    switch (condition.kind) {
    case TransitionConditionKind::FloatGreater: {
        const auto it = state.floatParameters.find(condition.parameter);
        return (it != state.floatParameters.end() ? it->second : 0.0f) > condition.threshold;
    }
    case TransitionConditionKind::FloatLess: {
        const auto it = state.floatParameters.find(condition.parameter);
        return (it != state.floatParameters.end() ? it->second : 0.0f) < condition.threshold;
    }
    case TransitionConditionKind::BoolTrue: {
        const auto it = state.boolParameters.find(condition.parameter);
        return it != state.boolParameters.end() && it->second;
    }
    case TransitionConditionKind::BoolFalse: {
        const auto it = state.boolParameters.find(condition.parameter);
        return it == state.boolParameters.end() || !it->second;
    }
    case TransitionConditionKind::Trigger:
        return state.triggerParameters.count(condition.parameter) > 0;
    }
    return false;
}

void AnimationSystem::UpdateStateMachine(const AnimatorComponent& animator, State& state,
                                         float dt) {
    // パラメータ定義の既定値を未初期化ぶんだけ補う（エディタで追加された場合など）。
    for (const AnimatorParameter& parameter : animator.parameters) {
        if (parameter.type == AnimatorParameterType::Float &&
            state.floatParameters.count(parameter.name) == 0) {
            state.floatParameters[parameter.name] = parameter.defaultFloat;
        } else if (parameter.type == AnimatorParameterType::Bool &&
                   state.boolParameters.count(parameter.name) == 0) {
            state.boolParameters[parameter.name] = parameter.defaultBool;
        }
    }
    if (!state.stateMachineStarted || !animator.FindState(state.currentStateName)) {
        // 現在ステートの削除・改名などでの復旧時は、パラメータ値と
        // 再生/停止状態を保持したまま開始ステートへ戻す。
        const bool firstStart = !state.stateMachineStarted;
        InitializeStateMachine(state, animator, false);
        if (firstStart) {
            state.playing = animator.playing;
        }
    }
    if (!state.playing) {
        return; // 停止中は時刻も遷移も進めない
    }
    const AnimationState* current = animator.FindState(state.currentStateName);
    if (!current) {
        return;
    }
    const std::string motionPath =
        current->motionPath.empty() ? animator.motionPath : current->motionPath;
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(current->clipName) : nullptr;
    const float duration = clip ? clip->duration : 0.0f;

    bool wrapped = false;
    if (!state.clipFinished) {
        // 非有限の速度（NaN等）で時刻が壊れないよう進み幅を検証する。
        const float advance = dt * animator.speed * current->speed;
        state.clipTime += std::isfinite(advance) ? advance : 0.0f;
        if (!std::isfinite(state.clipTime)) {
            state.clipTime = 0.0f;
        }
        if (duration > 0.0f && state.clipTime >= duration) {
            if (current->loop) {
                state.clipTime = std::fmod(state.clipTime, duration);
                wrapped = true;
            } else {
                state.clipTime = duration;
                state.clipFinished = true;
            }
        }
    }
    const float normalized = duration > 0.0f ? state.clipTime / duration : 1.0f;
    state.stateNormalizedTime = std::clamp(normalized, 0.0f, 1.0f);
    // ループで巻き戻ったフレームは終了時刻に到達したものとして扱う。
    const float exitNormalized = wrapped ? 1.0f : state.stateNormalizedTime;

    // 遷移中（クロスフェード中）は新たな遷移を評価しない。
    if (state.fadeElapsed < state.fadeDuration) {
        return;
    }
    // 定義順に評価し、最初に成立した遷移で移る（1フレーム1遷移）。
    for (const AnimationTransition& transition : animator.transitions) {
        if (transition.fromState != "*" && transition.fromState != state.currentStateName) {
            continue;
        }
        if (transition.toState == state.currentStateName) {
            continue; // 自己遷移は扱わない（Any Stateの即時再入防止）
        }
        if (!animator.FindState(transition.toState)) {
            continue;
        }
        if (transition.hasExitTime && exitNormalized < transition.exitTime) {
            continue;
        }
        bool allHold = true;
        for (const TransitionCondition& condition : transition.conditions) {
            if (!ConditionHolds(state, animator, condition)) {
                allHold = false;
                break;
            }
        }
        if (!allHold) {
            continue;
        }
        for (const TransitionCondition& condition : transition.conditions) {
            if (condition.kind == TransitionConditionKind::Trigger) {
                state.triggerParameters.erase(condition.parameter);
            }
        }
        EnterState(state, animator, transition.toState, transition.transitionDuration);
        return;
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
        state.animator = *entity.animator;
        state.hasAnimator = true;
        const float timeAdvance = dt * entity.animator->speed;
        state.time += std::isfinite(timeAdvance) ? timeAdvance : 0.0f;
        if (!std::isfinite(state.time)) {
            state.time = 0.0f;
        }
        state.blinkWeight = entity.animator->blinkEnabled ? ComputeBlinkWeight(state.time) : 0.0f;
        // スプリングボーンのシミュレーション時間を蓄積する（消費は ComputePalettes）。
        state.spring.accumulator = std::min(state.spring.accumulator + dt, 0.25f);
        if (state.fadeElapsed < state.fadeDuration) {
            state.fadeElapsed += dt;
        }
        if (entity.animator->HasStateMachine()) {
            UpdateStateMachine(*entity.animator, state, dt);
            continue;
        }
        if (state.playing && !state.clipFinished) {
            const float clipAdvance = dt * entity.animator->speed;
            state.clipTime += std::isfinite(clipAdvance) ? clipAdvance : 0.0f;
            if (!std::isfinite(state.clipTime)) {
                state.clipTime = 0.0f;
            }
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
    if (state.hasAnimator && state.animator.HasStateMachine()) {
        // ステートマシン使用時は、クリップ名（またはステート名）に一致する
        // ステートへ遷移する。一致が無ければ何もしない。
        for (const AnimationState& animationState : state.animator.states) {
            if (animationState.name == clipName || animationState.clipName == clipName) {
                PlayAnimationState(entityId, animationState.name);
                return;
            }
        }
        if (clipName.empty()) {
            PlayAnimationState(entityId, state.currentStateName);
            return;
        }
        Core::LogError("AnimationSystem: no state for clip: " + clipName);
        return;
    }
    state.fadeFromPlaying = state.playing && !state.clipFinished;
    state.fadeFromMotionPath = state.motionPath;
    state.fadeFromClipName = state.clipName;
    state.fadeFromClipTime = state.clipTime;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.fadeDuration = kFadeDuration;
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
    if (state.hasAnimator && state.animator.HasStateMachine()) {
        const AnimationState* current = state.animator.FindState(state.currentStateName);
        state.fadeFromPlaying = state.playing;
        state.fadeFromMotionPath =
            current && !current->motionPath.empty() ? current->motionPath
                                                    : state.animator.motionPath;
        state.fadeFromClipName = current ? current->clipName : state.clipName;
    } else {
        state.fadeFromPlaying = state.playing && !state.clipFinished;
        state.fadeFromMotionPath = state.motionPath;
        state.fadeFromClipName = state.clipName;
    }
    state.fadeFromClipTime = state.clipTime;
    state.fadeFromPose.clear();
    state.fadeSkeleton = nullptr;
    state.fadeDuration = kFadeDuration;
    state.fadeElapsed = 0.0f;
    state.playing = false;
    state.clipFinished = false;
}

bool AnimationSystem::IsAnimationPlaying(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end() || !it->second.playing || it->second.clipFinished) {
        return false;
    }
    if (it->second.hasAnimator && it->second.animator.HasStateMachine()) {
        return it->second.stateMachineStarted;
    }
    return !it->second.motionPath.empty();
}

void AnimationSystem::SetAnimatorFloat(std::uint32_t entityId, const std::string& name,
                                       float value) {
    m_states[entityId].floatParameters[name] = value;
}

void AnimationSystem::SetAnimatorBool(std::uint32_t entityId, const std::string& name,
                                      bool value) {
    m_states[entityId].boolParameters[name] = value;
}

void AnimationSystem::SetAnimatorTrigger(std::uint32_t entityId, const std::string& name) {
    m_states[entityId].triggerParameters.insert(name);
}

float AnimationSystem::GetAnimatorFloat(std::uint32_t entityId, const std::string& name) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return 0.0f;
    }
    const auto paramIt = it->second.floatParameters.find(name);
    if (paramIt != it->second.floatParameters.end()) {
        return paramIt->second;
    }
    if (it->second.hasAnimator) {
        for (const AnimatorParameter& parameter : it->second.animator.parameters) {
            if (parameter.name == name && parameter.type == AnimatorParameterType::Float) {
                return parameter.defaultFloat;
            }
        }
    }
    return 0.0f;
}

bool AnimationSystem::GetAnimatorBool(std::uint32_t entityId, const std::string& name) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return false;
    }
    const auto paramIt = it->second.boolParameters.find(name);
    if (paramIt != it->second.boolParameters.end()) {
        return paramIt->second;
    }
    if (it->second.hasAnimator) {
        for (const AnimatorParameter& parameter : it->second.animator.parameters) {
            if (parameter.name == name && parameter.type == AnimatorParameterType::Bool) {
                return parameter.defaultBool;
            }
        }
    }
    return false;
}

bool AnimationSystem::IsAnimatorTriggerSet(std::uint32_t entityId,
                                          const std::string& name) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() && it->second.triggerParameters.count(name) > 0;
}

std::string AnimationSystem::GetCurrentStateName(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end() || !it->second.stateMachineStarted) {
        return {};
    }
    return it->second.currentStateName;
}

float AnimationSystem::GetCurrentStateNormalizedTime(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    return it != m_states.end() ? it->second.stateNormalizedTime : 0.0f;
}

void AnimationSystem::PlayAnimationState(std::uint32_t entityId, const std::string& stateName) {
    State& state = m_states[entityId];
    if (!state.hasAnimator || !state.animator.HasStateMachine()) {
        Core::LogError("AnimationSystem: PlayAnimationState without state machine: " +
                       stateName);
        return;
    }
    if (!state.animator.FindState(stateName)) {
        Core::LogError("AnimationSystem: animation state not found: " + stateName);
        return;
    }
    if (!state.stateMachineStarted) {
        InitializeStateMachine(state, state.animator, false);
    }
    // 対応する遷移定義があればそのクロスフェード時間を使う。
    float fadeDuration = kFadeDuration;
    for (const AnimationTransition& transition : state.animator.transitions) {
        if (transition.toState == stateName &&
            (transition.fromState == "*" ||
             transition.fromState == state.currentStateName)) {
            fadeDuration = transition.transitionDuration;
            break;
        }
    }
    EnterState(state, state.animator, stateName, fadeDuration);
}

void AnimationSystem::RestartStateMachine(std::uint32_t entityId) {
    State& state = m_states[entityId];
    if (!state.hasAnimator || !state.animator.HasStateMachine()) {
        return;
    }
    InitializeStateMachine(state, state.animator, true);
    state.playing = true;
}

void AnimationSystem::NotifyStateRenamed(std::uint32_t entityId, const std::string& oldName,
                                         const std::string& newName) {
    const auto it = m_states.find(entityId);
    if (it != m_states.end() && it->second.currentStateName == oldName) {
        it->second.currentStateName = newName;
    }
}

void AnimationSystem::NotifyParameterRenamed(std::uint32_t entityId, const std::string& oldName,
                                             const std::string& newName) {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return;
    }
    State& state = it->second;
    const auto floatIt = state.floatParameters.find(oldName);
    if (floatIt != state.floatParameters.end()) {
        state.floatParameters[newName] = floatIt->second;
        state.floatParameters.erase(floatIt);
    }
    const auto boolIt = state.boolParameters.find(oldName);
    if (boolIt != state.boolParameters.end()) {
        state.boolParameters[newName] = boolIt->second;
        state.boolParameters.erase(boolIt);
    }
    if (state.triggerParameters.erase(oldName) > 0) {
        state.triggerParameters.insert(newName);
    }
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
                                      const Core::Mat4& entityWorld,
                                      std::vector<Core::Mat4>& outPalettes,
                                      std::vector<Core::Mat4>& outNormalPalettes) const {
    AnimatorComponent animator;
    animator.idleEnabled = false;
    animator.blinkEnabled = false;
    if (entity.animator) {
        animator = *entity.animator;
    }
    State& state = m_states[entity.id];

    // 現在のクリップ（ステートマシン使用時は現在ステートのもの）を解決する。
    std::string currentMotionPath = animator.motionPath;
    std::string currentClipName =
        state.clipName.empty() ? animator.clipName : state.clipName;
    bool currentPlaying = state.playing;
    if (animator.HasStateMachine()) {
        currentPlaying = false;
        if (state.stateMachineStarted) {
            if (const AnimationState* current = animator.FindState(state.currentStateName)) {
                currentMotionPath =
                    current->motionPath.empty() ? animator.motionPath : current->motionPath;
                currentClipName = current->clipName;
                currentPlaying = state.playing;
            }
        }
    }

    // 現在のポーズを求める（クリップ再生中はリターゲット、それ以外はレスト）。
    std::vector<BonePose> pose;
    bool clipActive = false;
    const MotionData* motion = GetMotion(currentMotionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(currentClipName) : nullptr;
    const bool fading = state.fadeElapsed < state.fadeDuration;
    if (motion && clip && (currentPlaying || fading)) {
        if (currentPlaying) {
            const RetargetMap& map = GetRetargetMap(state, currentMotionPath, skeleton, *motion);
            EvaluateRetargetedPose(skeleton, *motion, map, *clip, state.clipTime, pose);
            clipActive = true;
        } else {
            EvaluateRestPose(skeleton, pose);
        }
        if (fading) {
            // フェード開始時点のポーズを1回だけ評価して保持する。
            if (state.fadeSkeleton != &skeleton || state.fadeFromPose.size() != skeleton.bones.size()) {
                const MotionData* fromMotion = GetMotion(state.fadeFromMotionPath);
                const AnimationClipData* fromClip =
                    fromMotion ? fromMotion->FindClip(state.fadeFromClipName) : nullptr;
                if (state.fadeFromPlaying && fromMotion && fromClip) {
                    const RetargetMap& fromMap =
                        GetRetargetMap(state, state.fadeFromMotionPath, skeleton, *fromMotion);
                    EvaluateRetargetedPose(skeleton, *fromMotion, fromMap, *fromClip,
                                           state.fadeFromClipTime, state.fadeFromPose);
                } else {
                    EvaluateRestPose(skeleton, state.fadeFromPose);
                }
                state.fadeSkeleton = &skeleton;
            }
            std::vector<BonePose> blended;
            BlendPoses(state.fadeFromPose, pose,
                       std::clamp(state.fadeElapsed / state.fadeDuration, 0.0f, 1.0f),
                       blended);
            pose = std::move(blended);
            clipActive = true;
        }
    } else {
        EvaluateRestPose(skeleton, pose);
        if (fading) {
            // 遷移先クリップが無い場合も、遷移元ポーズからレストへフェードする。
            if (state.fadeSkeleton != &skeleton || state.fadeFromPose.size() != skeleton.bones.size()) {
                const MotionData* fromMotion = GetMotion(state.fadeFromMotionPath);
                const AnimationClipData* fromClip =
                    fromMotion ? fromMotion->FindClip(state.fadeFromClipName) : nullptr;
                if (state.fadeFromPlaying && fromMotion && fromClip) {
                    const RetargetMap& fromMap =
                        GetRetargetMap(state, state.fadeFromMotionPath, skeleton, *fromMotion);
                    EvaluateRetargetedPose(skeleton, *fromMotion, fromMap, *fromClip,
                                           state.fadeFromClipTime, state.fadeFromPose);
                } else {
                    EvaluateRestPose(skeleton, state.fadeFromPose);
                }
                state.fadeSkeleton = &skeleton;
            }
            std::vector<BonePose> blended;
            BlendPoses(state.fadeFromPose, pose,
                       std::clamp(state.fadeElapsed / state.fadeDuration, 0.0f, 1.0f),
                       blended);
            pose = std::move(blended);
            clipActive = true;
        }
    }

    if (animator.idleEnabled && (!clipActive || animator.idleWithClip)) {
        ApplyIdle(skeleton, state.time, pose);
    }
    // アニメーション確定後のポーズへスプリングボーンの揺れを適用する。
    ApplySpringBones(state, animator, skeleton, entityWorld, pose);
    PalettesFromPose(skeleton, pose, outPalettes, outNormalPalettes);
}

void AnimationSystem::SetSpringEnabled(std::uint32_t entityId, bool enabled) {
    m_states[entityId].springEnabledOverride = enabled ? 1 : 0;
}

bool AnimationSystem::IsSpringEnabled(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return false;
    }
    const State& state = it->second;
    if (state.springEnabledOverride >= 0) {
        return state.springEnabledOverride == 1;
    }
    return state.hasAnimator && state.animator.springEnabled;
}

bool AnimationSystem::GetSpringBoneWorldPosition(std::uint32_t entityId,
                                                 const std::string& boneName,
                                                 Core::Vec3& outPosition) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end() || !it->second.spring.skeleton) {
        return false;
    }
    const State::SpringRuntime& runtime = it->second.spring;
    const int bone = FindBoneByName(*runtime.skeleton, boneName);
    if (bone < 0 || bone >= static_cast<int>(runtime.boneChainIndex.size())) {
        return false;
    }
    const int chainIndex = runtime.boneChainIndex[bone];
    if (chainIndex < 0) {
        return false;
    }
    const State::SpringChainRuntime& chain = runtime.chains[chainIndex];
    for (std::size_t i = 0; i < chain.bones.size(); ++i) {
        if (chain.bones[i] == bone && chain.particles[i].valid) {
            outPosition = chain.particles[i].position;
            return true;
        }
    }
    return false;
}

void AnimationSystem::ResetSpringBones(std::uint32_t entityId) {
    State& state = m_states[entityId];
    state.spring.initialized = false;
    state.spring.accumulator = 0.0f;
    for (State::SpringChainRuntime& chain : state.spring.chains) {
        for (State::SpringParticle& particle : chain.particles) {
            particle.valid = false;
        }
    }
}

void AnimationSystem::BuildSpringRuntime(State& state, const AnimatorComponent& animator,
                                         const ModelSkeleton& skeleton) const {
    State::SpringRuntime& runtime = state.spring;
    // 既存粒子の位置をボーン番号で引き継ぐ（設定変更時の跳ねを防ぐ）。
    std::map<int, State::SpringParticle> carried;
    for (const State::SpringChainRuntime& chain : runtime.chains) {
        for (std::size_t i = 0; i < chain.bones.size(); ++i) {
            if (chain.particles[i].valid) {
                carried[chain.bones[i]] = chain.particles[i];
            }
        }
    }
    runtime.skeleton = &skeleton;
    runtime.chains.clear();
    runtime.definitions = animator.springChains;
    runtime.colliders = animator.springColliders;
    runtime.boneChainIndex.assign(skeleton.bones.size(), -1);

    // 子ボーン一覧を作る。
    std::vector<std::vector<int>> children(skeleton.bones.size());
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent >= 0 && parent < static_cast<int>(skeleton.bones.size())) {
            children[parent].push_back(static_cast<int>(i));
        }
    }

    for (const SpringBoneChain& definition : animator.springChains) {
        if (!definition.enabled) {
            continue;
        }
        const int root = FindBoneByName(skeleton, definition.rootBoneName);
        if (root < 0) {
            Core::LogError("AnimationSystem: spring bone root not found: " +
                           definition.rootBoneName);
            continue;
        }
        if (runtime.boneChainIndex[root] >= 0) {
            continue; // 先行チェーンに含まれている
        }
        // 根と子孫を集める（先行チェーンのボーンに当たったらその先は含めない）。
        std::set<int> members;
        std::vector<int> stack{root};
        while (!stack.empty()) {
            const int bone = stack.back();
            stack.pop_back();
            if (runtime.boneChainIndex[bone] >= 0 || members.count(bone) > 0) {
                continue;
            }
            members.insert(bone);
            for (const int child : children[bone]) {
                stack.push_back(child);
            }
        }
        if (members.size() < 2) {
            continue; // 子孫が無いチェーンは揺らしようがない
        }
        State::SpringChainRuntime chain;
        chain.rootBone = root;
        chain.settings = definition;
        const int chainIndex = static_cast<int>(runtime.chains.size());
        // 骨格順（親が先）で並べる。
        for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
            if (members.count(static_cast<int>(i)) == 0) {
                continue;
            }
            chain.bones.push_back(static_cast<int>(i));
            State::SpringParticle particle;
            const auto carriedIt = carried.find(static_cast<int>(i));
            if (carriedIt != carried.end()) {
                particle = carriedIt->second;
            }
            chain.particles.push_back(particle);
            runtime.boneChainIndex[i] = chainIndex;
        }
        runtime.chains.push_back(std::move(chain));
    }
}

void AnimationSystem::ApplySpringBones(State& state, const AnimatorComponent& animator,
                                       const ModelSkeleton& skeleton,
                                       const Core::Mat4& entityWorld,
                                       std::vector<BonePose>& pose) const {
    State::SpringRuntime& runtime = state.spring;
    const bool enabled = state.springEnabledOverride >= 0
                             ? state.springEnabledOverride == 1
                             : animator.springEnabled;
    if (!enabled || animator.springChains.empty() || skeleton.bones.empty()) {
        runtime.initialized = false;
        runtime.accumulator = 0.0f;
        return;
    }
    // 定義が変わっていたら実行時構造を作り直す。
    const bool rebuild = runtime.skeleton != &skeleton || !runtime.initialized ||
                         !SpringChainsEqual(runtime.definitions, animator.springChains) ||
                         !SpringCollidersEqual(runtime.colliders, animator.springColliders);
    if (rebuild) {
        BuildSpringRuntime(state, animator, skeleton);
        runtime.initialized = true;
    }
    if (runtime.chains.empty()) {
        return;
    }

    const std::size_t boneCount = skeleton.bones.size();
    // アニメーション適用後のボーンワールド（モデル空間）を求める。
    std::vector<Core::Mat4> boneWorlds(boneCount, Core::Mat4Identity());
    for (std::size_t i = 0; i < boneCount; ++i) {
        const ModelBone& bone = skeleton.bones[i];
        const Core::Mat4 local = i < pose.size() ? pose[i].local : bone.bindLocal;
        boneWorlds[i] = bone.parent >= 0
                            ? Core::Mat4Multiply(local, boneWorlds[bone.parent])
                            : local;
    }
    // エンティティのスケール（基底ベクトルの長さの平均）。
    float entityScale = 0.0f;
    for (int r = 0; r < 3; ++r) {
        entityScale += Core::Vec3{entityWorld.m[r][0], entityWorld.m[r][1],
                                  entityWorld.m[r][2]}
                           .Length();
    }
    entityScale /= 3.0f;
    if (entityScale <= 0.0f || !std::isfinite(entityScale)) {
        entityScale = 1.0f;
    }
    // 粒子の目標位置（アニメーション位置のワールド座標）。
    const auto targetOf = [&](int bone) {
        return Core::Mat4TransformPoint(entityWorld, Mat4TranslationOf(boneWorlds[bone]));
    };
    // テレポート検出: エンティティが大きく跳んだら粒子を目標へ合わせる。
    const Core::Vec3 entityPosition = Mat4TranslationOf(entityWorld);
    bool teleported = false;
    if (runtime.hasLastEntityPosition) {
        teleported = (entityPosition - runtime.lastEntityPosition).Length() > 1.0f;
    }
    runtime.lastEntityPosition = entityPosition;
    runtime.hasLastEntityPosition = true;

    // 未初期化・テレポート時の粒子は目標位置へ置く。
    for (State::SpringChainRuntime& chain : runtime.chains) {
        for (std::size_t i = 0; i < chain.bones.size(); ++i) {
            State::SpringParticle& particle = chain.particles[i];
            if (!particle.valid || teleported) {
                particle.position = targetOf(chain.bones[i]);
                particle.previous = particle.position;
                particle.valid = true;
            }
        }
    }

    // 球コライダ（ワールド座標）を求める。
    struct Sphere {
        Core::Vec3 center;
        float radius = 0.0f;
    };
    std::vector<Sphere> spheres;
    for (const SpringBoneCollider& collider : runtime.colliders) {
        const int bone = FindBoneByName(skeleton, collider.boneName);
        if (bone < 0) {
            continue;
        }
        Sphere sphere;
        sphere.center = Core::Mat4TransformPoint(
            entityWorld, Core::Mat4TransformPoint(boneWorlds[bone], collider.offset));
        sphere.radius = collider.radius * entityScale;
        spheres.push_back(sphere);
    }

    // 固定タイムステップでシミュレーションする。
    constexpr float kStep = 1.0f / 60.0f;
    constexpr float kGravity = -9.8f;
    int steps = static_cast<int>(runtime.accumulator / kStep);
    steps = std::min(steps, 4);
    runtime.accumulator -= static_cast<float>(steps) * kStep;
    if (runtime.accumulator >= kStep) {
        runtime.accumulator = 0.0f; // 消化しきれない分は捨てて暴走を防ぐ
    }
    // バインド姿勢でのボーン間距離（モデル空間）を求めておく。
    const auto bindLength = [&](int bone) {
        const int parent = skeleton.bones[bone].parent;
        if (parent < 0) {
            return 0.0f;
        }
        return (Mat4TranslationOf(skeleton.bones[bone].bindWorld) -
                Mat4TranslationOf(skeleton.bones[parent].bindWorld))
            .Length();
    };
    // ボーン→チェーン内粒子番号の対応表（制約解決で使う）。
    std::vector<int> particleIndex(boneCount, -1);
    for (const State::SpringChainRuntime& chain : runtime.chains) {
        for (std::size_t i = 0; i < chain.bones.size(); ++i) {
            particleIndex[chain.bones[i]] = static_cast<int>(i);
        }
    }
    for (int step = 0; step < steps; ++step) {
        for (std::size_t chainIdx = 0; chainIdx < runtime.chains.size(); ++chainIdx) {
            State::SpringChainRuntime& chain = runtime.chains[chainIdx];
            const SpringBoneChain& settings = chain.settings;
            const float keepVelocity = 1.0f - std::clamp(settings.damping, 0.0f, 1.0f);
            const Core::Vec3 gravity{0.0f, kGravity * settings.gravityScale * kStep * kStep,
                                     0.0f};
            // Verlet積分（根はアニメーション位置に固定する）。
            for (std::size_t i = 0; i < chain.bones.size(); ++i) {
                State::SpringParticle& particle = chain.particles[i];
                const Core::Vec3 target = targetOf(chain.bones[i]);
                if (chain.bones[i] == chain.rootBone) {
                    particle.previous = particle.position;
                    particle.position = target;
                    continue;
                }
                const Core::Vec3 velocity = (particle.position - particle.previous) * keepVelocity;
                Core::Vec3 next = particle.position + velocity + gravity;
                // 剛性: アニメーション位置へ引き戻す。
                next = next + (target - next) * std::clamp(settings.stiffness, 0.0f, 1.0f);
                particle.previous = particle.position;
                particle.position = next;
            }
            // 距離制約と球コライダを交互に解く。
            const auto solveConstraints = [&]() {
                for (std::size_t i = 0; i < chain.bones.size(); ++i) {
                    const int bone = chain.bones[i];
                    if (bone == chain.rootBone) {
                        continue;
                    }
                    const int parent = skeleton.bones[bone].parent;
                    // 親粒子の位置（親がチェーン外ならアニメーション位置）。
                    Core::Vec3 parentPosition = targetOf(parent);
                    if (parent >= 0 && particleIndex[parent] >= 0 &&
                        runtime.boneChainIndex[parent] == static_cast<int>(chainIdx)) {
                        parentPosition = chain.particles[particleIndex[parent]].position;
                    }
                    State::SpringParticle& particle = chain.particles[i];
                    Core::Vec3 delta = particle.position - parentPosition;
                    const float distance = delta.Length();
                    const float restLength = bindLength(bone) * entityScale;
                    if (distance > 0.000001f && restLength > 0.0f) {
                        particle.position = parentPosition + delta * (restLength / distance);
                    }
                }
            };
            solveConstraints();
            for (std::size_t i = 0; i < chain.bones.size(); ++i) {
                if (chain.bones[i] == chain.rootBone) {
                    continue;
                }
                State::SpringParticle& particle = chain.particles[i];
                for (const Sphere& sphere : spheres) {
                    const float minDistance = sphere.radius + settings.radius * entityScale;
                    Core::Vec3 delta = particle.position - sphere.center;
                    const float distance = delta.Length();
                    if (distance < minDistance) {
                        if (distance > 0.000001f) {
                            particle.position = sphere.center + delta * (minDistance / distance);
                        } else {
                            particle.position = sphere.center + Core::Vec3{0.0f, minDistance, 0.0f};
                        }
                    }
                }
            }
            solveConstraints();
        }
    }

    // 粒子位置からボーン回転を再計算してポーズへ書き戻す。
    const Core::Mat4 inverseEntityWorld = Core::Mat4Inverse(entityWorld);
    std::vector<Core::Mat4> newWorlds = boneWorlds;
    // チェーン内での親子関係とモデル空間粒子位置を用意する。
    std::vector<Core::Vec3> modelParticles(boneCount);
    std::vector<char> hasParticle(boneCount, 0);
    for (const State::SpringChainRuntime& chain : runtime.chains) {
        for (std::size_t i = 0; i < chain.bones.size(); ++i) {
            modelParticles[chain.bones[i]] = Core::Mat4TransformPoint(
                inverseEntityWorld, chain.particles[i].position);
            hasParticle[chain.bones[i]] = 1;
        }
    }
    for (std::size_t i = 0; i < boneCount; ++i) {
        const ModelBone& bone = skeleton.bones[i];
        const Core::Mat4 parentWorld =
            bone.parent >= 0 ? newWorlds[bone.parent] : Core::Mat4Identity();
        const int chainIndex = runtime.boneChainIndex[i];
        const Core::Mat4 animatedLocal = i < pose.size() ? pose[i].local : bone.bindLocal;
        if (chainIndex < 0 || i >= pose.size()) {
            newWorlds[i] = bone.parent >= 0
                               ? Core::Mat4Multiply(animatedLocal, parentWorld)
                               : animatedLocal;
            continue;
        }
        // チェーン内の子への方向（複数ある場合は長さ重み付き平均）で回転を決める。
        Core::Vec3 animDirection{};
        Core::Vec3 simDirection{};
        for (std::size_t c = 0; c < boneCount; ++c) {
            if (skeleton.bones[c].parent != static_cast<int>(i) ||
                runtime.boneChainIndex[c] != chainIndex) {
                continue;
            }
            const float weight = std::max(bindLength(static_cast<int>(c)), 0.0001f);
            animDirection = animDirection +
                            (Mat4TranslationOf(boneWorlds[c]) - Mat4TranslationOf(boneWorlds[i]))
                                    .Normalized() *
                                weight;
            simDirection =
                simDirection + (modelParticles[c] - modelParticles[i]).Normalized() * weight;
        }
        if (animDirection.Length() <= 0.0f || simDirection.Length() <= 0.0f) {
            // 末端ボーンはアニメーションの回転を維持し、親の変形に追従する。
            newWorlds[i] = bone.parent >= 0
                               ? Core::Mat4Multiply(pose[i].local, parentWorld)
                               : pose[i].local;
            continue;
        }
        const Core::Quat swing = QuatFromTo(animDirection, simDirection);
        Core::Mat4 desiredWorld =
            Core::Mat4Multiply(Mat4RotationOf(boneWorlds[i]), Core::Mat4FromQuat(swing));
        desiredWorld.m[3][0] = modelParticles[i].x;
        desiredWorld.m[3][1] = modelParticles[i].y;
        desiredWorld.m[3][2] = modelParticles[i].z;
        Core::Mat4 local = bone.parent >= 0
                               ? Core::Mat4Multiply(desiredWorld, Core::Mat4Inverse(parentWorld))
                               : desiredWorld;
        // 平行移動はアニメーション側の値を保ち、回転だけを差し替える。
        local.m[3][0] = pose[i].local.m[3][0];
        local.m[3][1] = pose[i].local.m[3][1];
        local.m[3][2] = pose[i].local.m[3][2];
        pose[i].local = local;
        newWorlds[i] = bone.parent >= 0 ? Core::Mat4Multiply(local, parentWorld) : local;
    }
}

std::vector<SpringBoneChain> DetectSpringBoneChains(const ModelSkeleton& skeleton) {
    std::vector<SpringBoneChain> chains;
    const auto normalized = [](const std::string& name) {
        std::string result;
        for (const char c : BoneBaseName(name)) {
            if (c == '_' || c == '.' || c == '-' || c == ' ') {
                continue;
            }
            result += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return result;
    };
    const auto matches = [&](const std::string& name, std::string* matchedPattern) {
        static const char* kPatterns[] = {"hair", "ahoge", "tail", "ribbon", "skirt",
                                          "cape", "cloth", "twin", "pony", "lace",
                                          "sleeve", "ear", "fishbone", "wing"};
        const std::string text = normalized(name);
        if (text.find("twist") != std::string::npos) {
            return false; // ねじれ補助ボーンは対象外
        }
        // "cape" だけは区切り文字を残した名前でも照合する。
        // 区切り除去後の照合だけだと "Cap.E"（帽子の部品）まで一致してしまうため。
        std::string rawLower = BoneBaseName(name);
        for (char& c : rawLower) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        for (const char* pattern : kPatterns) {
            const std::string& target =
                std::string(pattern) == "cape" ? rawLower : text;
            if (target.find(pattern) != std::string::npos) {
                if (matchedPattern) {
                    *matchedPattern = pattern;
                }
                return true;
            }
        }
        return false;
    };
    // 子ボーンを持つかどうか。
    std::vector<char> hasChild(skeleton.bones.size(), 0);
    for (const ModelBone& bone : skeleton.bones) {
        if (bone.parent >= 0 && bone.parent < static_cast<int>(skeleton.bones.size())) {
            hasChild[bone.parent] = 1;
        }
    }
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
        const ModelBone& bone = skeleton.bones[i];
        std::string pattern;
        if (!matches(bone.name, &pattern) || !hasChild[i]) {
            continue;
        }
        // 親も同パターンなら根ではない（チェーンの途中）。
        if (bone.parent >= 0 && matches(skeleton.bones[bone.parent].name, nullptr)) {
            continue;
        }
        SpringBoneChain chain;
        chain.rootBoneName = bone.name;
        if (pattern == "tail") {
            chain.stiffness = 0.25f;
            chain.damping = 0.2f;
        } else if (pattern == "ear") {
            chain.stiffness = 0.7f;
            chain.damping = 0.35f;
            chain.gravityScale = 0.3f;
        } else if (pattern == "lace" || pattern == "sleeve") {
            chain.stiffness = 0.5f;
        }
        chains.push_back(std::move(chain));
    }
    return chains;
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
