#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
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
    // マテリアルの上書き（-1: モデル側の値を使う。0〜1で上書き）。
    float materialRoughness = -1.0f;
    float materialMetallic = -1.0f;
    // 発光（emissive）。ライティング結果へ加算され、影の中でも光る。
    // モデル側（FBX）の発光とは別に加算される。強さ0で発光なし。
    Core::Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f}; // 発光色（表示用sRGB）
    float emissiveIntensity = 0.0f; // 発光の強さ倍率（0〜16。HDRでは1を超えてブルームで光る）
    std::string emissiveTexturePath; // 発光テクスチャの相対パス（空なら色のみ）
    // PBRテクスチャの上書き（空ならモデル側のテクスチャを使う）。
    // チャンネル規約: AOはR成分、粗さはG成分、金属度はB成分。
    // いずれもリニアで読み込む。
    std::string normalTexturePath;           // 法線マップの上書き
    float materialNormalScale = -1.0f;       // 法線マップの強さの上書き（-1: モデル側）
    std::string roughnessTexturePath;        // 粗さテクスチャの上書き（G成分）
    std::string metallicTexturePath;         // 金属度テクスチャの上書き（B成分）
    float materialAmbientOcclusion = -1.0f;  // AOの強さの上書き（-1: モデル側/既定1）
    std::string ambientOcclusionTexturePath; // AOテクスチャの上書き（R成分）
    // 共有マテリアルアセット（.material.json）の相対パス。
    // 空でない場合はマテリアルアセットの値で描画し、上記のインライン値は
    // 使わない（解除するとインライン値へ戻る）。テクスチャ未設定の
    // スロットはモデル側のテクスチャへフォールバックする。
    std::string materialPath;
    // LOD（距離で形状を軽くする）。lodBias は切り替え距離の倍率
    // （大きいほど遠くまで細かい形状で描く）。forcedLod は使う段の固定
    // （-1: 自動、0〜2: 固定。見た目の確認用）。
    float lodBias = 1.0f;
    int forcedLod = -1;
};

// ライトの種類。方向性ライトは全体を照らし、ポイント／スポットは
// 位置と範囲を持つ局所ライトとして Forward+ のクラスタで評価される。
enum class LightType {
    Directional, // 方向性ライト（向きはエンティティの前方）
    Point,       // ポイントライト（全方向へ放射）
    Spot,        // スポットライト（前方へ円錐状に放射）
};

struct LightComponent {
    LightType type = LightType::Directional;
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 10.0f; // ポイント／スポットの届く距離（ワールド単位）
    float spotInnerAngle = 25.0f; // スポットの内側の半角（度。この内側は最大の明るさ）
    float spotOuterAngle = 40.0f; // スポットの外側の半角（度。この外側は光らない）
    bool castShadow = true;      // このライトでシャドウマップを描くか
    float shadowStrength = 1.0f; // 影の濃さ（0: 影なし、1: 完全に暗くする）
    float shadowDistance = 40.0f; // 影を描く範囲の半径（方向性ライト用。カメラ中心、ワールド単位）
    int shadowMapSize = 2048;     // シャドウマップ解像度（1024 / 2048 / 4096）
    float ambientStrength = 1.0f; // 半球環境光の強さ（0で環境光なし）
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

enum class TextAlignment {
    Left = 0,
    Center = 1,
    Right = 2,
};

// テキスト描画。エンティティのXY平面に文字列を描く（スプライトと同じ扱い）。
// 1行目の上端がエンティティ原点で、下方向へ行が積まれる。
struct TextRendererComponent {
    std::string text = "Text";  // 表示文字列（UTF-8、改行可）
    std::string fontPath;       // フォントファイルの相対パス（空ならOS標準フォント）
    float size = 0.5f;          // 文字の大きさ（ワールド単位）
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
    TextAlignment alignment = TextAlignment::Left;
    int sortingOrder = 0; // 小さいほど先（奥）に描く
};

// ゲーム実行中（Play / Player）にエンティティを回し続けるコンポーネント。
struct RotatorComponent {
    Core::Vec3 degreesPerSecond{0.0f, 90.0f, 0.0f};
};

enum class ColliderShape {
    Box,    // 軸平行ボックス（回転は考慮しない簡易判定）
    Sphere, // 球
};

// 当たり判定の形。Rigidbodyと組み合わせると物理で動く。
// RigidbodyなしのColliderは静的（壁・床）として扱う。
struct ColliderComponent {
    ColliderShape shape = ColliderShape::Box;
    Core::Vec3 size{1.0f, 1.0f, 1.0f}; // Boxの大きさ（ワールド単位、scaleで拡縮）
    float radius = 0.5f;               // Sphereの半径
    Core::Vec3 offset{};               // エンティティ原点からのずれ（ローカル）
    bool isTrigger = false;            // すり抜けて接触だけ検出する
};

// 簡易物理。重力と速度で動き、Collider同士の衝突で押し戻される。
struct RigidbodyComponent {
    Core::Vec3 velocity{}; // 初期速度（実行中に変化する）
    bool useGravity = true;
    float bounciness = 0.0f; // 反発係数（0:跳ねない、1:完全反発）
};

enum class ParticleBlendMode {
    Alpha = 0,    // 通常の半透明
    Additive = 1, // 加算合成（光るエフェクト向け）
};

// パーティクル放出。カメラに向いた四角形（ビルボード）で描く。
struct ParticleEmitterComponent {
    std::string texturePath; // 空なら柔らかい円の既定テクスチャ
    int maxParticles = 500;
    float emissionRate = 20.0f; // 1秒あたりの放出数（loop時）
    int burstCount = 0;         // 開始時・Emit時に一度に出す数
    float lifetimeMin = 0.5f;
    float lifetimeMax = 1.5f;
    float speedMin = 1.0f;
    float speedMax = 3.0f;
    Core::Vec3 direction{0.0f, 1.0f, 0.0f}; // 放出方向（ローカル）
    float spreadAngle = 30.0f;              // 方向のばらつき（度）
    Core::Vec3 gravity{0.0f, -2.0f, 0.0f};  // 加速度（ワールド）
    float startSize = 0.3f;
    float endSize = 0.0f;
    Core::Color startColor{1.0f, 0.85f, 0.3f, 1.0f};
    Core::Color endColor{1.0f, 0.4f, 0.1f, 0.0f};
    float rotationSpeed = 0.0f; // 度/秒（ランダムな向きで回る）
    bool loop = true;           // 継続放出するか
    bool playOnStart = true;    // シーン開始時に放出を始めるか
    bool worldSpace = true;     // 放出後の粒子がエミッタの移動に追従しないか
    ParticleBlendMode blendMode = ParticleBlendMode::Additive;
    int sortingOrder = 10;
};

// 音声再生。playOnStart が true ならシーン開始時に自動再生する。
struct AudioSourceComponent {
    std::string clipPath; // 音声ファイルの相対パス（WAV/MP3/OGG）
    float volume = 1.0f;
    float pitch = 1.0f; // 再生速度（音程も変わる）
    bool loop = false;
    bool playOnStart = true;
};

// アニメーションステートマシンのパラメータ型。
enum class AnimatorParameterType {
    Float = 0,
    Bool = 1,
    Trigger = 2, // 一度だけ効くフラグ（遷移成立時に消費される）
};

// ステートマシンのパラメータ定義（現在値は実行時に AnimationSystem が保持する）。
struct AnimatorParameter {
    std::string name;
    AnimatorParameterType type = AnimatorParameterType::Float;
    float defaultFloat = 0.0f; // Float型の既定値
    bool defaultBool = false;  // Bool型の既定値
};

// ルートモーション（腰ボーンの平行移動）の扱い。
enum class RootMotionMode {
    BoneRoot = 0,      // 従来動作: ルート移動をボーンにそのまま適用する
    InPlace = 1,       // その場再生: 水平移動をクリップ開始位置に固定する
    ApplyToEntity = 2, // ルートモーション: 水平移動をエンティティへ適用する
};

// ステートマシンのステート1件（クリップ再生の単位）。
struct AnimationState {
    std::string name;
    std::string motionPath; // モーションFBXの相対パス（空ならAnimatorComponentの値）
    std::string clipName;   // 再生するクリップ名（空なら先頭クリップ）
    float speed = 1.0f;     // 再生速度倍率（AnimatorComponentの速度に掛かる）
    bool loop = true;       // クリップをループ再生するか
    int rootMotionMode = -1; // ルートモーションの上書き（-1はAnimatorComponentの設定に従う）
};

// 遷移条件の種類。
enum class TransitionConditionKind {
    FloatGreater = 0, // Floatパラメータが閾値より大きい
    FloatLess = 1,    // Floatパラメータが閾値より小さい
    BoolTrue = 2,     // Boolパラメータが真
    BoolFalse = 3,    // Boolパラメータが偽
    Trigger = 4,      // Triggerパラメータが立っている
};

// 遷移条件1件（遷移の条件リストは全て成立したときに遷移する）。
struct TransitionCondition {
    std::string parameter; // 対象パラメータ名
    TransitionConditionKind kind = TransitionConditionKind::Trigger;
    float threshold = 0.0f; // FloatGreater/FloatLess の閾値
};

// ステート間遷移1件。fromState が "*" なら全ステートから（Any State）。
struct AnimationTransition {
    std::string fromState;
    std::string toState;
    std::vector<TransitionCondition> conditions;
    bool hasExitTime = false; // クリップの終了時刻到達も条件にするか
    float exitTime = 1.0f;    // 終了時刻（0〜1の正規化時刻）
    float transitionDuration = 0.2f; // クロスフェード時間（秒）
    bool canInterrupt = false; // クロスフェード中でもこの遷移を評価するか（割り込み）
};

// スプリングボーンのチェーン1件。rootBoneName のボーンを根として、
// その子孫ボーン全体を粒子列として物理シミュレーションする（髪・スカート等の揺れ）。
struct SpringBoneChain {
    std::string rootBoneName; // チェーンの根ボーン名
    float stiffness = 0.4f;   // 剛性（0〜1。アニメーション位置へ引き戻す強さ）
    float damping = 0.25f;    // 減衰（0〜1。大きいほど揺れが早く収まる）
    float gravityScale = 1.0f; // 重力倍率（1で通常の重力）
    float radius = 0.02f;     // 粒子の衝突半径（ワールド単位）
    bool enabled = true;
};

// スプリングボーン用の球コライダ1件。ボーンに付着し、粒子がめり込まないよう押し出す。
struct SpringBoneCollider {
    std::string boneName;   // 付着するボーン名
    Core::Vec3 offset{};    // ボーン原点からのずれ（ボーンローカル）
    float radius = 0.1f;    // 球の半径（ワールド単位）
};

// 汎用2ボーンIKチェーン1件。root→mid→end の3ボーンで、
// endボーンが対象エンティティの位置へ届くよう root と mid を回す（腕で物を持つ等）。
struct IkChain {
    std::string rootBoneName; // 根ボーン名（例: UpperArm.L）
    std::string midBoneName;  // 中間ボーン名（例: LowerArm.L）
    std::string endBoneName;  // 先端ボーン名（例: Hand.L）
    std::string targetName;   // 対象エンティティ名（空なら無効）
    float weight = 1.0f;      // IKの効き具合（0〜1）
    bool enabled = true;
};

// ボーンアニメーション。スキン付きFBXモデルに対して手続き的アイドル
// （呼吸・頭の揺れ・瞬き）を再生する。ブレンドシェイプはC#からも操作できる。
// states が空でない場合はステートマシンで再生し、空の場合は従来の
// 単一クリップ再生（motionPath/clipName）になる。
struct AnimatorComponent {
    bool idleEnabled = true;  // 呼吸・頭の揺れを再生するか
    float speed = 1.0f;       // 再生速度
    bool blinkEnabled = true; // eye_close による瞬きを行うか
    std::string motionPath;   // モーションFBXの相対パス（空ならクリップ無し）
    std::string clipName;     // 再生するクリップ名（空なら先頭クリップ）
    bool loop = true;         // クリップをループ再生するか
    bool playing = true;      // シーン開始時にクリップを再生するか
    bool idleWithClip = false; // クリップ再生中も呼吸・揺れを加算するか（瞬きは常時）
    // ステートマシン（states が空なら無効）。
    std::string defaultState; // 開始ステート名（空なら先頭ステート）
    std::vector<AnimatorParameter> parameters;
    std::vector<AnimationState> states;
    std::vector<AnimationTransition> transitions;
    // スプリングボーン（髪・スカート等の揺れ物理）。springChains が空なら無効。
    bool springEnabled = true; // スプリング全体の有効/無効
    std::vector<SpringBoneChain> springChains;
    std::vector<SpringBoneCollider> springColliders;
    // IK（視線追従・足の接地・汎用2ボーンIK）。
    bool lookAtEnabled = false;     // 視線IKの有効/無効
    std::string lookAtTargetName;   // 視線の対象エンティティ名（空なら無効）
    float lookAtWeight = 1.0f;      // 視線IK全体の効き具合（0〜1）
    float lookAtChestWeight = 0.2f; // 胸への回転配分
    float lookAtNeckWeight = 0.3f;  // 首への回転配分
    float lookAtHeadWeight = 0.5f;  // 頭への回転配分
    float lookAtMaxAngle = 60.0f;   // 合計回転角の上限（度）
    float lookAtSmoothTime = 0.15f; // 視線追従の応答時間（秒、0で即時追従）
    bool footIkEnabled = false;     // 足IKの有効/無効
    float footRayLength = 1.0f;     // 地面探索レイの長さ（ワールド単位）
    float footHeightOffset = 0.0f;  // 足ボーンの地面からの高さ（0でバインド姿勢から自動）
    bool footPelvisAdjust = true;   // 両足に合わせて骨盤を下げるか
    float footPlantHeight = 0.15f;  // 接地判定の高さ閾値（地面からこれ以上浮くと遊脚）
    float footPlantSpeed = 0.5f;    // 接地判定の速度閾値（身体に対してこれより速く前進・上昇すると遊脚）
    std::vector<IkChain> ikChains;  // 汎用2ボーンIKチェーン
    // ルートモーション（腰の移動）の扱い。既定は従来動作。
    RootMotionMode rootMotionMode = RootMotionMode::BoneRoot;
    bool rootMotionKeepY = true; // その場再生時に上下動を残すか（falseで上下も固定）

    bool HasStateMachine() const { return !states.empty(); }
    // ステートの上書きを考慮した実効ルートモーション（state は nullptr 可）。
    RootMotionMode RootMotionModeFor(const AnimationState* state) const {
        if (state && state->rootMotionMode >= 0 && state->rootMotionMode <= 2) {
            return static_cast<RootMotionMode>(state->rootMotionMode);
        }
        return rootMotionMode;
    }
    bool HasSpringBones() const { return springEnabled && !springChains.empty(); }
    bool HasIk() const {
        return lookAtEnabled || footIkEnabled || !ikChains.empty();
    }
    // 名前でステートを探す（見つからなければ nullptr）。
    const AnimationState* FindState(const std::string& name) const {
        for (const AnimationState& state : states) {
            if (state.name == name) {
                return &state;
            }
        }
        return nullptr;
    }
    // 開始ステート（defaultState、無ければ先頭。ステートが無ければ nullptr）。
    const AnimationState* DefaultState() const {
        if (const AnimationState* state = FindState(defaultState)) {
            return state;
        }
        return states.empty() ? nullptr : &states[0];
    }
};

// 画面固定UIの種類。
enum class UiElementKind {
    Image = 0,  // 画像（テクスチャ表示）
    Text = 1,   // テキスト
    Button = 2, // ボタン（クリック判定＋状態で色が変わる背景＋ラベル）
};

// 画面固定UIのアンカー（画面上の基準点。要素側の同位置が基準点に合う）。
enum class UiAnchor {
    TopLeft = 0,
    TopCenter = 1,
    TopRight = 2,
    MiddleLeft = 3,
    Center = 4,
    MiddleRight = 5,
    BottomLeft = 6,
    BottomCenter = 7,
    BottomRight = 8,
};

// 画面固定UI（HUD・メニュー等）。3D/2Dシーン描画の後に画面空間で描かれる。
// 配置はアンカー方式: アンカー点（画面の四隅・中央等）から offset（デザイン
// ピクセル、+x右・+y下）だけずらした位置に、要素のアンカー側の点が合う。
// offset と size はデザイン解像度（Scene の uiReferenceWidth/Height）基準で、
// 実画面サイズへは「縦横の小さい方の倍率」でスケールする（画面端のアンカーは
// 画面サイズが変わっても端に留まる）。Transform は使わない。
struct UiElementComponent {
    UiElementKind kind = UiElementKind::Image;
    UiAnchor anchor = UiAnchor::TopLeft;
    Core::Vec2 offset{};                 // アンカー点からのずれ（デザインピクセル）
    Core::Vec2 size{100.0f, 40.0f};      // 要素の大きさ（デザインピクセル）
    int sortingOrder = 0;                // 小さいほど先（奥）に描く
    bool visible = true;                 // false なら描画も判定もしない
    // 画像・ボタン背景。
    std::string texturePath;             // テクスチャ画像の相対パス（空なら色のみ）
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};        // 画像の色／ボタンの通常色
    Core::Color hoverColor{0.85f, 0.9f, 1.0f, 1.0f};  // ボタンのホバー色
    Core::Color pressedColor{0.6f, 0.7f, 0.9f, 1.0f}; // ボタンの押下色
    bool interactable = true;            // ボタンがクリックを受け付けるか
    // テキスト・ボタンラベル。
    std::string text;                    // 表示文字列（UTF-8、改行可）
    std::string fontPath;                // フォントファイルの相対パス（空ならOS標準フォント）
    float fontSize = 24.0f;              // 文字の大きさ（デザインピクセル、行の高さ目安）
    Core::Color textColor{1.0f, 1.0f, 1.0f, 1.0f};
    TextAlignment alignment = TextAlignment::Left; // 要素矩形内での横方向の寄せ
};

// スカイボックス（空の背景）のシーン共通設定。カメラの回転にだけ追随する
// 無限遠の背景として描かれる（SceneRenderer::DrawSky）。色は表示用（sRGB）
// の値で、描画時にリニアへ変換される。
struct SkySettings {
    bool enabled = false;  // 無効時は従来のクリア色表示（旧シーンの既定）
    bool useTexture = false; // true: パノラマ画像、false: グラデーション
    std::string texturePath; // パノラマ画像（正距円筒図法）の相対パス
    Core::Color zenithColor{0.22f, 0.43f, 0.85f, 1.0f};  // 天頂（真上）の色
    Core::Color horizonColor{0.74f, 0.83f, 0.92f, 1.0f}; // 地平線の色
    Core::Color groundColor{0.36f, 0.33f, 0.30f, 1.0f};  // 地平線下（地面側）の色
    // グラデーションの寄り方。地平線から天頂への混ざり具合を
    // pow(視線の上向き成分, この値) で決める。小さいほど地平線付近で
    // 急に天頂色へ寄り、大きいほど天頂付近まで地平線色が残る。
    float gradientExponent = 0.6f;
    bool sunEnabled = true;       // 平行光源の向きに太陽を描くか
    float sunSizeDegrees = 1.5f;  // 太陽ディスクの半径（度）
    float sunIntensity = 1.0f;    // 太陽の明るさ倍率（ライトの強さにも比例する）
};

// ポストプロセス（HDR描画＋ブルーム＋トーンマッピング）のシーン共通設定。
// 有効時はシーンを浮動小数点ターゲットへ描き、明るい部分の光の滲み
// （ブルーム）とフィルミックな階調圧縮（ACESトーンマッピング）を
// 適用してから表示する。無効時は従来の描画経路のままになる。
// 旧形式（v19以前）のシーンは読み込み時に無効として扱い、従来の見た目を保つ。
struct PostProcessSettings {
    bool enabled = true;       // ポストプロセス全体の有効/無効
    float exposure = 1.0f;     // 露出（明るさ倍率。トーンマッピング前に掛ける）
    bool tonemapping = true;   // ACESトーンマッピング曲線の有効/無効
    bool bloomEnabled = true;  // ブルームの有効/無効
    float bloomThreshold = 1.0f; // ブルーム抽出の明るさしきい値（リニア輝度）
    float bloomIntensity = 0.6f; // ブルームの強さ（合成倍率）
};

// スカイボックスからの環境光（IBL: Image-Based Lighting）のシーン共通設定。
// 有効時は空（グラデーションまたはパノラマ画像）から環境マップを生成し、
// 空の色がモデルを照らして反射する。無効時・強さ0のときは従来の固定色の
// 半球環境光になる。旧形式（v20以前）のシーンは読み込み時に有効・強さ1.0
// として扱い、従来の半球環境光に近い明るさの既定にする。
struct IblSettings {
    bool enabled = true;   // IBLの有効/無効
    float intensity = 1.0f; // 環境光の強さ倍率（ライトの環境光強さにも比例する）
};

// 距離フォグの方式。Linear は開始距離から終了距離まで直線的に混ざり、
// Exponential は密度に応じて指数関数的に混ざる。
enum class FogMode {
    Linear = 0,
    Exponential = 1,
};

// 距離フォグのシーン共通設定。カメラからの視点深度に応じて、メッシュ・
// スプライト・パーティクルの色をフォグ色へ混ぜる。スカイ自体・画面固定UI・
// 選択輪郭・グリッドには掛からない。色は表示用（sRGB）の値で、描画時に
// リニアへ変換される。旧形式（v22以前）のシーンは読み込み時に無効として扱い、
// 従来の見た目を保つ。
struct FogSettings {
    bool enabled = false; // フォグの有効/無効（新規シーンの既定は無効）
    FogMode mode = FogMode::Linear;
    float startDistance = 10.0f; // 線形方式: フォグが掛かり始める距離
    float endDistance = 60.0f;   // 線形方式: フォグ色へ完全に混ざる距離
    float density = 0.02f;       // 指数方式: 密度（大きいほど近くから濃くなる）
    // true: スカイの地平色へ自動追随する（遠景が空へ自然に溶ける）。
    // パノラマ画像のスカイでは地平線付近の平均色を使う。
    bool followHorizonColor = true;
    Core::Color color{0.74f, 0.83f, 0.92f, 1.0f}; // フォグ色（地平色追随が無効時）
};

// C#スクリプト（Play時にコンパイルされ、Playerではコンパイル済みDLLが読み込まれる）。
struct ScriptComponent {
    std::string scriptPath; // .csファイルの相対パス（クラス名はファイル名と一致させる）
};

// 衝突・トリガー接触の発生（接触し始めたステップでのみ発生する）。
struct CollisionEvent {
    std::uint32_t entityA = 0;
    std::uint32_t entityB = 0;
    bool isTrigger = false;
};

// レイキャストの結果。point は交点、normal は交点の面法線（レイと逆向き）。
struct RaycastHit {
    Core::Vec3 point{};
    Core::Vec3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;    // レイ始点から交点までの距離
    std::uint32_t entityId = 0; // 当たったコライダの所有エンティティ
};

struct Entity {
    std::uint32_t id = 0;       // 0は無効
    std::string name;
    std::uint32_t parentId = 0; // 0はルート
    // プレハブインスタンスのルートのみ有効なリンク先（.prefab.json の相対パス）。
    // 空なら通常エンティティ。インスタンスは展開済みデータで保持され、
    // 実行時（Player）ではこのリンクを使わない。
    std::string prefabPath;
    TransformComponent transform;
    std::optional<MeshRendererComponent> meshRenderer;
    std::optional<SpriteRendererComponent> spriteRenderer;
    std::optional<TextRendererComponent> textRenderer;
    std::optional<LightComponent> light;
    std::optional<CameraComponent> camera;
    std::optional<RotatorComponent> rotator;
    std::optional<ColliderComponent> collider;
    std::optional<RigidbodyComponent> rigidbody;
    std::optional<ScriptComponent> script;
    std::optional<AudioSourceComponent> audioSource;
    std::optional<ParticleEmitterComponent> particleEmitter;
    std::optional<AnimatorComponent> animator;
    std::optional<UiElementComponent> uiElement;
};

class Scene {
public:
    std::string name = "Untitled";
    // 画面固定UIのデザイン解像度。UI要素の offset / size / fontSize は
    // この解像度基準のピクセルで、実画面へは縦横の小さい方の倍率で
    // スケールする（ScreenUi.h の ComputeUiScale）。
    float uiReferenceWidth = 1280.0f;
    float uiReferenceHeight = 720.0f;
    // スカイボックス（空の背景）の設定。既定は無効（従来のクリア色表示）。
    SkySettings sky;
    // ポストプロセス（ブルーム＋トーンマッピング）の設定。
    // 新規シーンの既定は有効。旧形式シーンの読み込み時は無効になる。
    PostProcessSettings postProcess;
    // スカイボックスからの環境光（IBL）の設定。
    // 新規シーン・旧形式シーンとも既定は有効（強さ1.0）。
    IblSettings ibl;
    // 距離フォグの設定。新規シーン・旧形式シーンとも既定は無効。
    FogSettings fog;

    Entity& CreateEntity(const std::string& name, std::uint32_t parentId = 0);
    // エンティティとその子孫を削除する。
    void DestroyEntity(std::uint32_t id);
    // エンティティを子孫ごと複製し、新しいルートのIDを返す（見つからなければ0）。
    std::uint32_t DuplicateEntity(std::uint32_t id);
    void Clear();

    Entity* FindEntity(std::uint32_t id);
    const Entity* FindEntity(std::uint32_t id) const;
    // エンティティ名を変更し、名前参照のIK対象（視線・汎用チェーン）を追随させる。
    // 改名先が別のエンティティと衝突する場合は連番で一意化する。
    void RenameEntity(std::uint32_t id, const std::string& newName);
    // 名前でエンティティを探す（最初に一致したもの。無ければ nullptr）。
    const Entity* FindEntityByName(const std::string& name) const;
    std::vector<Entity>& GetEntities() { return m_entities; }
    const std::vector<Entity>& GetEntities() const { return m_entities; }

    // 親子を辿ってワールド行列を合成する。
    Core::Mat4 GetWorldMatrix(const Entity& entity) const;
    Core::Vec3 GetWorldPosition(const Entity& entity) const;
    // ワールド座標で位置を設定する（親がいる場合はローカルへ変換する）。
    void SetWorldPosition(Entity& entity, Core::Vec3 worldPosition);
    // ancestorId が id の祖先かどうか（循環する親子付けの防止に使う）。
    bool IsDescendantOf(std::uint32_t id, std::uint32_t ancestorId) const;
    // エンティティ群を newParentId の子として移動し、兄弟順も指定位置へ並び替える
    // （Hierarchyのドラッグ並び替え用）。insertBeforeId が0ならその親の子どもの
    // 末尾へ置く。insertBeforeId は newParentId の子でなければならない。
    // ids に祖先と子孫が混ざる場合は祖先だけを動かす（子孫は一緒に付いてくる）。
    // 親が変わる場合はワールド変換を保つようローカル変換を再計算する
    // （せん断を含む場合は位置と回転を優先し、拡縮は近似になる）。
    // 循環する移動や無効な指定では失敗し、シーンを変更しない。
    // プレハブ境界を越える移動（インスタンス内部の抜き取り・ネストした
    // ルートの抜き取り・外部の内部への子化）と、変換計算が非有限になる
    // 移動も失敗する。実際に変化があった場合のみ true を返す。
    bool ReparentEntities(const std::vector<std::uint32_t>& ids, std::uint32_t newParentId,
                          std::uint32_t insertBeforeId);

    // メインカメラとして指定されたエンティティ（複数あれば最小ID。なければ nullptr）。
    // 選択は一覧順ではなくID順で決まるため、並び替えで結果が変わらない。
    const Entity* FindMainCamera() const;
    // ライトエンティティ（複数あれば最小ID。なければ nullptr）。
    const Entity* FindLight() const;
    // 最初の方向性ライト（最小ID）を返す。全体光と太陽の向きに使う。
    const Entity* FindDirectionalLight() const;
    // 影を有効にした方向性ライトエンティティ（複数あれば最小ID。なければ nullptr）。
    // 方向性ライトの影は1灯だけ描くため、その選択に使う。
    const Entity* FindShadowLight() const;
    // メインカメラのビュー行列と投影行列を取得する。メインカメラがなければ false。
    // 投影はカメラの透視/平行設定と画面アスペクト比から作る。
    bool GetMainCameraProjection(float aspect, Core::Mat4& outView,
                                 Core::Mat4& outProjection) const;

    // レイとコライダ（Box AABB / Sphere）の交差判定。最も近い交点を返す。
    // triggerコライダと excludeEntityId（その子孫・祖先を含む）は除外する。
    // 始点が内部にあるコライダにはヒットしない。
    // direction は内部で正規化する（大きさは問わない。ゼロベクトルは無効）。
    // maxDistance の +inf は無制限。NaN・負値の maxDistance と、非有限の
    // origin / direction はヒットなしになる。当たらなければ false。
    bool Raycast(Core::Vec3 origin, Core::Vec3 direction, float maxDistance,
                 std::uint32_t excludeEntityId, RaycastHit& outHit) const;

    // ゲーム実行中の更新（Rotator、物理）。エディタの編集モードでは呼ばない。
    void Update(float deltaTime);
    // 直近のUpdateで発生した衝突イベント（スクリプトへの通知用）。
    const std::vector<CollisionEvent>& GetCollisionEvents() const { return m_collisionEvents; }

    // JSON形式で保存・読み込みする（形式バージョン23。旧バージョンも読める）。
    std::string Serialize() const;
    bool Deserialize(const std::string& jsonText);

    // ---- プレハブ ----
    // プレハブファイルの読み込み手段（相対パス→JSONテキスト）。エディタが
    // プロジェクトフォルダ基準のファイル読み込みを渡す。ネストしたプレハブの
    // 展開に使う。読み込めなければ false を返すこと。
    using PrefabLoader =
        std::function<bool(const std::string& prefabPath, std::string& outJsonText)>;

    // エンティティ（子孫ごと）をプレハブJSONへ変換する。見つからなければ空文字列。
    // ルートの親とプレハブリンクはファイル側では外す（プレハブ自身を指さないため）。
    std::string SerializePrefab(std::uint32_t rootId) const;
    // プレハブを配置する。ネストしたインスタンスは展開され、循環参照は
    // 検出して失敗する（0を返す）。配置したルートには prefabPath が付く。
    // prefabPath が空の場合は失敗する。存在しない parentId への配置は、
    // 読み込み時の挙動に合わせてルート配置（parentId 0）として扱う。
    // 失敗した場合はシーンを変更しない。
    std::uint32_t InstantiatePrefab(const std::string& prefabJsonText,
                                    const std::string& prefabPath, std::uint32_t parentId,
                                    const PrefabLoader& loader);
    // インスタンスの内容をプレハブの内容へ置き換える（Revert / Apply追随用）。
    // ルートの名前・親・Transformは保持する。失敗時は元のインスタンスを残して0を返す。
    std::uint32_t ReplacePrefabInstance(std::uint32_t instanceRootId,
                                        const std::string& prefabJsonText,
                                        const PrefabLoader& loader);
    // プレハブリンクを外して通常エンティティにする（ネストしたインスタンスの
    // リンクは残す）。リンクが無ければ false。
    bool UnpackPrefabInstance(std::uint32_t instanceRootId);
    // id 自身または祖先のうち、プレハブリンクを持つ最も近いエンティティ（無ければ0）。
    std::uint32_t FindPrefabInstanceRoot(std::uint32_t id) const;

    // エディタの初期表示用デモシーンを作る。
    void CreateDefaultScene();

private:
    // 0と使用中のIDを避けて新しいIDを発行する（ID空間の末尾では1へ戻る）。
    std::uint32_t AllocateId();

    // sourceEntities 内のサブツリーをこのシーンへ複製して追加する（複製・プレハブ配置で共用）。
    // IDは新規発行し、名前はこのシーン内で一意にし、サブツリー内を指すIK対象名を張り替える。
    // 新しいルートのIDを返す（見つからなければ0）。失敗時はシーンを変更しない。
    // 存在しない parentId はルート配置（0）として扱う。
    std::uint32_t AppendSubtreeCopy(const std::vector<Entity>& sourceEntities,
                                    std::uint32_t sourceRootId, std::uint32_t parentId);

    // 物理ステップ（重力・移動・衝突解決・イベント収集）。
    void StepPhysics(float deltaTime);
    // 物理の1サブステップ。高速移動時のすり抜けを防ぐため、StepPhysicsが分割して呼ぶ。
    // seenPairs にはステップ中に接触したペア（キー→トリガーかどうか）を集める。
    void StepPhysicsSubstep(
        float deltaTime,
        std::map<std::pair<std::uint32_t, std::uint32_t>, bool>& seenPairs);

    std::vector<Entity> m_entities;
    std::uint32_t m_nextId = 1;
    std::vector<CollisionEvent> m_collisionEvents;
    // 接触中のペア（接触開始イベントの重複防止用）。
    std::set<std::pair<std::uint32_t, std::uint32_t>> m_activePairs;
    // 前ステップ終了時のコライダ中心（スクリプト移動の検出用）。
    std::map<std::uint32_t, Core::Vec3> m_prevColliderCenters;
    // 今ステップで物理外移動が検出されたコライダ（キネマティック扱い）。
    std::set<std::uint32_t> m_stepMovedIds;
};

} // namespace MuDX::Engine
