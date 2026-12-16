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
                InitializeStateMachine(state, *entity.animator);
                state.playing = entity.animator->playing;
            } else {
                state.playing =
                    entity.animator->playing && !entity.animator->motionPath.empty();
            }
            m_states[entity.id] = std::move(state);
        }
    }
}

void AnimationSystem::InitializeStateMachine(State& state, const AnimatorComponent& animator) {
    state.floatParameters.clear();
    state.boolParameters.clear();
    state.triggerParameters.clear();
    for (const AnimatorParameter& parameter : animator.parameters) {
        if (parameter.type == AnimatorParameterType::Float) {
            state.floatParameters[parameter.name] = parameter.defaultFloat;
        } else if (parameter.type == AnimatorParameterType::Bool) {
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

bool AnimationSystem::ConditionHolds(const State& state, const TransitionCondition& condition) {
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
        InitializeStateMachine(state, animator);
        state.playing = animator.playing;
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
        state.clipTime += dt * animator.speed * current->speed;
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
            if (!ConditionHolds(state, condition)) {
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
        state.time += dt * entity.animator->speed;
        state.blinkWeight = entity.animator->blinkEnabled ? ComputeBlinkWeight(state.time) : 0.0f;
        if (state.fadeElapsed < state.fadeDuration) {
            state.fadeElapsed += dt;
        }
        if (entity.animator->HasStateMachine()) {
            UpdateStateMachine(*entity.animator, state, dt);
            continue;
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
        InitializeStateMachine(state, state.animator);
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
    InitializeStateMachine(state, state.animator);
    state.playing = true;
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
