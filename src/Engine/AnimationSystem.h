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
    // ルートモーション（ApplyToEntity）のエンティティ移動もここで適用する。
    void Update(Scene& scene, float deltaTime);
    // ルートモーションをエンティティへ適用するか（Player: 常時、エディタ: Play中のみ。
    // 編集プレビューでは無効にしてシーンを書き換えない）。
    void SetApplyRootMotionToEntities(bool enabled) {
        m_applyRootMotionToEntities = enabled;
    }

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
    // エディタ用: モーションFBXのクリップ長（秒。読み込み失敗時は0）。
    float GetMotionClipDuration(const std::string& motionPath,
                                const std::string& clipName);

    // アニメーションプレビュー（エディタ用。Playせずにモーションを再生確認する）。
    // プレビュー状態は AnimationSystem 内だけに保持し、シーンデータへは書かない
    // （未保存判定・Undo・保存に影響しない）。プレビュー中は対象エンティティの
    // ポーズをプレビュー時刻で評価し、ルートモーションはその場再生にする。
    struct PreviewInfo {
        bool active = false;
        std::uint32_t entityId = 0;
        std::string motionPath;
        std::string clipName;
        float time = 0.0f;
        float duration = 0.0f;
        bool playing = false;
        bool loop = true;
        float speed = 1.0f;
    };
    // プレビューを開始する（既存プレビューは置き換える）。開始前の再生状態は
    // 停止時に復元する。モーションが読めない場合は開始せず false を返す。
    bool StartPreview(std::uint32_t entityId, const std::string& motionPath,
                      const std::string& clipName);
    // プレビューを止めて開始前の表示へ戻す。
    void StopPreview();
    const PreviewInfo& GetPreview() const { return m_preview; }
    bool IsPreviewActiveFor(std::uint32_t entityId) const {
        return m_preview.active && m_preview.entityId == entityId;
    }
    void SetPreviewPlaying(bool playing);
    // プレビュー時刻を設定する（シーク。範囲外はクランプする）。
    void SetPreviewTime(float time);
    void SetPreviewLoop(bool loop) { m_preview.loop = loop; }
    void SetPreviewSpeed(float speed);
    // プレビュー中のモーション/クリップを切り替える（時刻は先頭へ戻す）。
    // 読めない場合は何もしない。
    void SetPreviewClip(const std::string& motionPath, const std::string& clipName);
    // モーション内のクリップ名を解決する（実在すればその名前、無ければ
    // 先頭クリップ名。通常再生の FindClip フォールバックと揃える。
    // モーションが読めない・クリップが無い場合は空）。
    std::string ResolvePreviewClipName(const std::string& motionPath,
                                       const std::string& clipName) const;
    // プレビュー対象が Animator の現在の設定でも提供されているか
    // （モーション参照の変更・ステート削除などで外れたら false）。
    bool IsPreviewValidForAnimator(const AnimatorComponent& animator) const;
    // 指定パスのモーションキャッシュを忘れる（エディタのアセット操作用）。
    // ファイルの移動・改名・削除後に古い内容が再生されないようにする。
    void ForgetMotion(const std::string& motionPath) {
        if (m_preview.active && m_preview.motionPath == motionPath) {
            StopPreview();
        }
        m_motionCache.erase(motionPath);
        m_failedMotions.erase(motionPath);
    }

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

    // IKの実行時操作（C# Entity.SetLookAtTarget 等から呼ばれる）。
    // AnimatorComponent の設定より優先される上書きとして保持する。
    void SetLookAtTarget(std::uint32_t entityId, const std::string& entityName);
    void ClearLookAtTarget(std::uint32_t entityId);
    void SetLookAtWeight(std::uint32_t entityId, float weight);
    float GetLookAtWeight(std::uint32_t entityId) const;
    // 視線追従の応答時間（秒。0で即時追従）。AnimatorComponent の設定より優先される。
    void SetLookAtSmoothTime(std::uint32_t entityId, float smoothTime);
    float GetLookAtSmoothTime(std::uint32_t entityId) const;
    void SetFootIkEnabled(std::uint32_t entityId, bool enabled);
    bool IsFootIkEnabled(std::uint32_t entityId) const;
    void SetIkChainWeight(std::uint32_t entityId, const std::string& rootBoneName,
                          float weight);
    float GetIkChainWeight(std::uint32_t entityId, const std::string& rootBoneName) const;
    // 直近の ComputePalettes でのボーン位置（モデル空間。デバッグ・検証用）。
    bool GetBoneWorldPosition(std::uint32_t entityId, const std::string& boneName,
                              Core::Vec3& outPosition) const;
    // スプリング粒子の現在のワールド位置（デバッグ・検証用。無ければ false）。
    bool GetSpringBoneWorldPosition(std::uint32_t entityId, const std::string& boneName,
                                    Core::Vec3& outPosition) const;
    // スプリング粒子の状態をリセットする（テレポート時など）。
    void ResetSpringBones(std::uint32_t entityId);

    // ルートモーションの実行時操作（C# Entity.RootMotionMode から呼ばれる）。
    // AnimatorComponent の設定より優先される上書きとして保持する。
    void SetRootMotionMode(std::uint32_t entityId, RootMotionMode mode);
    // 実効ルートモーション（上書き＞現在ステート＞Animator設定）。
    RootMotionMode GetRootMotionMode(std::uint32_t entityId) const;
    // 直近の ComputePalettes でのルート変位（モデル空間。デバッグ・検証用）。
    bool GetRootOffset(std::uint32_t entityId, Core::Vec3& outOffset) const;

    // クリップ＋アイドル＋クロスフェード＋IK＋スプリングボーン込みで
    // ボーンパレットを計算する。entityWorld はスプリングとIKの
    // ワールド空間計算に使う。scene はIKの対象解決と足IKのレイキャストに
    // 使う（nullptr の場合はIKを適用しない）。
    void ComputePalettes(const Entity& entity, const ModelSkeleton& skeleton,
                         const Core::Mat4& entityWorld,
                         std::vector<Core::Mat4>& outPalettes,
                         std::vector<Core::Mat4>& outNormalPalettes,
                         const Scene* scene = nullptr) const;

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
        // 割り込み遷移で捕捉したブレンド中ポーズが fadeFromPose に確定済みか。
        // true の間は ComputePalettes で遷移元ポーズを再評価しない。
        bool fadeFromCaptured = false;
        // 捕捉ポーズのルートモーション情報（ブレンド済み。捕捉時のみ有効）。
        bool fadeFromRootValid = false;
        Core::Vec3 fadeFromRootOffset{};    // ルート変位
        Core::Vec3 fadeFromRootReference{}; // ルート基準位置
        Core::Vec3 fadeFromSubtract{};      // ボーン側の差し引き量
        Core::Vec3 fadeFromAppliedOffset{}; // エンティティ適用変位
        Core::Vec3 fadeFromVisualVelocity{}; // 捕捉直前の見た目の移動速度（水平）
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
        // IK実行時上書き（C#から設定。AnimatorComponent の設定より優先）。
        bool lookAtOverrideActive = false; // 上書きが有効か
        bool lookAtOverrideEnabled = false;
        std::string lookAtTargetOverride;
        float lookAtWeightOverride = -1.0f; // 負なら上書きなし
        float lookAtSmoothTimeOverride = -1.0f; // 負なら上書きなし
        // 視線平滑化の実行時状態（平滑化後の対象位置と実効ウェイト）。
        Core::Vec3 smoothedLookTarget{};
        float smoothedLookWeight = 0.0f;
        bool lookSmoothingInitialized = false;
        // IKの時間進行（Updateで蓄積し、ComputePalettes の ApplyIk で消費する）。
        float ikAccumulatedTime = 0.0f;
        // 足IKの骨盤調整量（時間平滑化済み。接地足が無い間は保持する）。
        float pelvisShift = 0.0f;
        bool pelvisShiftInitialized = false;
        // 足の相対速度を求めるための前フレームのエンティティ位置。
        Core::Vec3 prevIkEntityPosition{};
        bool hasPrevIkEntityPosition = false;
        int footIkOverride = -1;            // -1: Animator設定に従う、0: 無効、1: 有効
        std::map<std::string, float> ikChainWeightOverrides; // 根ボーン名→ウェイト
        // IK用の骨格キャッシュ（正面方向・主要ボーン・脚チェーン）。
        struct IkCache {
            const ModelSkeleton* skeleton = nullptr;
            // 骨格の指紋（ボーン名と親子関係のハッシュ）。ポインタだけでは
            // 解放済み骨格のアドレス再利用を検出できないため、内容でも判定する。
            std::uint64_t fingerprint = 0;
            Core::Vec3 modelForward{0.0f, 0.0f, -1.0f}; // バインド時の正面（モデル空間）
            int hipsBone = -1;
            int chestBone = -1;
            int neckBone = -1;
            int headBone = -1;
            struct LegChain {
                int root = -1; // UpperLeg
                int mid = -1;  // LowerLeg
                int end = -1;  // Foot
                float autoOffset = 0.0f; // バインド姿勢から求めた足の高さ
                float legLength = 0.0f;  // 脚の全長（浮き判定に使う）
                int tipBone = -1;        // つま先（足の最深子孫、めり込み補正用）
                Core::Vec3 tipOffsetLocal{}; // 足ボーン空間でのつま先位置（バインド時）
                // 遊脚判定の実行時状態（歩行時の接地ウェイト）。
                Core::Vec3 prevFootPosition{}; // 前フレームの足位置（ワールド、IK適用前）
                bool hasPrevFootPosition = false;
                float plantWeight = 1.0f; // 接地ウェイト（0: 遊脚、1: 接地）
                bool plantWeightInitialized = false;
                // フットロック（接地中の足を地面へ固定して滑りを抑える）。
                bool lockActive = false;
                Core::Vec3 lockPosition{}; // 固定先の足位置（ワールド）
                float lockWeight = 0.0f;   // ロックの効き具合（0〜1、平滑化済み）
            };
            std::vector<LegChain> legs;
        };
        IkCache ikCache;
        // 直近の ComputePalettes でのボーンワールド行列（モデル空間）。
        std::vector<Core::Mat4> lastBoneWorlds;
        const ModelSkeleton* lastSkeleton = nullptr;
        // ルートモーション実行時（変位はモデル空間、基準はクリップ開始位置）。
        int rootMotionModeOverride = -1; // -1: 設定に従う、0〜2: C#上書き
        RootMotionMode fadeFromRootMotionMode = RootMotionMode::BoneRoot; // フェード元のモード
        Core::Vec3 rootOffset{};         // 現在のルート変位
        // 前回 ComputePalettes 時の「ボーン側が運ぶ水平変位」
        // （ルート位置−基準−差し引き分）。見た目の移動は
        // エンティティ移動＋この値で決まるため、モード切替や
        // クロスフェードで担い分が変わってもエンティティ側で補える。
        Core::Vec3 prevCarriedRoot{};
        Core::Vec3 prevOffsetTo{};       // 前回の遷移先クリップ変位（増分計算用）
        bool prevHasRootTo = false;      // 前回ルート変位が取れたか
        bool rootOffsetValid = false;    // 上記の前回値が有効か
        float prevRootClipTime = 0.0f;   // 前回のクリップ時刻（二重計算の検出用）
        float prevRootFadeElapsed = 0.0f; // 前回のフェード経過（二重計算の検出用）
        int rootWrapCount = 0;           // 未消費のループ巻き戻し回数（Updateで数える）
        float lastDeltaTime = 0.0f;      // 直近Updateのdt（フェード元速度の積分用）
        std::uint64_t rootSkeletonFingerprint = 0; // 骨格の指紋（差し替え検出用）
        bool rootSkeletonSeen = false;   // 指紋を一度でも記録したか
        int prevRootMode = -1;           // 前回の実効モード（切替検出用）
        bool carriedBlendActive = false; // モード切替時の担い分ブレンド中か
        float carriedBlendElapsed = 0.0f;
        Core::Vec3 carriedBlendFrom{};        // ブレンド開始時の担い分
        Core::Vec3 carriedBlendDesiredFrom{}; // ブレンド開始時の目標担い分
        bool rootCreditFromClipStart = true;  // 基準取り直し時にクリップ開始からの移動を数えるか
        float prevFadeSmoothWeight = 0.0f;    // 前回のフェード重み（滑らか補間後）
        // 前回 ComputePalettes 時の見た目の移動速度（水平）。
        // 割り込み捕捉時にフェード元の速度として引き継ぐ。
        Core::Vec3 prevRootVisualVelocity{};
        Core::Vec3 pendingRootDelta{};   // エンティティへ未適用の水平移動
        // フットロックの地面スクロール速度計算用（ルート変位の前回値と増分）。
        Core::Vec3 prevLockRootOffset{};
        Core::Vec3 prevLockRootDelta{};
        bool lockRootOffsetValid = false;
    };
    mutable std::map<std::uint32_t, State> m_states;
    PreviewInfo m_preview;
    // プレビュー開始前の再生状態（停止時の復元用）。
    struct PreviewSnapshot {
        bool playing = false;
        bool clipFinished = false;
        std::string clipName;
        float clipTime = 0.0f;
        float fadeElapsed = 1e9f;
    };
    PreviewSnapshot m_previewSnapshot;
    // プレビューの時刻を進める（Update のチャンク処理から呼ぶ）。
    void AdvancePreview(float dt);
    // ルート変位の基準を取り直す（プレビューの開始・シーク・巻き戻し時）。
    void ResetPreviewRootBaseline(State& state);
    // IKの実行時状態を捨てる（プレビューのポーズ不連続時）。
    static void ResetIkRuntime(State& state);
    bool m_applyRootMotionToEntities = false;
    std::wstring m_assetBaseDirectory;
    mutable std::map<std::string, MotionData> m_motionCache;
    mutable std::set<std::string> m_failedMotions;

    // resetParameters が false の場合は現在のパラメータ値を保持し、
    // 未設定のものだけ既定値で補う（現在ステート消失時の復旧用）。
    void InitializeStateMachine(State& state, const AnimatorComponent& animator,
                                bool resetParameters);
    void EnterState(State& state, const AnimatorComponent& animator,
                    const std::string& stateName, float fadeDuration);
    // クロスフェード中の現在のブレンドポーズを捕捉する（割り込み遷移用）。
    // ルートモーション情報もブレンドして State の fadeFromRoot* へ保持する。
    bool CaptureBlendedPose(State& state, const AnimatorComponent& animator,
                            const ModelSkeleton& skeleton,
                            std::vector<BonePose>& outPose);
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

    // IK: アニメーション確定後のポーズへ足IK→視線IK→汎用チェーンの順に適用する。
    // 骨盤調整で頭の位置が変わるため、視線IKは足IKの後に行う。
    void ApplyIk(State& state, const AnimatorComponent& animator, const Entity& entity,
                 const ModelSkeleton& skeleton, const Core::Mat4& entityWorld,
                 const Scene* scene, std::vector<BonePose>& pose) const;
    // IK用キャッシュ（正面方向・主要ボーン・脚チェーン）を構築する。
    void BuildIkCache(State& state, const ModelSkeleton& skeleton) const;

    // ルートモーション: アニメーション確定後のポーズへルート変位の処理を適用する。
    // モードに応じてボーン側から水平変位を差し引き、ApplyToEntity では
    // エンティティ移動量を pendingRootDelta へ積む（適用は Update）。
    // forceInPlace が true の場合は設定によらずその場再生にする（プレビュー用）。
    void ApplyRootMotion(State& state, const AnimatorComponent& animator,
                         const ModelSkeleton& skeleton, const std::string& motionPath,
                         const std::string& clipName, bool playing, bool fading,
                         std::vector<BonePose>& pose, bool forceInPlace = false) const;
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
