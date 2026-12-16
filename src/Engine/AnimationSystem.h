#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../Core/Math.h"
#include "AnimationClip.h"
#include "ModelLoader.h"
#include "Scene.h"

namespace MuDX::Engine {

// ボーンアニメーションの実行時状態（エンティティごとの時刻・クリップ再生・
// ブレンドシェイプウェイト）。モーションFBXの読み込みとリターゲット対応付けも
// ここでキャッシュする。
class AnimationSystem {
public:
    // モーションFBXの相対パス解決基準フォルダ（エディタ: プロジェクト、Player: exeのフォルダ）。
    void SetAssetBaseDirectory(const std::wstring& directory) {
        m_assetBaseDirectory = directory;
    }

    // シーン開始時に呼ぶ（時刻・クリップ再生状態・スクリプト設定ウェイトをリセットする）。
    void StartScene(const Scene& scene);
    // 全状態を消す（シーン切り替え・Play停止時）。
    void Reset();
    // AnimatorComponent を持つエンティティの時刻とクリップ再生を進める。
    void Update(const Scene& scene, float deltaTime);

    float GetTime(std::uint32_t entityId) const;
    float GetBlinkWeight(std::uint32_t entityId) const;
    // C#スクリプトからのブレンドシェイプ設定（描画時に骨格へ対応付けられる）。
    void SetBlendShape(std::uint32_t entityId, const std::string& name, float weight);
    // 設定済みウェイトを返す（未設定は0。eye_close は瞬きの値も反映する）。
    float GetBlendShape(std::uint32_t entityId, const std::string& name) const;
    const std::map<std::string, float>* GetBlendWeights(std::uint32_t entityId) const;

    // クリップ再生制御（C# Entity.PlayAnimation 等から呼ばれる）。
    // clipName が空の場合は AnimatorComponent のクリップ（無ければ先頭）を使う。
    // ステートマシン使用時は、clipName と一致するステートがあればそこへ遷移する。
    void PlayAnimation(std::uint32_t entityId, const std::string& clipName);
    void StopAnimation(std::uint32_t entityId);
    bool IsAnimationPlaying(std::uint32_t entityId) const;
    // エディタ用: モーションFBXのクリップ名一覧（読み込み失敗時は空）。
    std::vector<std::string> GetMotionClipNames(const std::string& motionPath);

    // ステートマシンのパラメータ操作（C# Entity.SetAnimatorFloat 等から呼ばれる）。
    void SetAnimatorFloat(std::uint32_t entityId, const std::string& name, float value);
    void SetAnimatorBool(std::uint32_t entityId, const std::string& name, bool value);
    void SetAnimatorTrigger(std::uint32_t entityId, const std::string& name);
    float GetAnimatorFloat(std::uint32_t entityId, const std::string& name) const;
    bool GetAnimatorBool(std::uint32_t entityId, const std::string& name) const;
    bool IsAnimatorTriggerSet(std::uint32_t entityId, const std::string& name) const;
    // 現在のステート名（ステートマシン未使用・未開始なら空）。
    std::string GetCurrentStateName(std::uint32_t entityId) const;
    // 現在ステートの正規化時刻（0〜1。エディタ表示用）。
    float GetCurrentStateNormalizedTime(std::uint32_t entityId) const;
    // 指定ステートへ即時遷移する（クロスフェード付き）。見つからなければ何もしない。
    void PlayAnimationState(std::uint32_t entityId, const std::string& stateName);
    // パラメータと現在ステートを開始状態へ戻す（エディタの再開始用）。
    void RestartStateMachine(std::uint32_t entityId);

    // クリップ＋アイドル＋クロスフェード込みでボーンパレットを計算する。
    void ComputePalettes(const Entity& entity, const ModelSkeleton& skeleton,
                         std::vector<Core::Mat4>& outPalettes,
                         std::vector<Core::Mat4>& outNormalPalettes) const;

private:
    struct State {
        float time = 0.0f;
        float blinkWeight = 0.0f;
        std::map<std::string, float> weights;
        // クリップ再生
        std::string motionPath;  // 直近のUpdateで見た AnimatorComponent の値
        bool playing = false;
        bool clipFinished = false;
        std::string clipName;    // 再生中クリップ（空なら AnimatorComponent の値）
        float clipTime = 0.0f;
        // クロスフェード
        float fadeElapsed = 1e9f;
        float fadeDuration = 0.2f;
        bool fadeFromPlaying = false;
        std::string fadeFromMotionPath;
        std::string fadeFromClipName;
        float fadeFromClipTime = 0.0f;
        std::vector<BonePose> fadeFromPose;
        const ModelSkeleton* fadeSkeleton = nullptr;
        // リターゲット対応付けキャッシュ（モーションごと）
        const ModelSkeleton* mappedSkeleton = nullptr;
        std::map<std::string, RetargetMap> retargetMaps;
        // ステートマシン実行時
        AnimatorComponent animator; // 直近のUpdate/StartSceneで見た定義（API検証用）
        bool hasAnimator = false;
        bool stateMachineStarted = false;
        std::string currentStateName;
        float stateNormalizedTime = 0.0f;
        std::map<std::string, float> floatParameters;
        std::map<std::string, bool> boolParameters;
        std::set<std::string> triggerParameters;
    };
    mutable std::map<std::uint32_t, State> m_states;
    std::wstring m_assetBaseDirectory;
    mutable std::map<std::string, MotionData> m_motionCache;
    mutable std::set<std::string> m_failedMotions;

    void InitializeStateMachine(State& state, const AnimatorComponent& animator);
    void EnterState(State& state, const AnimatorComponent& animator,
                    const std::string& stateName, float fadeDuration);
    static bool ConditionHolds(const State& state, const TransitionCondition& condition);
    void UpdateStateMachine(const AnimatorComponent& animator, State& state, float dt);

    std::wstring ResolveAssetPath(const std::string& relativePath) const;
    const MotionData* GetMotion(const std::string& motionPath) const;
    const RetargetMap& GetRetargetMap(State& state, const std::string& motionPath,
                                      const ModelSkeleton& skeleton,
                                      const MotionData& motion) const;
};

// 瞬きウェイト（0〜1）を時刻から求める。数秒周期で短く1へ達する。
float ComputeBlinkWeight(float time);

// 骨格と時刻からボーンパレット（inverseBind × ボーンワールド）と
// 法線用パレット（その逆転置）を計算する（アイドルのみ。AnimationSystem が
// 無い場合のフォールバック）。
void ComputeBonePalettes(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float time, std::vector<Core::Mat4>& outPalettes,
                         std::vector<Core::Mat4>& outNormalPalettes);

// ブレンドシェイプの実効ウェイトをチャンネル順に求める。
// 既定ウェイトへスクリプト設定を上書きし、瞬きは eye_close へ最大値で合成する。
void ComputeMorphWeights(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float blinkWeight,
                         const std::map<std::string, float>* scriptWeights,
                         std::vector<float>& outWeights);

} // namespace MuDX::Engine
