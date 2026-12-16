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
    // エディタでステート/パラメータが改名されたときに実行時状態の名前も追随させる。
    void NotifyStateRenamed(std::uint32_t entityId, const std::string& oldName,
                            const std::string& newName);
    void NotifyParameterRenamed(std::uint32_t entityId, const std::string& oldName,
                                const std::string& newName);

    // スプリングボーンの有効/無効（C# Entity.SetSpringEnabled から呼ばれる）。
    // AnimatorComponent の設定より優先される。
    void SetSpringEnabled(std::uint32_t entityId, bool enabled);
    bool IsSpringEnabled(std::uint32_t entityId) const;
    // スプリング粒子の現在のワールド位置（デバッグ・検証用。無ければ false）。
    bool GetSpringBoneWorldPosition(std::uint32_t entityId, const std::string& boneName,
                                    Core::Vec3& outPosition) const;
    // スプリング粒子の状態をリセットする（テレポート時など）。
    void ResetSpringBones(std::uint32_t entityId);

    // クリップ＋アイドル＋クロスフェード＋スプリングボーン込みでボーンパレットを計算する。
    // entityWorld はスプリングのワールド空間シミュレーションに使う。
    void ComputePalettes(const Entity& entity, const ModelSkeleton& skeleton,
                         const Core::Mat4& entityWorld,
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
        // スプリングボーン実行時
        struct SpringParticle {
            Core::Vec3 position; // 現在位置（ワールド）
            Core::Vec3 previous; // 前ステップの位置（ワールド）
            bool valid = false;  // 位置が初期化済みか
        };
        struct SpringChainRuntime {
            int rootBone = -1;
            std::vector<int> bones;              // 根＋子孫（親が先の順）
            std::vector<SpringParticle> particles; // bones と対応
            SpringBoneChain settings;            // 構築時の設定（変更検出用）
        };
        struct SpringRuntime {
            const ModelSkeleton* skeleton = nullptr;
            std::vector<SpringChainRuntime> chains;
            std::vector<SpringBoneChain> definitions;  // 構築時の定義（変更検出用）
            std::vector<SpringBoneCollider> colliders; // 構築時の設定（変更検出用）
            std::vector<int> boneChainIndex; // ボーン→チェーン番号（-1は対象外）
            bool initialized = false;
            float accumulator = 0.0f; // 未消化のシミュレーション時間
            Core::Vec3 lastEntityPosition{};
            bool hasLastEntityPosition = false;
        };
        SpringRuntime spring;
        int springEnabledOverride = -1; // -1: Animator設定に従う、0: 無効、1: 有効
    };
    mutable std::map<std::uint32_t, State> m_states;
    std::wstring m_assetBaseDirectory;
    mutable std::map<std::string, MotionData> m_motionCache;
    mutable std::set<std::string> m_failedMotions;

    // resetParameters が false の場合は現在のパラメータ値を保持し、
    // 未設定のものだけ既定値で補う（現在ステート消失時の復旧用）。
    void InitializeStateMachine(State& state, const AnimatorComponent& animator,
                                bool resetParameters);
    void EnterState(State& state, const AnimatorComponent& animator,
                    const std::string& stateName, float fadeDuration);
    static bool ConditionHolds(const State& state, const AnimatorComponent& animator,
                               const TransitionCondition& condition);
    void UpdateStateMachine(const AnimatorComponent& animator, State& state, float dt);

    std::wstring ResolveAssetPath(const std::string& relativePath) const;
    const MotionData* GetMotion(const std::string& motionPath) const;
    const RetargetMap& GetRetargetMap(State& state, const std::string& motionPath,
                                      const ModelSkeleton& skeleton,
                                      const MotionData& motion) const;

    // スプリングボーン: アニメーション確定後のポーズへ揺れを適用する。
    void ApplySpringBones(State& state, const AnimatorComponent& animator,
                          const ModelSkeleton& skeleton, const Core::Mat4& entityWorld,
                          std::vector<BonePose>& pose) const;
    // チェーン定義から実行時構造を構築する（粒子の位置は可能な限り引き継ぐ）。
    void BuildSpringRuntime(State& state, const AnimatorComponent& animator,
                            const ModelSkeleton& skeleton) const;
};

// 瞬きウェイト（0〜1）を時刻から求める。数秒周期で短く1へ達する。
float ComputeBlinkWeight(float time);

// 骨格と時刻からボーンパレット（inverseBind × ボーンワールド）と
// 法線用パレット（その逆転置）を計算する（アイドルのみ。AnimationSystem が
// 無い場合のフォールバック）。
void ComputeBonePalettes(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float time, std::vector<Core::Mat4>& outPalettes,
                         std::vector<Core::Mat4>& outNormalPalettes);

// ボーン名のパターンからスプリングボーンのチェーン候補を検出する。
// 髪・尻尾・リボン等の名前を持つボーンのうち、親が同パターンでないものを根とし、
// 子孫が1つ以上あるものだけを返す（既定パラメータ付き）。
std::vector<SpringBoneChain> DetectSpringBoneChains(const ModelSkeleton& skeleton);

// ブレンドシェイプの実効ウェイトをチャンネル順に求める。
// 既定ウェイトへスクリプト設定を上書きし、瞬きは eye_close へ最大値で合成する。
void ComputeMorphWeights(const ModelSkeleton& skeleton, const AnimatorComponent& animator,
                         float blinkWeight,
                         const std::map<std::string, float>* scriptWeights,
                         std::vector<float>& outWeights);

} // namespace MuDX::Engine
