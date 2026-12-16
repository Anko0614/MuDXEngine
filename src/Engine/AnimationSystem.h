#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../Core/Math.h"
#include "ModelLoader.h"
#include "Scene.h"

namespace MuDX::Engine {

// ボーンアニメーションの実行時状態（エンティティごとの時刻とブレンドシェイプウェイト）。
// ボーンパレットの計算は骨格データ（ModelSkeleton）から行うため、
// このクラス自体は骨格を持たず、時刻とウェイトの管理だけを行う。
class AnimationSystem {
public:
    // シーン開始時に呼ぶ（時刻とスクリプト設定ウェイトをリセットする）。
    void StartScene(const Scene& scene);
    // 全状態を消す（シーン切り替え・Play停止時）。
    void Reset();
    // AnimatorComponent を持つエンティティの時刻を進める。
    void Update(const Scene& scene, float deltaTime);

    float GetTime(std::uint32_t entityId) const;
    float GetBlinkWeight(std::uint32_t entityId) const;
    // C#スクリプトからのブレンドシェイプ設定（描画時に骨格へ対応付けられる）。
    void SetBlendShape(std::uint32_t entityId, const std::string& name, float weight);
    // 設定済みウェイトを返す（未設定は0。eye_close は瞬きの値も反映する）。
    float GetBlendShape(std::uint32_t entityId, const std::string& name) const;
    const std::map<std::string, float>* GetBlendWeights(std::uint32_t entityId) const;

private:
    struct State {
        float time = 0.0f;
        float blinkWeight = 0.0f;
        std::map<std::string, float> weights;
    };
    std::map<std::uint32_t, State> m_states;
};

// 瞬きウェイト（0〜1）を時刻から求める。数秒周期で短く1へ達する。
float ComputeBlinkWeight(float time);

// 骨格と時刻からボーンパレット（inverseBind × ボーンワールド）と
// 法線用パレット（その逆転置）を計算する。idleEnabled が false の場合は
// バインドポーズのパレットになる。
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
