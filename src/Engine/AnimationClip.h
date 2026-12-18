#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../Core/Math.h"
#include "ModelLoader.h"

namespace MuDX::Engine {

// モーション側の骨格（リターゲットの基準になるレスト姿勢を含む）。
struct MotionSkeleton {
    struct Bone {
        std::string name;
        int parent = -1;          // 親ボーンのインデックス（-1はルート）
        Core::Mat4 restLocal;     // レスト時のローカル行列
        Core::Mat4 restWorld;     // レスト時のワールド行列
    };
    std::vector<Bone> bones;

    int FindBone(const std::string& name) const {
        for (std::size_t i = 0; i < bones.size(); ++i) {
            if (bones[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
};

// ボーン1本分のキーフレーム列（ワールド行列を一定レートでサンプリング済み）。
struct AnimationBoneTrack {
    int bone = -1; // MotionSkeleton::bones のインデックス
    std::vector<Core::Mat4> worldMatrices;
};

// アニメーションクリップ1件。
struct AnimationClipData {
    std::string name;
    float duration = 0.0f;    // 長さ（秒）
    float sampleRate = 30.0f; // サンプリングレート（fps）
    std::vector<AnimationBoneTrack> tracks;

    // 時刻のワールド行列を補間して返す（範囲外は端でクランプ）。
    Core::Mat4 SampleWorld(const AnimationBoneTrack& track, float time) const;
};

// モーションFBXから読み込んだ骨格とクリップ一式。
struct MotionData {
    MotionSkeleton skeleton;
    std::vector<AnimationClipData> clips;

    const AnimationClipData* FindClip(const std::string& name) const {
        for (const AnimationClipData& clip : clips) {
            if (clip.name == name) {
                return &clip;
            }
        }
        return clips.empty() ? nullptr : &clips[0];
    }
};

// モーションFBXを読み込む（ufbx使用、モデル読み込みと同じ左手系Y-up・メートル変換）。
// 全アニメーションスタックを30fpsでサンプリングしてクリップ化する。
// アニメーションが無い場合は false。
bool LoadMotionFbx(const std::wstring& path, MotionData& out);

// クリップのサンプリングフレーム数を求める。壊れたFBXの異常な時間範囲で
// int変換の未定義動作や巨大確保にならないよう、非有限・非正の長さは0、
// 行列の総数（ボーン数×フレーム数）が上限を超える場合は0を返す
// （0は「このクリップは読み込まない」を意味する）。
inline int ComputeClipFrameCount(double durationSeconds, double sampleRate,
                                 std::size_t boneCount) {
    if (!std::isfinite(durationSeconds) || !std::isfinite(sampleRate) ||
        durationSeconds <= 0.0 || sampleRate <= 0.0 || boneCount == 0) {
        return 0;
    }
    constexpr double kMaxMatrices = 4000000.0; // 行列400万件（約256MB）まで
    const double frames = std::ceil(durationSeconds * sampleRate) + 1.0;
    if (!std::isfinite(frames) || frames * static_cast<double>(boneCount) > kMaxMatrices) {
        return 0;
    }
    const int frameCount = static_cast<int>(frames);
    return frameCount < 2 ? 2 : frameCount;
}

// モデル側ボーンへの対応付け1件。
// 複数のモーションボーンが1つのモデルボーンへ対応する場合（Spine1+Spine2→Chestなど）は
// motionBones に親→子の順で並び、最も深いボーンのワールドデルタを使う。
struct RetargetEntry {
    int modelBone = -1;
    std::vector<int> motionBones;
    bool isRoot = false; // 腰（Hips）: 平行移動も転送する
};

// モデル骨格とモーション骨格の対応付け結果。
struct RetargetMap {
    std::vector<RetargetEntry> entries; // モデルボーン順
    float rootHeightRatio = 1.0f;       // 腰の高さ比（モデル÷モーション）
    int mappedCount = 0;                // 対応付けできたモデルボーン数

    const RetargetEntry* Find(int modelBone) const {
        for (const RetargetEntry& entry : entries) {
            if (entry.modelBone == modelBone) {
                return &entry;
            }
        }
        return nullptr;
    }
};

// ボーン名の正規化＋別名表でモデル骨格とモーション骨格を対応付ける。
RetargetMap BuildRetargetMap(const ModelSkeleton& model, const MotionSkeleton& motion);

// モデルボーン1本分のポーズ（ローカル行列）。
struct BonePose {
    Core::Mat4 local;
};

// クリップの時刻におけるモデル側ポーズをリターゲットして求める。
// outPoses はモデルボーン数ぶん確保され、対応付けの無いボーンはレスト姿勢になる。
// リターゲットはワールド空間の回転デルタ転送で行う（軸変換の影響を受けない）。
void EvaluateRetargetedPose(const ModelSkeleton& model, const MotionData& motion,
                            const RetargetMap& map, const AnimationClipData& clip, float time,
                            std::vector<BonePose>& outPoses);

// レスト姿勢のポーズを求める（クリップ停止時の戻り先）。
void EvaluateRestPose(const ModelSkeleton& model, std::vector<BonePose>& outPoses);

// クリップ時刻におけるルート（腰）ボーンのモデル空間位置を求める。
// EvaluateRetargetedPose のルート処理と同じ計算で、ルートモーション制御に使う。
// ルートの対応付けが無い場合は false（outModelBone は -1）。
bool EvaluateRootPosition(const ModelSkeleton& model, const MotionData& motion,
                          const RetargetMap& map, const AnimationClipData& clip, float time,
                          Core::Vec3& outPosition, int& outModelBone);

// 2つのポーズを補間する（クロスフェード用）。weight は b の割合（0〜1）。
void BlendPoses(const std::vector<BonePose>& a, const std::vector<BonePose>& b, float weight,
                std::vector<BonePose>& out);

} // namespace MuDX::Engine
