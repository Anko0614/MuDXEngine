#include "AnimationSystem.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <utility>

#include "../Core/AssetPath.h"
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

// 親インデックスがFK計算に使えるか（範囲内かつ自分より前）。
// 読み込み側で保証される前提だが、壊れた骨格でも範囲外アクセスしないよう確認する。
bool HasUsableParent(const ModelSkeleton& skeleton, std::size_t boneIndex) {
    const int parent = skeleton.bones[boneIndex].parent;
    return parent >= 0 && static_cast<std::size_t>(parent) < boneIndex;
}

// ポーズ（ローカル行列列）からボーンワールド行列（モデル空間）を求める。
void ComputeBoneWorlds(const ModelSkeleton& skeleton, const std::vector<BonePose>& poses,
                       std::vector<Core::Mat4>& outWorlds) {
    const std::size_t boneCount = skeleton.bones.size();
    outWorlds.assign(boneCount, Core::Mat4Identity());
    for (std::size_t i = 0; i < boneCount; ++i) {
        const ModelBone& bone = skeleton.bones[i];
        const Core::Mat4 local = i < poses.size() ? poses[i].local : bone.bindLocal;
        outWorlds[i] = HasUsableParent(skeleton, i)
                           ? Core::Mat4Multiply(
                                 local, outWorlds[static_cast<std::size_t>(bone.parent)])
                           : local;
    }
}

// ボーンワールド行列からパレットを計算する。
void PalettesFromWorlds(const ModelSkeleton& skeleton,
                        const std::vector<Core::Mat4>& boneWorlds,
                        std::vector<Core::Mat4>& outPalettes,
                        std::vector<Core::Mat4>& outNormalPalettes) {
    const std::size_t boneCount = skeleton.bones.size();
    outPalettes.assign(boneCount, Core::Mat4Identity());
    outNormalPalettes.assign(boneCount, Core::Mat4Identity());
    for (std::size_t i = 0; i < boneCount; ++i) {
        const Core::Mat4 world = i < boneWorlds.size() ? boneWorlds[i] : Core::Mat4Identity();
        outPalettes[i] = Core::Mat4Multiply(skeleton.bones[i].inverseBind, world);
        outNormalPalettes[i] = Core::Mat4NormalMatrix(outPalettes[i]);
    }
}

// ポーズからパレットを計算する。
void PalettesFromPose(const ModelSkeleton& skeleton, const std::vector<BonePose>& poses,
                      std::vector<Core::Mat4>& outPalettes,
                      std::vector<Core::Mat4>& outNormalPalettes) {
    std::vector<Core::Mat4> boneWorlds;
    ComputeBoneWorlds(skeleton, poses, boneWorlds);
    PalettesFromWorlds(skeleton, boneWorlds, outPalettes, outNormalPalettes);
}

// ---- IK用ヘルパー ----

// 滑らかな階段関数（0〜1）。edge0 未満で0、edge1 以上で1。
float SmoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0) {
        return x >= edge1 ? 1.0f : 0.0f;
    }
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 指数平滑化の係数（フレームレート非依存）。smoothTime は応答時間（秒）で、
// 0以下なら即時（係数1）。dt が0のときは変化なし（係数0）。
float ExpSmoothingAlpha(float dt, float smoothTime) {
    if (smoothTime <= 0.0f) {
        return 1.0f;
    }
    if (dt <= 0.0f) {
        return 0.0f;
    }
    return 1.0f - std::exp(-dt / smoothTime);
}

// 2方向のなす角（ラジアン、0〜π）。長さ0の場合は0。
float AngleBetween(Core::Vec3 a, Core::Vec3 b) {
    const float la = a.Length();
    const float lb = b.Length();
    if (la <= 0.0f || lb <= 0.0f) {
        return 0.0f;
    }
    const float dot = std::clamp(Core::Vec3Dot(a, b) / (la * lb), -1.0f, 1.0f);
    return std::acos(dot);
}

// from から to へ最大 maxAngle だけ回すクォータニオンと、実際に回した角度を返す。
Core::Quat SwingToward(Core::Vec3 from, Core::Vec3 to, float maxAngle, float& outApplied) {
    const float angle = AngleBetween(from, to);
    outApplied = std::min(angle, std::max(maxAngle, 0.0f));
    if (angle <= 1e-6f || outApplied <= 0.0f) {
        outApplied = 0.0f;
        return Core::Quat{};
    }
    return Core::QuatSlerp(Core::Quat{}, QuatFromTo(from, to), outApplied / angle);
}

// 視線用の回転。forward を desired へ最大 maxAngle だけ向け、上方向を
// worldUp 基準に保つ（ロールを生じさせず、真後ろの対象へはヨーで回る）。
// forward / up は現在のボーンの正面と上方向（ワールド）。
Core::Quat LookAtSwing(Core::Vec3 forward, Core::Vec3 up, Core::Vec3 desired,
                       Core::Vec3 worldUp, float maxAngle, float& outApplied) {
    forward = forward.Normalized();
    desired = desired.Normalized();
    const float angle = AngleBetween(forward, desired);
    outApplied = std::min(angle, std::max(maxAngle, 0.0f));
    if (angle <= 1e-6f || outApplied <= 0.0f) {
        outApplied = 0.0f;
        return Core::Quat{};
    }
    // 目標方向を予算角度でクランプする（真後ろの場合はヨー軸で回す）。
    Core::Vec3 axis = Core::Vec3Cross(forward, desired);
    if (axis.Length() < 1e-5f) {
        axis = worldUp;
    }
    axis = axis.Normalized();
    const float half = outApplied * 0.5f;
    const float s = std::sin(half);
    const Core::Quat clampQuat{axis.x * s, axis.y * s, axis.z * s, std::cos(half)};
    const Core::Vec3 clampedDesired =
        Core::Mat4TransformDirection(Core::Mat4FromQuat(clampQuat), forward).Normalized();

    // 現在フレームと目標フレームの基底から回転を求める（上方向を保つ）。
    const auto makeFrame = [](Core::Vec3 fwd, Core::Vec3 upHint) {
        Core::Vec3 upAxis = upHint - fwd * Core::Vec3Dot(upHint, fwd);
        if (upAxis.Length() < 1e-5f) {
            upAxis = Core::Vec3Cross(fwd, {1.0f, 0.0f, 0.0f});
            if (upAxis.Length() < 1e-5f) {
                upAxis = Core::Vec3Cross(fwd, {0.0f, 0.0f, 1.0f});
            }
        }
        upAxis = upAxis.Normalized();
        const Core::Vec3 rightAxis = Core::Vec3Cross(upAxis, fwd);
        Core::Mat4 frame = Core::Mat4Identity();
        frame.m[0][0] = rightAxis.x;
        frame.m[0][1] = rightAxis.y;
        frame.m[0][2] = rightAxis.z;
        frame.m[1][0] = upAxis.x;
        frame.m[1][1] = upAxis.y;
        frame.m[1][2] = upAxis.z;
        frame.m[2][0] = fwd.x;
        frame.m[2][1] = fwd.y;
        frame.m[2][2] = fwd.z;
        return frame;
    };
    const Core::Mat4 currentFrame = makeFrame(forward, up);
    const Core::Mat4 targetFrame = makeFrame(clampedDesired, worldUp);
    const Core::Mat4 rotation =
        Core::Mat4Multiply(Core::Mat4Inverse(currentFrame), targetFrame);
    return Core::QuatFromMat4(rotation);
}

// ボーンのワールド回転を指定値へ差し替えてポーズへ書き戻す。
// ローカル平行移動は現在のポーズの値を保つ（スプリングボーンと同じ手法）。
// 書き戻し後は worlds を再計算する。
void SetBoneWorldRotation(const ModelSkeleton& skeleton, std::vector<BonePose>& pose,
                          std::vector<Core::Mat4>& worlds, int bone,
                          const Core::Mat4& desiredWorldRotation) {
    if (bone < 0 || bone >= static_cast<int>(pose.size()) ||
        bone >= static_cast<int>(worlds.size()) ||
        bone >= static_cast<int>(skeleton.bones.size())) {
        return;
    }
    Core::Mat4 desiredWorld = desiredWorldRotation;
    desiredWorld.m[3][0] = worlds[bone].m[3][0];
    desiredWorld.m[3][1] = worlds[bone].m[3][1];
    desiredWorld.m[3][2] = worlds[bone].m[3][2];
    const int parent = skeleton.bones[bone].parent;
    const bool parentUsable = parent >= 0 && parent < static_cast<int>(worlds.size());
    Core::Mat4 local = parentUsable
                           ? Core::Mat4Multiply(desiredWorld, Core::Mat4Inverse(worlds[parent]))
                           : desiredWorld;
    local.m[3][0] = pose[bone].local.m[3][0];
    local.m[3][1] = pose[bone].local.m[3][1];
    local.m[3][2] = pose[bone].local.m[3][2];
    pose[bone].local = local;
    ComputeBoneWorlds(skeleton, pose, worlds);
}

// ボーン原点まわりにモデル空間の swing 回転を適用する。
void ApplyModelSwing(const ModelSkeleton& skeleton, std::vector<BonePose>& pose,
                     std::vector<Core::Mat4>& worlds, int bone, Core::Quat swing) {
    const Core::Mat4 desired = Core::Mat4Multiply(Mat4RotationOf(worlds[bone]),
                                                  Core::Mat4FromQuat(swing));
    SetBoneWorldRotation(skeleton, pose, worlds, bone, desired);
}

// ボーン原点まわりにワールド空間の swing 回転を適用する。
// モデル空間へはエンティティ回転で共役変換してから適用する（鏡像を含む
// バインド行列でも行列の積として正しく扱える）。
void ApplyWorldSwing(const ModelSkeleton& skeleton, std::vector<BonePose>& pose,
                     std::vector<Core::Mat4>& worlds, int bone, Core::Quat swingWorld,
                     const Core::Mat4& entityWorld) {
    const Core::Mat4 entityRotation = Mat4RotationOf(entityWorld);
    const Core::Mat4 swingModel = Core::Mat4Multiply(
        Core::Mat4Multiply(entityRotation, Core::Mat4FromQuat(swingWorld)),
        Core::Mat4Inverse(entityRotation));
    const Core::Mat4 desired =
        Core::Mat4Multiply(Mat4RotationOf(worlds[bone]), swingModel);
    SetBoneWorldRotation(skeleton, pose, worlds, bone, desired);
}

// バインド姿勢でモデル空間の refDirection を向いていた方向が、
// 現在のポーズでモデル空間のどちらを向くかを求める。
// バインド行列が鏡像（行列式負）を含んでいても行列の積として正しく扱える。
Core::Vec3 BoneDirectionModel(const ModelSkeleton& skeleton,
                              const std::vector<Core::Mat4>& worlds, int bone,
                              Core::Vec3 refDirection) {
    const Core::Mat4 bindRotation = Mat4RotationOf(skeleton.bones[bone].bindWorld);
    const Core::Mat4 currentRotation = Mat4RotationOf(worlds[bone]);
    const Core::Vec3 local = Core::Mat4TransformDirection(
        Core::Mat4Inverse(bindRotation), refDirection);
    return Core::Mat4TransformDirection(currentRotation, local).Normalized();
}

// ancestor が bone の祖先かどうか。
bool IsBoneAncestor(const ModelSkeleton& skeleton, int bone, int ancestor) {
    const int boneCount = static_cast<int>(skeleton.bones.size());
    if (bone < 0 || bone >= boneCount) {
        return false;
    }
    int current = skeleton.bones[bone].parent;
    // 親子関係が循環していても止まるよう、辿る回数に上限を設ける。
    for (int steps = 0; steps <= boneCount && current >= 0 && current < boneCount; ++steps) {
        if (current == ancestor) {
            return true;
        }
        current = skeleton.bones[current].parent;
    }
    return false;
}

bool IsFiniteVec3(Core::Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// 解析的2ボーンIK。root→mid→end の end が target（モデル空間）へ届くよう
// root と mid を回す。poleDirection は mid（膝・肘）が膨らむ向き（モデル空間）。
// weight は回転のブレンド率（1で目標へ正確に届く）。
void SolveTwoBoneIk(const ModelSkeleton& skeleton, std::vector<BonePose>& pose,
                    std::vector<Core::Mat4>& worlds, int root, int mid, int end,
                    Core::Vec3 target, Core::Vec3 poleDirection, float weight) {
    // 非有限のウェイト・目標でパレットへNaNを伝播させない。
    const int worldCount = static_cast<int>(worlds.size());
    if (!std::isfinite(weight) || weight <= 0.0f || root < 0 || mid < 0 || end < 0 ||
        root >= worldCount || mid >= worldCount || end >= worldCount ||
        !IsFiniteVec3(target) || !IsFiniteVec3(poleDirection)) {
        return;
    }
    weight = std::clamp(weight, 0.0f, 1.0f);
    const Core::Vec3 a = Mat4TranslationOf(worlds[root]);
    const Core::Vec3 b = Mat4TranslationOf(worlds[mid]);
    const Core::Vec3 c = Mat4TranslationOf(worlds[end]);
    const float l1 = (b - a).Length();
    const float l2 = (c - b).Length();
    if (l1 <= 1e-6f || l2 <= 1e-6f || !std::isfinite(l1) || !std::isfinite(l2)) {
        return;
    }
    Core::Vec3 toTarget = target - a;
    const float distance = toTarget.Length();
    if (distance <= 1e-6f || !std::isfinite(distance)) {
        return;
    }
    const Core::Vec3 dirAT = toTarget * (1.0f / distance);
    // 届く範囲へ距離をクランプする（伸び切った位置で止まる）。
    // 伸び切った状態では sinA が0になり、まっすぐな脚はそのまま保たれる。
    const float reach = std::clamp(distance, std::abs(l1 - l2), l1 + l2);
    if (reach <= 1e-6f) {
        return;
    }
    const Core::Vec3 endTarget = a + dirAT * reach;
    // 余弦定理で root での角度を求める。
    const float cosA = std::clamp((l1 * l1 + reach * reach - l2 * l2) / (2.0f * l1 * reach),
                                  -1.0f, 1.0f);
    const float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
    // ポール方向の dirAT に垂直な成分で曲げ平面を決める。
    Core::Vec3 polePerp = poleDirection - dirAT * Core::Vec3Dot(poleDirection, dirAT);
    if (polePerp.Length() <= 1e-5f) {
        // ポールが退化した場合は現在の mid 位置から推定する。
        polePerp = (b - a) - dirAT * Core::Vec3Dot(b - a, dirAT);
        if (polePerp.Length() <= 1e-5f) {
            polePerp = Core::Vec3Cross(dirAT, {0.0f, 1.0f, 0.0f});
            if (polePerp.Length() <= 1e-5f) {
                polePerp = Core::Vec3Cross(dirAT, {1.0f, 0.0f, 0.0f});
            }
        }
    }
    polePerp = polePerp.Normalized();
    const Core::Vec3 midTarget = a + dirAT * (l1 * cosA) + polePerp * (l1 * sinA);

    // root: mid が midTarget の方向へ来るよう回す。
    const Core::Quat rootSwing = Core::QuatSlerp(Core::Quat{}, QuatFromTo(b - a, midTarget - a),
                                                 weight);
    ApplyModelSwing(skeleton, pose, worlds, root, rootSwing);
    // mid: end が endTarget の方向へ来るよう回す。
    const Core::Vec3 b2 = Mat4TranslationOf(worlds[mid]);
    const Core::Vec3 c2 = Mat4TranslationOf(worlds[end]);
    const Core::Quat midSwing =
        Core::QuatSlerp(Core::Quat{}, QuatFromTo(c2 - b2, endTarget - b2), weight);
    ApplyModelSwing(skeleton, pose, worlds, mid, midSwing);
}

// 骨格の指紋（ボーン名と親子関係のFNV-1aハッシュ）。IKキャッシュの
// 有効判定に使う（ポインタの再利用で古いボーン番号を使わないため）。
std::uint64_t SkeletonFingerprint(const ModelSkeleton& skeleton) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(skeleton.bones.size());
    for (const ModelBone& bone : skeleton.bones) {
        for (const char ch : bone.name) {
            mix(static_cast<unsigned char>(ch));
        }
        mix(static_cast<std::uint64_t>(bone.parent + 2));
    }
    return hash;
}

// IK対象エンティティを名前で解決する。自分自身は対象にしない
// （同名エンティティが複数あり、自分が先に一致する場合に
// 視線IKが黙って無効化されるのを防ぐ）。
const Entity* FindIkTarget(const Scene& scene, const std::string& name,
                           std::uint32_t selfId) {
    for (const Entity& entity : scene.GetEntities()) {
        if (entity.id != selfId && entity.name == name) {
            return &entity;
        }
    }
    return nullptr;
}

// ボーン名の正規化（小文字化＋区切り除去。左右判定用に区切りを残した版も返す）。
std::string NormalizeBoneName(const std::string& name, bool keepSeparators) {
    std::string result;
    for (const char ch : BoneBaseName(name)) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (!keepSeparators && (c == '_' || c == '.' || c == '-' || c == ' ')) {
            continue;
        }
        result += c;
    }
    return result;
}

// ボーンの左右（-1: 右、0: 不明、1: 左）。
int BoneSide(const std::string& name) {
    const std::string text = NormalizeBoneName(name, true);
    if (text.find("left") != std::string::npos || text.find(".l") != std::string::npos ||
        text.find("_l") != std::string::npos) {
        return 1;
    }
    if (text.find("right") != std::string::npos || text.find(".r") != std::string::npos ||
        text.find("_r") != std::string::npos) {
        return -1;
    }
    return 0;
}

} // namespace

std::wstring AnimationSystem::ResolveAssetPath(const std::string& relativePath) const {
    // 変換できないパスで例外を漏らさない（空文字は読み込み失敗として扱われる）。
    return Core::ResolveAssetPathUtf8(m_assetBaseDirectory, relativePath);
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
    // シーン開始（Play開始・シーン切り替え）でプレビューは終了する。
    m_preview = PreviewInfo{};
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
    state.fadeFromCaptured = false;
    state.fadeFromRootValid = false;
    state.stateMachineStarted = true;
    // ルートモーションの変位基準を取り直す（開始直後の跳ねを防ぐ）。
    state.rootOffsetValid = false;
    state.pendingRootDelta = {};
    state.rootWrapCount = 0;
    state.rootCreditFromClipStart = true; // クリップは先頭から始まる
}

bool AnimationSystem::CaptureBlendedPose(State& state, const AnimatorComponent& animator,
                                         const ModelSkeleton& skeleton,
                                         std::vector<BonePose>& outPose) {
    if (skeleton.bones.empty() || state.fadeDuration <= 0.0f) {
        return false;
    }
    const float weight =
        std::clamp(state.fadeElapsed / state.fadeDuration, 0.0f, 1.0f);

    // 遷移元ポーズ（捕捉済みならそれを、無ければ遷移元クリップから評価する）。
    std::vector<BonePose> fromPose;
    if (state.fadeFromCaptured && state.fadeSkeleton == &skeleton &&
        state.fadeFromPose.size() == skeleton.bones.size()) {
        fromPose = state.fadeFromPose;
    } else {
        const MotionData* fromMotion = GetMotion(state.fadeFromMotionPath);
        const AnimationClipData* fromClip =
            fromMotion ? fromMotion->FindClip(state.fadeFromClipName) : nullptr;
        if (state.fadeFromPlaying && fromMotion && fromClip) {
            const RetargetMap& fromMap =
                GetRetargetMap(state, state.fadeFromMotionPath, skeleton, *fromMotion);
            EvaluateRetargetedPose(skeleton, *fromMotion, fromMap, *fromClip,
                                   state.fadeFromClipTime, fromPose);
        } else {
            EvaluateRestPose(skeleton, fromPose);
        }
    }

    // 現在ステート（割り込まれる側）のポーズ。
    const AnimationState* currentDef = animator.FindState(state.currentStateName);
    const std::string currentMotionPath =
        currentDef && !currentDef->motionPath.empty() ? currentDef->motionPath
                                                      : animator.motionPath;
    const std::string currentClipName = currentDef ? currentDef->clipName : state.clipName;
    std::vector<BonePose> currentPose;
    const MotionData* currentMotion = GetMotion(currentMotionPath);
    const AnimationClipData* currentClip =
        currentMotion ? currentMotion->FindClip(currentClipName) : nullptr;
    if (state.playing && currentMotion && currentClip) {
        const RetargetMap& map =
            GetRetargetMap(state, currentMotionPath, skeleton, *currentMotion);
        EvaluateRetargetedPose(skeleton, *currentMotion, map, *currentClip,
                               state.clipTime, currentPose);
    } else {
        EvaluateRestPose(skeleton, currentPose);
    }
    if (fromPose.size() != skeleton.bones.size() ||
        currentPose.size() != skeleton.bones.size()) {
        return false;
    }
    BlendPoses(fromPose, currentPose, weight, outPose);

    // ルートモーション情報も同じ割合でブレンドして保持する。
    // どちらかの側でルートを評価できない場合は無効化し、
    // ApplyRootMotion のクリップ評価へフォールバックさせる。
    const auto subtractFor = [&animator](RootMotionMode mode, Core::Vec3 offset) {
        if (mode == RootMotionMode::BoneRoot) {
            return Core::Vec3{};
        }
        if (mode == RootMotionMode::ApplyToEntity || animator.rootMotionKeepY) {
            offset.y = 0.0f; // 上下動はボーン側に残す
        }
        return offset;
    };
    const auto evaluateRoot = [&](const std::string& motionPath,
                                  const std::string& clipName, float clipTime,
                                  Core::Vec3& outOffset, Core::Vec3& outReference,
                                  int& outBone) {
        const MotionData* motion = GetMotion(motionPath);
        const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
        if (!motion || !clip) {
            return false;
        }
        const RetargetMap& map = GetRetargetMap(state, motionPath, skeleton, *motion);
        Core::Vec3 positionNow;
        Core::Vec3 positionStart;
        int bone = -1;
        if (!EvaluateRootPosition(skeleton, *motion, map, *clip, clipTime, positionNow,
                                  bone) ||
            !EvaluateRootPosition(skeleton, *motion, map, *clip, 0.0f, positionStart,
                                  bone)) {
            return false;
        }
        outBone = bone;
        outReference = positionStart;
        outOffset = positionNow - positionStart;
        return true;
    };

    Core::Vec3 offsetFrom{};
    Core::Vec3 referenceFrom{};
    Core::Vec3 subtractFrom{};
    Core::Vec3 appliedFrom{};
    bool fromEvaluated = false;
    int rootBone = -1;
    if (state.fadeFromCaptured && state.fadeFromRootValid) {
        offsetFrom = state.fadeFromRootOffset;
        referenceFrom = state.fadeFromRootReference;
        subtractFrom = state.fadeFromSubtract;
        appliedFrom = state.fadeFromAppliedOffset;
        fromEvaluated = true;
    } else if (state.fadeFromPlaying) {
        fromEvaluated = evaluateRoot(state.fadeFromMotionPath, state.fadeFromClipName,
                                     state.fadeFromClipTime, offsetFrom, referenceFrom,
                                     rootBone);
        if (fromEvaluated) {
            subtractFrom = subtractFor(state.fadeFromRootMotionMode, offsetFrom);
            appliedFrom = state.fadeFromRootMotionMode == RootMotionMode::ApplyToEntity
                              ? offsetFrom
                              : Core::Vec3{};
        }
    }

    const RootMotionMode currentMode =
        state.rootMotionModeOverride >= 0
            ? static_cast<RootMotionMode>(state.rootMotionModeOverride)
            : animator.RootMotionModeFor(currentDef);
    Core::Vec3 offsetCurrent{};
    Core::Vec3 referenceCurrent{};
    bool currentEvaluated = false;
    if (state.playing) {
        currentEvaluated = evaluateRoot(currentMotionPath, currentClipName,
                                        state.clipTime, offsetCurrent, referenceCurrent,
                                        rootBone);
    }
    if (rootBone >= 0 && rootBone < static_cast<int>(skeleton.bones.size())) {
        // クリップが無い側（レスト）の基準はバインド位置、変位はゼロとする
        // （ApplyRootMotion と同じ扱い）。
        const Core::Vec3 bindRootPosition =
            Mat4TranslationOf(skeleton.bones[rootBone].bindWorld);
        if (!fromEvaluated) {
            referenceFrom = bindRootPosition;
        }
        if (!currentEvaluated) {
            referenceCurrent = bindRootPosition;
        }
        // 捕捉ポーズへ実際に適用されていた差し引き量を再現する。
        // ApplyRootMotion はボーン側の担い分（ルート変位−差し引き）を
        // smoothstep で移すため、捕捉時点の担い分を求め、
        // 差し引き量 = ブレンド変位 − 担い分 として保持する。
        // これにより割り込み直後のルート位置が捕捉時の見た目と一致する。
        const Core::Vec3 referenceBlended =
            referenceFrom + (referenceCurrent - referenceFrom) * weight;
        const auto smoothstep = [](float t) {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
        };
        const Core::Vec3 subtractToCurrent = subtractFor(currentMode, offsetCurrent);
        const Core::Vec3 carriedFromC{offsetFrom.x - subtractFrom.x, 0.0f,
                                      offsetFrom.z - subtractFrom.z};
        const Core::Vec3 carriedToC{offsetCurrent.x - subtractToCurrent.x, 0.0f,
                                    offsetCurrent.z - subtractToCurrent.z};
        Core::Vec3 carriedCapture =
            carriedFromC + (carriedToC - carriedFromC) * smoothstep(weight);
        if (state.carriedBlendActive) {
            // モード切替ブレンド中の担い分も再現する（ApplyRootMotion と同じ式）。
            constexpr float kCarriedBlendDuration = 0.4f;
            const float blendWeight = smoothstep(
                (state.carriedBlendElapsed + state.lastDeltaTime) /
                kCarriedBlendDuration);
            carriedCapture = carriedCapture -
                             (state.carriedBlendDesiredFrom - state.carriedBlendFrom) *
                                 (1.0f - blendWeight);
        }
        state.fadeFromRootOffset = offsetFrom + (offsetCurrent - offsetFrom) * weight;
        state.fadeFromRootReference = referenceBlended;
        state.fadeFromSubtract = {
            state.fadeFromRootOffset.x - carriedCapture.x,
            subtractFrom.y + (subtractToCurrent.y - subtractFrom.y) * weight,
            state.fadeFromRootOffset.z - carriedCapture.z};
        state.fadeFromAppliedOffset =
            appliedFrom + (offsetCurrent - appliedFrom) * weight;
        // 捕捉直前の見た目の速度を引き継ぐ（割り込み後のフェードで
        // 見た目の移動速度が跳ばないようにするため）。
        state.fadeFromVisualVelocity = state.prevRootVisualVelocity;
        state.fadeFromRootValid = true;
    } else {
        state.fadeFromRootValid = false;
        state.fadeFromVisualVelocity = {};
    }
    return true;
}

void AnimationSystem::EnterState(State& state, const AnimatorComponent& animator,
                                 const std::string& stateName, float fadeDuration) {
    // 遷移元ポーズの情報を保持する（実評価は ComputePalettes で行う）。
    const AnimationState* fromDef = animator.FindState(state.currentStateName);
    // 割り込み（クロスフェード中の遷移）では、現在のブレンド中ポーズを
    // 新しい遷移元として捕捉し、ポーズが跳ばないようにする。
    // 骨格が未確定（まだ一度も描画されていない）場合は捕捉せず、
    // 割り込まれる側のクリップポーズを遷移元として扱う。
    std::vector<BonePose> capturedPose;
    const bool captured = state.fadeElapsed < state.fadeDuration && state.lastSkeleton &&
                          CaptureBlendedPose(state, animator, *state.lastSkeleton,
                                             capturedPose);
    state.fadeFromPlaying = state.stateMachineStarted;
    state.fadeFromMotionPath =
        fromDef && !fromDef->motionPath.empty() ? fromDef->motionPath : animator.motionPath;
    state.fadeFromClipName = fromDef ? fromDef->clipName : state.clipName;
    state.fadeFromClipTime = state.clipTime;
    if (captured) {
        state.fadeFromPose = std::move(capturedPose);
        state.fadeSkeleton = state.lastSkeleton;
        state.fadeFromCaptured = true;
    } else {
        state.fadeFromPose.clear();
        state.fadeSkeleton = nullptr;
        state.fadeFromCaptured = false;
        state.fadeFromRootValid = false;
    }
    state.fadeDuration = std::max(fadeDuration, 0.0f);
    state.fadeElapsed = state.fadeDuration > 0.0f ? 0.0f : 1e9f;
    state.currentStateName = stateName;
    state.clipTime = 0.0f;
    state.clipFinished = false;
    state.stateNormalizedTime = 0.0f;
    state.playing = true;
    state.stateMachineStarted = true;
    // 遷移直後はルート変位の基準を取り直す（遷移先クリップの開始位置が基準）。
    // フェード中は遷移元モードの差し引きから滑らかに移すため、元のモードを保持する。
    state.rootOffsetValid = false;
    state.rootWrapCount = 0;
    state.rootCreditFromClipStart = true; // 遷移先クリップは先頭から始まる
    state.fadeFromRootMotionMode =
        state.rootMotionModeOverride >= 0
            ? static_cast<RootMotionMode>(state.rootMotionModeOverride)
            : animator.RootMotionModeFor(fromDef);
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
            state.rootOffsetValid = false; // ルート変位の基準を取り直す
            state.rootWrapCount = 0;
        }
        if (duration > 0.0f && state.clipTime >= duration) {
            if (current->loop) {
                // 1フレームで複数回巻き戻る場合も回数を数える
                // （ルートモーションの移動量を落とさないため）。
                const float wraps = std::floor(state.clipTime / duration);
                state.rootWrapCount += static_cast<int>(wraps);
                state.clipTime -= wraps * duration;
                wrapped = true;
            } else {
                state.clipTime = duration;
                state.clipFinished = true;
            }
        } else if (duration > 0.0f && state.clipTime < 0.0f) {
            // 負の速度では時刻を負へ進ませない（ルート変位の暴走防止）。
            if (current->loop) {
                const float wraps = std::ceil(-state.clipTime / duration);
                state.rootWrapCount -= static_cast<int>(wraps);
                state.clipTime += wraps * duration;
            } else {
                state.clipTime = 0.0f;
            }
        }
    }
    const float normalized = duration > 0.0f ? state.clipTime / duration : 1.0f;
    state.stateNormalizedTime = std::clamp(normalized, 0.0f, 1.0f);
    // ループで巻き戻ったフレームは終了時刻に到達したものとして扱う。
    const float exitNormalized = wrapped ? 1.0f : state.stateNormalizedTime;

    // 遷移中（クロスフェード中）は canInterrupt の遷移だけを評価する。
    // 割り込み時は EnterState が現在のブレンドポーズを遷移元として捕捉する。
    const bool fading = state.fadeElapsed < state.fadeDuration;
    // 定義順に評価し、最初に成立した遷移で移る（1フレーム1遷移）。
    for (const AnimationTransition& transition : animator.transitions) {
        if (fading && !transition.canInterrupt) {
            continue;
        }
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
    m_preview = PreviewInfo{};
    m_states.clear();
}

void AnimationSystem::Update(Scene& scene, float deltaTime) {
    // 時間進行は固定ステップ（1/60秒）以下のチャンクに分割して進める。
    // 一括で進めると、時間倍率やヒッチで大きなdtが来たときに遷移評価や
    // フェードが飛び、物理時間とアニメーション時間が恒久的にずれるため。
    // 上限1秒は SimulationClock のステップ上限（60ステップ）に対応する。
    const float totalDt = std::isfinite(deltaTime) ? std::clamp(deltaTime, 0.0f, 1.0f) : 0.0f;
    constexpr float kChunkDt = 1.0f / 60.0f;
    for (Entity& entity : scene.GetEntities()) {
        if (!entity.animator) {
            continue;
        }
        State& state = m_states[entity.id];
        state.motionPath = entity.animator->motionPath;
        state.animator = *entity.animator;
        state.hasAnimator = true;
        state.lastDeltaTime = totalDt; // ルートモーションのフェード積分に使う
        // ルートモーションの移動を適用する（前フレームの描画で積まれた分）。
        // 物理ステップの後に位置を直接動かす方式のため、めり込みは
        // 次の物理ステップで押し戻される。dt=0（一時停止直後など）では
        // 適用せず保持する（止めた瞬間に滑らないように）。
        if (m_applyRootMotionToEntities && totalDt > 0.0f) {
            const Core::Vec3 pending = state.pendingRootDelta;
            state.pendingRootDelta = {};
            if (pending.x != 0.0f || pending.z != 0.0f) {
                // モデル空間の水平移動をエンティティの回転・スケールで
                // ワールド空間へ変換する。
                const Core::Vec3 worldDelta =
                    Core::Mat4TransformDirection(scene.GetWorldMatrix(entity), pending);
                scene.SetWorldPosition(entity,
                                       scene.GetWorldPosition(entity) + worldDelta);
            }
        }
        float remaining = totalDt;
        while (remaining > 0.0f) {
            const float dt = std::min(remaining, kChunkDt);
            remaining -= dt;
            const float timeAdvance = dt * entity.animator->speed;
            state.time += std::isfinite(timeAdvance) ? timeAdvance : 0.0f;
            if (!std::isfinite(state.time)) {
                state.time = 0.0f;
            }
            state.blinkWeight =
                entity.animator->blinkEnabled ? ComputeBlinkWeight(state.time) : 0.0f;
            // スプリングボーンのシミュレーション時間を蓄積する（消費は ComputePalettes）。
            state.spring.accumulator = std::min(state.spring.accumulator + dt, 1.0f);
            // IK（視線平滑化・遊脚判定）の時間も同様に蓄積する。
            state.ikAccumulatedTime = std::min(state.ikAccumulatedTime + dt, 1.0f);
            if (state.fadeElapsed < state.fadeDuration) {
                state.fadeElapsed += dt;
            }
            if (IsPreviewActiveFor(entity.id)) {
                // プレビュー中は通常のクリップ/ステートマシン進行を止め、
                // プレビュー時刻だけを進める（ポーズ評価は ComputePalettes）。
                // スプリング・IKの蓄積時間は上で進めているため揺れとIKは効く。
                AdvancePreview(dt);
                continue;
            }
            if (entity.animator->HasStateMachine()) {
                // 遷移評価もチャンクごとに行い、大きなdtで遷移が飛ばないようにする。
                UpdateStateMachine(*entity.animator, state, dt);
                continue;
            }
            if (state.playing && !state.clipFinished) {
                const float clipAdvance = dt * entity.animator->speed;
                state.clipTime += std::isfinite(clipAdvance) ? clipAdvance : 0.0f;
                if (!std::isfinite(state.clipTime)) {
                    state.clipTime = 0.0f;
                    state.rootOffsetValid = false; // ルート変位の基準を取り直す
                    state.rootWrapCount = 0;
                }
                if (const MotionData* motion = GetMotion(entity.animator->motionPath)) {
                    const std::string clipName =
                        state.clipName.empty() ? entity.animator->clipName : state.clipName;
                    if (const AnimationClipData* clip = motion->FindClip(clipName)) {
                        if (clip->duration > 0.0f && state.clipTime >= clip->duration) {
                            if (entity.animator->loop) {
                                // 1フレームで複数回巻き戻る場合も回数を数える
                                // （ルートモーションの移動量を落とさないため）。
                                const float wraps =
                                    std::floor(state.clipTime / clip->duration);
                                state.rootWrapCount += static_cast<int>(wraps);
                                state.clipTime -= wraps * clip->duration;
                            } else {
                                state.clipTime = clip->duration;
                                state.clipFinished = true;
                            }
                        } else if (clip->duration > 0.0f && state.clipTime < 0.0f) {
                            // 負の速度では時刻を負へ進ませない（ルート変位の暴走防止）。
                            if (entity.animator->loop) {
                                const float wraps =
                                    std::ceil(-state.clipTime / clip->duration);
                                state.rootWrapCount -= static_cast<int>(wraps);
                                state.clipTime += wraps * clip->duration;
                            } else {
                                state.clipTime = 0.0f;
                            }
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
    // プレビュー対象が消えたらプレビューも終了する（復元先が無いため破棄する）。
    // Animator が外れた場合は通常の停止として開始前の再生状態へ復元する。
    if (m_preview.active) {
        const Entity* previewEntity = scene.FindEntity(m_preview.entityId);
        if (!previewEntity) {
            m_preview = PreviewInfo{};
        } else if (!previewEntity->animator) {
            StopPreview();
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
    // 非有限のウェイトは頂点へNaNを伝播させるため受け付けない。
    if (!std::isfinite(weight)) {
        return;
    }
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
    // 通常再生の開始はプレビューより優先する（プレビューを止めてから再生する）。
    if (IsPreviewActiveFor(entityId)) {
        StopPreview();
    }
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
    state.fadeFromCaptured = false;
    state.fadeFromRootValid = false;
    state.fadeDuration = kFadeDuration;
    state.fadeElapsed = 0.0f;
    state.playing = true;
    state.clipFinished = false;
    state.clipTime = 0.0f;
    state.fadeFromRootMotionMode = GetRootMotionMode(entityId);
    state.rootOffsetValid = false; // 再生開始時はルート変位の基準を取り直す
    state.rootWrapCount = 0;
    state.rootCreditFromClipStart = true;
    if (!clipName.empty()) {
        state.clipName = clipName;
    }
}

void AnimationSystem::StopAnimation(std::uint32_t entityId) {
    if (IsPreviewActiveFor(entityId)) {
        StopPreview();
    }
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
    state.fadeFromCaptured = false;
    state.fadeFromRootValid = false;
    state.fadeDuration = kFadeDuration;
    state.fadeElapsed = 0.0f;
    state.playing = false;
    state.clipFinished = false;
    state.fadeFromRootMotionMode = GetRootMotionMode(entityId);
    state.rootOffsetValid = false; // 停止時はルート変位の基準を取り直す
    state.rootWrapCount = 0;
    state.rootCreditFromClipStart = false;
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
    // 非有限値は遷移条件の比較を常に偽にしてしまうため受け付けない。
    if (!std::isfinite(value)) {
        return;
    }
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
    if (IsPreviewActiveFor(entityId)) {
        StopPreview();
    }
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
    if (IsPreviewActiveFor(entityId)) {
        StopPreview();
    }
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

float AnimationSystem::GetMotionClipDuration(const std::string& motionPath,
                                             const std::string& clipName) {
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
    return clip ? clip->duration : 0.0f;
}

void AnimationSystem::ResetPreviewRootBaseline(State& state) {
    state.rootOffsetValid = false;
    state.rootWrapCount = 0;
    state.carriedBlendActive = false;
    state.prevHasRootTo = false;
    state.pendingRootDelta = {};
    // クリップ途中での基準取り直しのため、クリップ開始からの移動を
    // 数え直さない（数えると停止後の通常再生で移動が二重計上される）。
    state.rootCreditFromClipStart = false;
}

void AnimationSystem::ResetIkRuntime(State& state) {
    // IKの実行時状態（足ロック・接地ウェイト・骨盤調整・視線平滑化）を捨て、
    // 現在のポーズから測り直す。プレビューのポーズ不連続（開始・停止・
    // シーク・クリップ切替）で旧ポーズのロック位置へ足が引かれないようにする。
    for (State::IkCache::LegChain& leg : state.ikCache.legs) {
        leg.hasPrevFootPosition = false;
        leg.plantWeightInitialized = false;
        leg.lockActive = false;
        leg.lockWeight = 0.0f;
    }
    state.pelvisShift = 0.0f;
    state.pelvisShiftInitialized = false;
    state.smoothedLookTarget = {};
    state.smoothedLookWeight = 0.0f;
    state.lookSmoothingInitialized = false;
    state.hasPrevIkEntityPosition = false;
    state.lockRootOffsetValid = false;
    state.ikAccumulatedTime = 0.0f;
}

bool AnimationSystem::StartPreview(std::uint32_t entityId, const std::string& motionPath,
                                   const std::string& clipName) {
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
    if (!motion || !clip) {
        Core::LogError("AnimationSystem: preview motion not found: " + motionPath);
        return false;
    }
    if (m_preview.active) {
        StopPreview(); // 前のプレビューを復元してから置き換える
    }
    State& state = m_states[entityId];
    m_previewSnapshot.playing = state.playing;
    m_previewSnapshot.clipFinished = state.clipFinished;
    m_previewSnapshot.clipName = state.clipName;
    m_previewSnapshot.clipTime = state.clipTime;
    m_previewSnapshot.fadeElapsed = state.fadeElapsed;
    m_preview.active = true;
    m_preview.entityId = entityId;
    m_preview.motionPath = motionPath;
    m_preview.clipName = clip->name;
    m_preview.time = 0.0f;
    m_preview.duration = clip->duration;
    m_preview.playing = true;
    // loop / speed は呼び出し側（エディタUI）の設定を引き継ぐ。
    ResetSpringBones(entityId);
    ResetIkRuntime(state);
    ResetPreviewRootBaseline(state);
    return true;
}

void AnimationSystem::StopPreview() {
    if (!m_preview.active) {
        return;
    }
    const std::uint32_t entityId = m_preview.entityId;
    m_preview = PreviewInfo{};
    const auto it = m_states.find(entityId);
    if (it != m_states.end()) {
        // 開始前の再生状態へ戻す（プレビューで書き換えた clipTime 等の復元）。
        State& state = it->second;
        state.playing = m_previewSnapshot.playing;
        state.clipFinished = m_previewSnapshot.clipFinished;
        state.clipName = m_previewSnapshot.clipName;
        state.clipTime = m_previewSnapshot.clipTime;
        state.fadeElapsed = m_previewSnapshot.fadeElapsed;
        ResetIkRuntime(state);
        ResetPreviewRootBaseline(state);
    }
    ResetSpringBones(entityId);
}

void AnimationSystem::SetPreviewPlaying(bool playing) {
    if (!m_preview.active) {
        return;
    }
    // 終端で止まっている場合は先頭から再生し直す。
    if (playing && !m_preview.loop && m_preview.duration > 0.0f &&
        m_preview.time >= m_preview.duration) {
        m_preview.time = 0.0f;
        ResetSpringBones(m_preview.entityId);
        const auto it = m_states.find(m_preview.entityId);
        if (it != m_states.end()) {
            ResetIkRuntime(it->second);
            ResetPreviewRootBaseline(it->second);
        }
    }
    m_preview.playing = playing;
}

void AnimationSystem::SetPreviewTime(float time) {
    if (!m_preview.active || !std::isfinite(time)) {
        return;
    }
    const float newTime =
        m_preview.duration > 0.0f ? std::clamp(time, 0.0f, m_preview.duration) : 0.0f;
    const bool changed = newTime != m_preview.time;
    m_preview.time = newTime;
    if (changed) {
        // ポーズが不連続に跳ぶため、スプリングとIKの状態を測り直す
        // （旧ポーズの粒子・足ロックが新ポーズへ持ち越されないように）。
        ResetSpringBones(m_preview.entityId);
    }
    const auto it = m_states.find(m_preview.entityId);
    if (it != m_states.end()) {
        if (changed) {
            ResetIkRuntime(it->second);
        }
        ResetPreviewRootBaseline(it->second);
    }
}

void AnimationSystem::SetPreviewSpeed(float speed) {
    if (!std::isfinite(speed)) {
        return;
    }
    m_preview.speed = std::clamp(speed, 0.05f, 4.0f);
}

void AnimationSystem::SetPreviewClip(const std::string& motionPath,
                                     const std::string& clipName) {
    if (!m_preview.active) {
        return;
    }
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
    if (!motion || !clip) {
        return;
    }
    m_preview.motionPath = motionPath;
    m_preview.clipName = clip->name;
    m_preview.duration = clip->duration;
    m_preview.time = 0.0f;
    ResetSpringBones(m_preview.entityId);
    const auto it = m_states.find(m_preview.entityId);
    if (it != m_states.end()) {
        ResetIkRuntime(it->second);
        ResetPreviewRootBaseline(it->second);
    }
}

std::string AnimationSystem::ResolvePreviewClipName(const std::string& motionPath,
                                                    const std::string& clipName) const {
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
    return clip ? clip->name : std::string{};
}

bool AnimationSystem::IsPreviewValidForAnimator(const AnimatorComponent& animator) const {
    if (!m_preview.active) {
        return false;
    }
    if (animator.HasStateMachine()) {
        for (const AnimationState& state : animator.states) {
            const std::string motionPath =
                state.motionPath.empty() ? animator.motionPath : state.motionPath;
            if (motionPath == m_preview.motionPath &&
                ResolvePreviewClipName(motionPath, state.clipName) == m_preview.clipName) {
                return true;
            }
        }
        return false;
    }
    return animator.motionPath == m_preview.motionPath &&
           ResolvePreviewClipName(animator.motionPath, m_preview.clipName) ==
               m_preview.clipName;
}

void AnimationSystem::AdvancePreview(float dt) {
    if (!m_preview.active || !m_preview.playing) {
        return;
    }
    // クリップ長はモーション側の最新値へ合わせる。
    const float duration = GetMotionClipDuration(m_preview.motionPath, m_preview.clipName);
    if (duration > 0.0f) {
        m_preview.duration = duration;
    }
    if (m_preview.duration <= 0.0f) {
        // 尺の無いクリップでは時刻を進めない（無限に増やさない）。
        m_preview.time = 0.0f;
        return;
    }
    const float advance = dt * m_preview.speed;
    m_preview.time += std::isfinite(advance) ? advance : 0.0f;
    if (!std::isfinite(m_preview.time) || m_preview.time < 0.0f) {
        m_preview.time = 0.0f;
    }
    if (m_preview.duration > 0.0f && m_preview.time >= m_preview.duration) {
        if (m_preview.loop) {
            m_preview.time =
                std::fmod(m_preview.time, m_preview.duration);
            const auto it = m_states.find(m_preview.entityId);
            if (it != m_states.end()) {
                ResetPreviewRootBaseline(it->second);
            }
        } else {
            m_preview.time = m_preview.duration;
            m_preview.playing = false;
        }
    }
}

void AnimationSystem::ComputePalettes(const Entity& entity, const ModelSkeleton& skeleton,
                                      const Core::Mat4& entityWorld,
                                      std::vector<Core::Mat4>& outPalettes,
                                      std::vector<Core::Mat4>& outNormalPalettes,
                                      const Scene* scene) const {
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
    // Animatorを持たないエンティティ（サムネイル用の一時シーン等）には
    // IDが一致してもプレビューを適用しない。
    if (entity.animator && IsPreviewActiveFor(entity.id)) {
        // プレビュー: 指定クリップをプレビュー時刻で単体評価する
        // （ステートマシンの遷移評価は行わない）。ルートモーションは
        // その場再生にし、エンティティ位置は動かさない。
        const MotionData* previewMotion = GetMotion(m_preview.motionPath);
        const AnimationClipData* previewClip =
            previewMotion ? previewMotion->FindClip(m_preview.clipName) : nullptr;
        if (previewMotion && previewClip) {
            const RetargetMap& map =
                GetRetargetMap(state, m_preview.motionPath, skeleton, *previewMotion);
            EvaluateRetargetedPose(skeleton, *previewMotion, map, *previewClip,
                                   m_preview.time, pose);
            clipActive = true;
            // ルート変位計算をプレビュー時刻に合わせる（停止時に復元される）。
            state.clipTime = m_preview.time;
            ApplyRootMotion(state, animator, skeleton, m_preview.motionPath,
                            m_preview.clipName, true, false, pose, true);
        } else {
            EvaluateRestPose(skeleton, pose);
        }
    } else {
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
                // 割り込みで捕捉したポーズは確定済みなので再評価しない
                // （骨格が変わった場合は遷移元クリップの評価へフォールバックする）。
                const bool capturedUsable = state.fadeFromCaptured &&
                                            state.fadeSkeleton == &skeleton &&
                                            state.fadeFromPose.size() == skeleton.bones.size();
                if (!capturedUsable &&
                    (state.fadeSkeleton != &skeleton || state.fadeFromPose.size() != skeleton.bones.size())) {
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
                // 割り込みで捕捉したポーズは確定済みなので再評価しない
                // （骨格が変わった場合は遷移元クリップの評価へフォールバックする）。
                const bool capturedUsable = state.fadeFromCaptured &&
                                            state.fadeSkeleton == &skeleton &&
                                            state.fadeFromPose.size() == skeleton.bones.size();
                if (!capturedUsable &&
                    (state.fadeSkeleton != &skeleton || state.fadeFromPose.size() != skeleton.bones.size())) {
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

        // ルートモーションを適用する（IK・スプリングはその後のポーズに対して働く）。
        ApplyRootMotion(state, animator, skeleton, currentMotionPath, currentClipName,
                        currentPlaying, fading, pose);
    }
    if (animator.idleEnabled && (!clipActive || animator.idleWithClip)) {
        ApplyIdle(skeleton, state.time, pose);
    }
    // IKを適用してからスプリングボーンの揺れを付ける（髪が頭の動きに追従する）。
    ApplyIk(state, animator, entity, skeleton, entityWorld, scene, pose);
    ApplySpringBones(state, animator, skeleton, entityWorld, pose);
    ComputeBoneWorlds(skeleton, pose, state.lastBoneWorlds);
    state.lastSkeleton = &skeleton;
    PalettesFromWorlds(skeleton, state.lastBoneWorlds, outPalettes, outNormalPalettes);
}

void AnimationSystem::ApplyRootMotion(State& state, const AnimatorComponent& animator,
                                      const ModelSkeleton& skeleton,
                                      const std::string& motionPath,
                                      const std::string& clipName, bool playing,
                                      bool fading, std::vector<BonePose>& pose,
                                      bool forceInPlace) const {
    // 骨格が差し替わったら変位の基準を取り直す（別骨格の前回値で跳ねないため）。
    const std::uint64_t fingerprint = SkeletonFingerprint(skeleton);
    if (!state.rootSkeletonSeen || state.rootSkeletonFingerprint != fingerprint) {
        const bool swapped = state.rootSkeletonSeen;
        state.rootSkeletonSeen = true;
        state.rootSkeletonFingerprint = fingerprint;
        state.rootOffsetValid = false;
        if (swapped) {
            // 実際の差し替え時のみ巻き戻し回数と開始分クレジットを捨てる
            // （初回フレームで数えた巻き戻しを消さないため）。
            state.rootWrapCount = 0;
            state.rootCreditFromClipStart = false; // クリップは途中から続く
        }
        state.carriedBlendActive = false;
    }

    // 実効モード（C#上書き＞現在ステート＞Animator設定）。
    const AnimationState* currentStateDef =
        animator.HasStateMachine() && state.stateMachineStarted
            ? animator.FindState(state.currentStateName)
            : nullptr;
    // プレビューでは設定によらずその場再生にする（位置が流れて見失わないため）。
    const RootMotionMode mode =
        forceInPlace ? RootMotionMode::InPlace
                     : (state.rootMotionModeOverride >= 0
                            ? static_cast<RootMotionMode>(state.rootMotionModeOverride)
                            : animator.RootMotionModeFor(currentStateDef));
    const float fadeWeight =
        fading ? std::clamp(state.fadeElapsed / state.fadeDuration, 0.0f, 1.0f) : 1.0f;

    // 現在のクリップのルート変位（クリップ開始位置が基準）と基準位置。
    int rootBone = -1;
    Core::Vec3 referenceTo{};
    Core::Vec3 offsetTo{};
    Core::Vec3 offsetAtDuration{}; // ループ末尾の変位（巻き戻し補正用）
    bool hasRootTo = false;
    const MotionData* motion = GetMotion(motionPath);
    const AnimationClipData* clip = motion ? motion->FindClip(clipName) : nullptr;
    if (playing && motion && clip) {
        const RetargetMap& map = GetRetargetMap(state, motionPath, skeleton, *motion);
        Core::Vec3 positionNow;
        Core::Vec3 positionStart;
        Core::Vec3 positionEnd;
        int boneNow = -1;
        if (EvaluateRootPosition(skeleton, *motion, map, *clip, state.clipTime,
                                 positionNow, boneNow) &&
            EvaluateRootPosition(skeleton, *motion, map, *clip, 0.0f, positionStart,
                                 boneNow)) {
            rootBone = boneNow;
            referenceTo = positionStart;
            offsetTo = positionNow - positionStart;
            if (EvaluateRootPosition(skeleton, *motion, map, *clip, clip->duration,
                                     positionEnd, boneNow)) {
                offsetAtDuration = positionEnd - positionStart;
            }
            hasRootTo = IsFiniteVec3(offsetTo) && IsFiniteVec3(offsetAtDuration);
        }
    }

    // フェード元のルート変位と基準位置（遷移元ポーズは開始時点で凍結されている）。
    Core::Vec3 referenceFrom{};
    Core::Vec3 offsetFrom{};
    bool hasRootFrom = false;
    const MotionData* fromMotion = nullptr;
    const AnimationClipData* fromClip = nullptr;
    if (fading && state.fadeFromPlaying) {
        fromMotion = GetMotion(state.fadeFromMotionPath);
        fromClip = fromMotion ? fromMotion->FindClip(state.fadeFromClipName) : nullptr;
        if (fromMotion && fromClip) {
            const RetargetMap& fromMap =
                GetRetargetMap(state, state.fadeFromMotionPath, skeleton, *fromMotion);
            Core::Vec3 positionNow;
            Core::Vec3 positionStart;
            int boneFrom = -1;
            if (EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip,
                                     state.fadeFromClipTime, positionNow, boneFrom) &&
                EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip, 0.0f,
                                     positionStart, boneFrom)) {
                if (rootBone < 0) {
                    rootBone = boneFrom;
                }
                referenceFrom = positionStart;
                offsetFrom = positionNow - positionStart;
                hasRootFrom = IsFiniteVec3(offsetFrom);
            }
        }
    }
    // 割り込みで捕捉したポーズの場合は、捕捉時にブレンドしたルート情報を使う。
    const bool capturedRoot = fading && state.fadeFromCaptured && state.fadeFromRootValid;
    if (capturedRoot) {
        offsetFrom = state.fadeFromRootOffset;
        referenceFrom = state.fadeFromRootReference;
        hasRootFrom = true;
    }

    if (rootBone < 0 || rootBone >= static_cast<int>(skeleton.bones.size()) ||
        pose.size() != skeleton.bones.size()) {
        // ルートの対応付けが無いモデルではルートモーションは働かない。
        state.rootOffset = {};
        state.rootOffsetValid = false;
        state.rootWrapCount = 0;
        state.prevRootVisualVelocity = {};
        return;
    }
    // クリップが無い側（レスト）の基準はバインド位置、変位はゼロとする。
    const Core::Vec3 bindRootPosition =
        Mat4TranslationOf(skeleton.bones[rootBone].bindWorld);
    if (!hasRootTo) {
        referenceTo = bindRootPosition;
    }
    if (!hasRootFrom) {
        referenceFrom = bindRootPosition;
    }
    const Core::Vec3 reference =
        fading ? referenceFrom + (referenceTo - referenceFrom) * fadeWeight : referenceTo;
    const Core::Vec3 offset =
        fading ? offsetFrom + (offsetTo - offsetFrom) * fadeWeight : offsetTo;

    // ボーン側: ルートの水平位置を基準へ固定する（上下動は設定で残す）。
    // フェード中は遷移元モードの差し引きから遷移先モードの差し引きへ
    // ブレンドし、モードが変わる遷移でも跳ねないようにする。
    const RootMotionMode fromMode =
        fading ? state.fadeFromRootMotionMode : mode;
    std::vector<Core::Mat4> worlds;
    ComputeBoneWorlds(skeleton, pose, worlds);
    const Core::Vec3 rootWorldPos = Mat4TranslationOf(worlds[rootBone]);
    // 差し引き分はクリップ変位から求める（ブレンド済みポーズのルート位置から
    // 求めると、フェード中に担い分が膨らんで見た目が前後に揺れるため）。
    Core::Vec3 subtractTo{};
    if (mode != RootMotionMode::BoneRoot) {
        subtractTo = offsetTo;
        if (mode == RootMotionMode::ApplyToEntity || animator.rootMotionKeepY) {
            subtractTo.y = 0.0f; // 上下動はボーン側に残す
        }
    }
    Core::Vec3 subtractFrom{};
    if (capturedRoot) {
        subtractFrom = state.fadeFromSubtract;
    } else if (fromMode != RootMotionMode::BoneRoot) {
        subtractFrom = offsetFrom;
        if (fromMode == RootMotionMode::ApplyToEntity || animator.rootMotionKeepY) {
            subtractFrom.y = 0.0f;
        }
    }
    const Core::Vec3 desiredSubtract =
        fading ? subtractFrom + (subtractTo - subtractFrom) * fadeWeight : subtractTo;

    // ボーン側が運ぶ水平変位（担い分）。見た目のルート移動は
    // 「エンティティ移動＋担い分」で決まる。フェード中は担い分自体を
    // 滑らかに（smoothstep）移し、モード切替時も担い分を時間をかけて
    // 移すことで、エンティティ適用の1フレーム遅れでも跳ねないようにする。
    // 両端で加速度もゼロになる滑らかな補間（担い分の速度が跳ねない）。
    const auto smoothstep = [](float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    };
    const Core::Vec3 carriedFrom{offsetFrom.x - subtractFrom.x, 0.0f,
                                 offsetFrom.z - subtractFrom.z};
    const Core::Vec3 carriedTo{offsetTo.x - subtractTo.x, 0.0f,
                               offsetTo.z - subtractTo.z};
    Core::Vec3 carriedTarget =
        fading ? carriedFrom + (carriedTo - carriedFrom) * smoothstep(fadeWeight)
               : carriedTo;
    const bool sameFrameAsPrevious =
        state.rootOffsetValid && state.clipTime == state.prevRootClipTime &&
        state.fadeElapsed == state.prevRootFadeElapsed;
    if (state.rootOffsetValid && state.prevRootMode >= 0 &&
        static_cast<int>(mode) != state.prevRootMode) {
        // モードが切り替わった。担い分の目標が跳ぶためブレンドを開始する。
        state.carriedBlendActive = true;
        state.carriedBlendElapsed = 0.0f;
        state.carriedBlendFrom = state.prevCarriedRoot;
        state.carriedBlendDesiredFrom = carriedTarget;
    }
    if (state.carriedBlendActive) {
        if (!sameFrameAsPrevious) {
            state.carriedBlendElapsed += state.lastDeltaTime;
        }
        constexpr float kCarriedBlendDuration = 0.4f;
        const float blendWeight =
            smoothstep(state.carriedBlendElapsed / kCarriedBlendDuration);
        carriedTarget = carriedTarget - (state.carriedBlendDesiredFrom -
                                         state.carriedBlendFrom) *
                                            (1.0f - blendWeight);
        if (state.carriedBlendElapsed >= kCarriedBlendDuration) {
            state.carriedBlendActive = false;
        }
    }
    Core::Vec3 subtract{rootWorldPos.x - reference.x - carriedTarget.x,
                        desiredSubtract.y,
                        rootWorldPos.z - reference.z - carriedTarget.z};
    if (!IsFiniteVec3(subtract)) {
        subtract = {}; // 非有限の差し引きでポーズを壊さない
    }
    if (subtract.x != 0.0f || subtract.y != 0.0f || subtract.z != 0.0f) {
        Core::Mat4 rootWorld = worlds[rootBone];
        rootWorld.m[3][0] -= subtract.x;
        rootWorld.m[3][1] -= subtract.y;
        rootWorld.m[3][2] -= subtract.z;
        const int parent = skeleton.bones[rootBone].parent;
        pose[rootBone].local =
            parent >= 0 && parent < static_cast<int>(worlds.size())
                ? Core::Mat4Multiply(rootWorld, Core::Mat4Inverse(worlds[parent]))
                : rootWorld;
    }
    const Core::Vec3 carried = carriedTarget;

    // フェード元クリップのルート速度（有限差分）。フェード中は見た目の
    // 移動速度を遷移元の速度から遷移先の速度へ滑らかに移すために使う。
    // その場再生だった遷移元は見た目が動いていないため速度ゼロとする。
    // 割り込みで捕捉したポーズの場合は、捕捉直前の見た目の速度を使う
    // （捕捉ポーズは単一クリップの速度では表せないため）。
    Core::Vec3 fadeFromVelocity{};
    if (capturedRoot) {
        fadeFromVelocity = state.fadeFromVisualVelocity;
    } else if (fading && state.fadeFromPlaying && hasRootFrom && fromMotion && fromClip &&
               fromMode != RootMotionMode::InPlace && fromClip->duration > 0.0f) {
        const RetargetMap& fromMap =
            GetRetargetMap(state, state.fadeFromMotionPath, skeleton, *fromMotion);
        const float eps = 1.0f / 30.0f;
        const float t = state.fadeFromClipTime;
        Core::Vec3 pA;
        Core::Vec3 pB;
        int boneTmp = -1;
        bool ok = false;
        if (t + eps <= fromClip->duration) {
            ok = EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip, t, pA,
                                      boneTmp) &&
                 EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip, t + eps,
                                      pB, boneTmp);
        } else if (t - eps >= 0.0f) {
            ok = EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip, t - eps,
                                      pA, boneTmp) &&
                 EvaluateRootPosition(skeleton, *fromMotion, fromMap, *fromClip, t, pB,
                                      boneTmp);
        }
        if (ok) {
            fadeFromVelocity = (pB - pA) * (1.0f / eps);
            fadeFromVelocity.y = 0.0f;
            if (!IsFiniteVec3(fadeFromVelocity)) {
                fadeFromVelocity = {};
            }
        }
    }

    // エンティティ移動量: 見た目に欲しい移動増分から、ボーン側の
    // 担い分の増分を引いた分を積む（適用は Update）。モード切替や
    // クロスフェードでボーン側の担い分が変わっても、エンティティが
    // その差を補うため見た目の位置と速度が連続する。
    // 同一フレームの2回目の計算（輪郭線描画等）では増分を二重に積まない。
    Core::Vec3 delta{};
    bool keepValid = true;
    if (!sameFrameAsPrevious) {
        // 遷移先クリップの変位増分（ループ巻き戻し分を補う）。
        // 基準を取り直したフレームでクリップが先頭から始まる場合は、
        // 開始位置からの移動を数える（初回フレームの移動を落とさない）。
        Core::Vec3 toIncrement{};
        if (playing && hasRootTo && state.rootOffsetValid && state.prevHasRootTo) {
            toIncrement = offsetTo - state.prevOffsetTo +
                          offsetAtDuration * static_cast<float>(state.rootWrapCount);
        } else if (playing && hasRootTo && !state.rootOffsetValid &&
                   state.rootCreditFromClipStart) {
            toIncrement = offsetTo +
                          offsetAtDuration * static_cast<float>(state.rootWrapCount);
        }
        Core::Vec3 visualIncrement{};
        if (fading) {
            const Core::Vec3 toDesired =
                mode == RootMotionMode::InPlace ? Core::Vec3{} : toIncrement;
            visualIncrement = fadeFromVelocity * state.lastDeltaTime *
                                  (1.0f - fadeWeight) +
                              toDesired * fadeWeight;
            if (mode == RootMotionMode::BoneRoot) {
                // 遷移先がボーン担いの場合は、担い分の位置ブレンドに
                // 見た目を追随させる（フェード後に中心がずれないように）。
                const float smoothWeight = smoothstep(fadeWeight);
                const float smoothDelta =
                    state.rootOffsetValid
                        ? smoothWeight - state.prevFadeSmoothWeight
                        : 0.0f;
                visualIncrement = visualIncrement +
                                  (carriedTo - carriedFrom) * smoothDelta;
            }
        } else if (playing && hasRootTo && mode != RootMotionMode::InPlace) {
            visualIncrement = toIncrement;
        }
        // 担い分はクリップ変位由来のためループ巻き戻しで跳ぶ。巻き戻し分を
        // 補正しないと、BoneRootでもエンティティが巻き戻し分だけ動いてしまう。
        const float carriedWrapWeight =
            mode == RootMotionMode::BoneRoot
                ? (fading ? smoothstep(fadeWeight) : 1.0f)
                : 0.0f;
        Core::Vec3 carriedDelta{};
        if (state.rootOffsetValid) {
            carriedDelta = carried - state.prevCarriedRoot +
                           offsetAtDuration * (static_cast<float>(state.rootWrapCount) *
                                               carriedWrapWeight);
        } else if (playing && hasRootTo && state.rootCreditFromClipStart && !fading) {
            // クリップ開始時点の担い分はゼロ。BoneRootでは初回フレームの
            // 移動もボーン側が担うため、エンティティは動かない。
            carriedDelta = carried + offsetAtDuration *
                                         (static_cast<float>(state.rootWrapCount) *
                                          carriedWrapWeight);
        }
        delta = visualIncrement - carriedDelta;
        if (!std::isfinite(delta.x) || !std::isfinite(delta.z)) {
            delta = {};
            keepValid = false; // 次フレームで基準を取り直す
            state.rootCreditFromClipStart = false;
        }
        // 割り込み捕捉時に見た目の速度を引き継げるよう保持する。
        state.prevRootVisualVelocity =
            keepValid && state.lastDeltaTime > 0.0f
                ? visualIncrement * (1.0f / state.lastDeltaTime)
                : Core::Vec3{};
        state.prevRootVisualVelocity.y = 0.0f;
    }
    state.rootWrapCount = 0;
    if (m_applyRootMotionToEntities) {
        state.pendingRootDelta.x += delta.x;
        state.pendingRootDelta.z += delta.z;
    }
    state.rootOffset = offset;
    state.prevCarriedRoot = carried;
    state.prevOffsetTo = offsetTo;
    state.prevHasRootTo = hasRootTo;
    state.prevRootClipTime = state.clipTime;
    state.prevRootFadeElapsed = state.fadeElapsed;
    state.prevRootMode = static_cast<int>(mode);
    state.prevFadeSmoothWeight = fading ? smoothstep(fadeWeight) : 0.0f;
    state.rootOffsetValid = keepValid;
}

void AnimationSystem::SetRootMotionMode(std::uint32_t entityId, RootMotionMode mode) {
    // 範囲外の値（C#側の不正なキャスト等）をそのまま保持しない。
    m_states[entityId].rootMotionModeOverride =
        std::clamp(static_cast<int>(mode), 0, 2);
}

RootMotionMode AnimationSystem::GetRootMotionMode(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return RootMotionMode::BoneRoot;
    }
    const State& state = it->second;
    if (state.rootMotionModeOverride >= 0) {
        return static_cast<RootMotionMode>(state.rootMotionModeOverride);
    }
    if (!state.hasAnimator) {
        return RootMotionMode::BoneRoot;
    }
    const AnimationState* current =
        state.animator.HasStateMachine() && state.stateMachineStarted
            ? state.animator.FindState(state.currentStateName)
            : nullptr;
    return state.animator.RootMotionModeFor(current);
}

bool AnimationSystem::GetRootOffset(std::uint32_t entityId, Core::Vec3& outOffset) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return false;
    }
    outOffset = it->second.rootOffset;
    return true;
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

void AnimationSystem::SetLookAtTarget(std::uint32_t entityId, const std::string& entityName) {
    State& state = m_states[entityId];
    state.lookAtOverrideActive = true;
    state.lookAtOverrideEnabled = true;
    state.lookAtTargetOverride = entityName;
}

void AnimationSystem::ClearLookAtTarget(std::uint32_t entityId) {
    State& state = m_states[entityId];
    state.lookAtOverrideActive = true;
    state.lookAtOverrideEnabled = false;
    state.lookAtTargetOverride.clear();
}

void AnimationSystem::SetLookAtWeight(std::uint32_t entityId, float weight) {
    m_states[entityId].lookAtWeightOverride =
        std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 1.0f;
}

float AnimationSystem::GetLookAtWeight(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return 1.0f;
    }
    if (it->second.lookAtWeightOverride >= 0.0f) {
        return it->second.lookAtWeightOverride;
    }
    return it->second.hasAnimator ? it->second.animator.lookAtWeight : 1.0f;
}

void AnimationSystem::SetLookAtSmoothTime(std::uint32_t entityId, float smoothTime) {
    m_states[entityId].lookAtSmoothTimeOverride =
        std::isfinite(smoothTime) ? std::clamp(smoothTime, 0.0f, 5.0f) : 0.15f;
}

float AnimationSystem::GetLookAtSmoothTime(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return 0.15f;
    }
    if (it->second.lookAtSmoothTimeOverride >= 0.0f) {
        return it->second.lookAtSmoothTimeOverride;
    }
    return it->second.hasAnimator ? it->second.animator.lookAtSmoothTime : 0.15f;
}

void AnimationSystem::SetFootIkEnabled(std::uint32_t entityId, bool enabled) {
    m_states[entityId].footIkOverride = enabled ? 1 : 0;
}

bool AnimationSystem::IsFootIkEnabled(std::uint32_t entityId) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return false;
    }
    if (it->second.footIkOverride >= 0) {
        return it->second.footIkOverride == 1;
    }
    return it->second.hasAnimator && it->second.animator.footIkEnabled;
}

void AnimationSystem::SetIkChainWeight(std::uint32_t entityId,
                                       const std::string& rootBoneName, float weight) {
    m_states[entityId].ikChainWeightOverrides[rootBoneName] =
        std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 1.0f;
}

float AnimationSystem::GetIkChainWeight(std::uint32_t entityId,
                                        const std::string& rootBoneName) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end()) {
        return 0.0f;
    }
    const auto overrideIt = it->second.ikChainWeightOverrides.find(rootBoneName);
    if (overrideIt != it->second.ikChainWeightOverrides.end()) {
        return overrideIt->second;
    }
    if (it->second.hasAnimator) {
        for (const IkChain& chain : it->second.animator.ikChains) {
            if (chain.rootBoneName == rootBoneName) {
                return chain.weight;
            }
        }
    }
    return 0.0f;
}

bool AnimationSystem::GetBoneWorldPosition(std::uint32_t entityId,
                                           const std::string& boneName,
                                           Core::Vec3& outPosition) const {
    const auto it = m_states.find(entityId);
    if (it == m_states.end() || !it->second.lastSkeleton) {
        return false;
    }
    const int bone = FindBoneByName(*it->second.lastSkeleton, boneName);
    if (bone < 0 || bone >= static_cast<int>(it->second.lastBoneWorlds.size())) {
        return false;
    }
    outPosition = Mat4TranslationOf(it->second.lastBoneWorlds[bone]);
    return true;
}

void AnimationSystem::BuildIkCache(State& state, const ModelSkeleton& skeleton) const {
    State::IkCache& cache = state.ikCache;
    cache.skeleton = &skeleton;
    cache.fingerprint = SkeletonFingerprint(skeleton);
    // 骨格が変わったら視線平滑化も初期化する（モデル差し替え時に
    // 旧モデルの平滑化位置から視線が振れないようにする）。
    state.lookSmoothingInitialized = false;
    state.smoothedLookWeight = 0.0f;
    cache.hipsBone = FindBoneByName(skeleton, "Hips");
    if (cache.hipsBone < 0) {
        cache.hipsBone = FindBoneByName(skeleton, "Pelvis");
    }
    cache.chestBone = FindBoneByName(skeleton, "Chest");
    if (cache.chestBone < 0) {
        cache.chestBone = FindBoneByName(skeleton, "UpperChest");
    }
    if (cache.chestBone < 0) {
        // Mixamo命名（Spine1/Spine2）へのフォールバック。
        cache.chestBone = FindBoneByName(skeleton, "Spine2");
    }
    if (cache.chestBone < 0) {
        cache.chestBone = FindBoneByName(skeleton, "Spine1");
    }
    cache.neckBone = FindBoneByName(skeleton, "Neck");
    cache.headBone = FindBoneByName(skeleton, "Head");

    // 脚チェーンを名前パターンで検出する（左右ごと）。
    cache.legs.clear();
    const auto kindOf = [](const std::string& name) {
        const std::string text = NormalizeBoneName(name, false);
        if (text.find("twist") != std::string::npos) {
            return 0;
        }
        if (text.find("upperleg") != std::string::npos ||
            text.find("upleg") != std::string::npos ||
            text.find("thigh") != std::string::npos) {
            return 1; // 根
        }
        if (text.find("lowerleg") != std::string::npos ||
            text.find("shin") != std::string::npos ||
            text.find("calf") != std::string::npos ||
            text.find("leg") != std::string::npos) {
            return 2; // 中間（Mixamoの "LeftLeg" 等も含む。根は先に判定済み）
        }
        if (text.find("foot") != std::string::npos ||
            text.find("ankle") != std::string::npos) {
            return 3; // 先端
        }
        return 0;
    };
    const std::size_t boneCount = skeleton.bones.size();
    std::vector<std::vector<int>> children(boneCount);
    for (std::size_t i = 0; i < boneCount; ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent >= 0 && parent < static_cast<int>(boneCount)) {
            children[parent].push_back(static_cast<int>(i));
        }
    }
    // 子孫の中で最初に見つかる指定種別のボーン（浅い順）。
    const auto findDescendant = [&](int from, int kind, int side) {
        std::vector<int> stack = children[from];
        std::set<int> visited;
        while (!stack.empty()) {
            const int bone = stack.back();
            stack.pop_back();
            if (visited.count(bone) > 0) {
                continue;
            }
            visited.insert(bone);
            if (kindOf(skeleton.bones[bone].name) == kind &&
                (side == 0 || BoneSide(skeleton.bones[bone].name) == side ||
                 BoneSide(skeleton.bones[bone].name) == 0)) {
                return bone;
            }
            for (const int child : children[bone]) {
                stack.push_back(child);
            }
        }
        return -1;
    };
    for (std::size_t i = 0; i < boneCount; ++i) {
        if (kindOf(skeleton.bones[i].name) != 1) {
            continue;
        }
        const int side = BoneSide(skeleton.bones[i].name);
        const int mid = findDescendant(static_cast<int>(i), 2, side);
        if (mid < 0) {
            continue;
        }
        const int end = findDescendant(mid, 3, side);
        if (end < 0) {
            continue;
        }
        State::IkCache::LegChain leg;
        leg.root = static_cast<int>(i);
        leg.mid = mid;
        leg.end = end;
        // 足ボーンの高さ: 足とその子孫（つま先等）の最も低いバインド位置との差。
        float minY = Mat4TranslationOf(skeleton.bones[end].bindWorld).y;
        std::vector<int> stack{end};
        std::set<int> visited;
        while (!stack.empty()) {
            const int bone = stack.back();
            stack.pop_back();
            if (visited.count(bone) > 0) {
                continue;
            }
            visited.insert(bone);
            minY = std::min(minY, Mat4TranslationOf(skeleton.bones[bone].bindWorld).y);
            for (const int child : children[bone]) {
                stack.push_back(child);
            }
        }
        leg.autoOffset =
            std::max(Mat4TranslationOf(skeleton.bones[end].bindWorld).y - minY, 0.0f);
        // つま先（足の最深子孫）の位置を足ボーン空間で保持する
        // （蹴り出しでつま先が地面へめり込む分の補正に使う）。
        {
            int tip = end;
            int bestDepth = -1;
            std::vector<std::pair<int, int>> stack{{end, 0}};
            std::set<int> seen;
            while (!stack.empty()) {
                const auto [bone, depth] = stack.back();
                stack.pop_back();
                if (!seen.insert(bone).second) {
                    continue;
                }
                if (depth > bestDepth) {
                    bestDepth = depth;
                    tip = bone;
                }
                for (const int child : children[bone]) {
                    stack.push_back({child, depth + 1});
                }
            }
            leg.tipBone = tip;
            leg.tipOffsetLocal = Core::Mat4TransformPoint(
                Core::Mat4Inverse(skeleton.bones[end].bindWorld),
                Mat4TranslationOf(skeleton.bones[tip].bindWorld));
        }
        leg.legLength =
            (Mat4TranslationOf(skeleton.bones[mid].bindWorld) -
             Mat4TranslationOf(skeleton.bones[static_cast<int>(i)].bindWorld))
                .Length() +
            (Mat4TranslationOf(skeleton.bones[end].bindWorld) -
             Mat4TranslationOf(skeleton.bones[mid].bindWorld))
                .Length();
        cache.legs.push_back(leg);
    }

    // 正面方向（バインド時のモデル空間）を骨格から推定する。
    // 目の位置が最も確実で、次につま先、次に脚の左右から求める。
    // 名前は完全一致でなくパターンで探す（Mixamoの LeftToeBase や
    // VRMの LeftEye のような命名でも推定できるようにするため）。
    Core::Vec3 forward{};
    const auto horizontal = [](Core::Vec3 v) {
        v.y = 0.0f;
        return v;
    };
    if (cache.headBone >= 0) {
        int eyeL = -1;
        int eyeR = -1;
        for (std::size_t i = 0; i < boneCount; ++i) {
            if (NormalizeBoneName(skeleton.bones[i].name, false).find("eye") ==
                std::string::npos) {
                continue;
            }
            const int side = BoneSide(skeleton.bones[i].name);
            if (side > 0 && eyeL < 0) {
                eyeL = static_cast<int>(i);
            } else if (side < 0 && eyeR < 0) {
                eyeR = static_cast<int>(i);
            }
        }
        if (eyeL >= 0 && eyeR >= 0) {
            const Core::Vec3 eyeMid =
                (Mat4TranslationOf(skeleton.bones[eyeL].bindWorld) +
                 Mat4TranslationOf(skeleton.bones[eyeR].bindWorld)) *
                0.5f;
            forward =
                horizontal(eyeMid - Mat4TranslationOf(skeleton.bones[cache.headBone].bindWorld));
        }
    }
    if (forward.Length() <= 1e-4f) {
        // つま先: 検出した脚の先端（足）の子孫で "toe" を含むボーンへの方向。
        for (const State::IkCache::LegChain& leg : cache.legs) {
            std::vector<int> stack{leg.end};
            std::set<int> visited;
            int toe = -1;
            while (!stack.empty() && toe < 0) {
                const int bone = stack.back();
                stack.pop_back();
                if (visited.count(bone) > 0) {
                    continue;
                }
                visited.insert(bone);
                if (bone != leg.end &&
                    NormalizeBoneName(skeleton.bones[bone].name, false).find("toe") !=
                        std::string::npos) {
                    toe = bone;
                    break;
                }
                for (const int child : children[bone]) {
                    stack.push_back(child);
                }
            }
            if (toe >= 0) {
                forward = horizontal(Mat4TranslationOf(skeleton.bones[toe].bindWorld) -
                                     Mat4TranslationOf(skeleton.bones[leg.end].bindWorld));
                if (forward.Length() > 1e-4f) {
                    break;
                }
            }
        }
    }
    if (forward.Length() <= 1e-4f && cache.legs.size() >= 2) {
        // 脚の左右: 左脚の根から右脚の根への向きと上方向から正面を求める。
        int legL = -1;
        int legR = -1;
        for (const State::IkCache::LegChain& leg : cache.legs) {
            const int side = BoneSide(skeleton.bones[leg.root].name);
            if (side > 0 && legL < 0) {
                legL = leg.root;
            } else if (side < 0 && legR < 0) {
                legR = leg.root;
            }
        }
        if (legL >= 0 && legR >= 0) {
            const Core::Vec3 leftDir =
                (Mat4TranslationOf(skeleton.bones[legL].bindWorld) -
                 Mat4TranslationOf(skeleton.bones[legR].bindWorld))
                    .Normalized();
            forward = horizontal(Core::Vec3Cross({0.0f, 1.0f, 0.0f}, leftDir));
        }
    }
    cache.modelForward = forward.Length() > 1e-4f ? forward.Normalized()
                                                  : Core::Vec3{0.0f, 0.0f, -1.0f};
}

void AnimationSystem::ApplyIk(State& state, const AnimatorComponent& animator,
                              const Entity& entity, const ModelSkeleton& skeleton,
                              const Core::Mat4& entityWorld, const Scene* scene,
                              std::vector<BonePose>& pose) const {
    if (!scene || skeleton.bones.empty() || pose.size() != skeleton.bones.size()) {
        return;
    }
    // 有効なIKがあるか（実行時上書きを含む）。
    const bool lookAtEnabled = state.lookAtOverrideActive ? state.lookAtOverrideEnabled
                                                          : animator.lookAtEnabled;
    const std::string lookAtTargetName = state.lookAtOverrideActive
                                             ? state.lookAtTargetOverride
                                             : animator.lookAtTargetName;
    const float lookAtWeight = state.lookAtWeightOverride >= 0.0f
                                   ? state.lookAtWeightOverride
                                   : animator.lookAtWeight;
    const bool footIkEnabled = state.footIkOverride >= 0 ? state.footIkOverride == 1
                                                         : animator.footIkEnabled;
    bool hasChains = false;
    for (const IkChain& chain : animator.ikChains) {
        if (chain.enabled && !chain.targetName.empty()) {
            hasChains = true;
            break;
        }
    }
    const bool lookAtActive = lookAtEnabled && !lookAtTargetName.empty() && lookAtWeight > 0.0f;
    // 視線平滑化の途中（対象喪失後の正面復帰中）は、対象が無くても処理を続ける。
    const bool lookAtFadingOut = state.lookSmoothingInitialized &&
                                 state.smoothedLookWeight > 1e-4f;
    if (!lookAtActive && !lookAtFadingOut && !footIkEnabled && !hasChains) {
        state.ikAccumulatedTime = 0.0f;
        return;
    }
    // Update で蓄積した時間を消費する（同一フレームの2回目以降は0）。
    const float ikDt = state.ikAccumulatedTime;
    state.ikAccumulatedTime = 0.0f;
    if (state.ikCache.skeleton != &skeleton ||
        state.ikCache.fingerprint != SkeletonFingerprint(skeleton)) {
        BuildIkCache(state, skeleton);
    }
    const State::IkCache& cache = state.ikCache;
    if (!footIkEnabled) {
        // 再有効化時に古い位置から速度を測らないよう、遊脚判定の状態を捨てる。
        for (State::IkCache::LegChain& leg : state.ikCache.legs) {
            leg.hasPrevFootPosition = false;
            leg.plantWeightInitialized = false;
            leg.lockActive = false;
            leg.lockWeight = 0.0f;
        }
        state.pelvisShiftInitialized = false;
        state.pelvisShift = 0.0f;
        state.hasPrevIkEntityPosition = false;
        state.lockRootOffsetValid = false;
    }

    std::vector<Core::Mat4> worlds;
    ComputeBoneWorlds(skeleton, pose, worlds);

    // エンティティのスケールと上方向（ワールド）。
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
    const Core::Mat4 inverseEntityWorld = Core::Mat4Inverse(entityWorld);
    const Core::Vec3 entityUp =
        Core::Mat4TransformDirection(entityWorld, {0.0f, 1.0f, 0.0f}).Normalized();
    const auto boneWorldPos = [&](int bone) {
        return Core::Mat4TransformPoint(entityWorld, Mat4TranslationOf(worlds[bone]));
    };
    const auto toModelPoint = [&](Core::Vec3 worldPoint) {
        return Core::Mat4TransformPoint(inverseEntityWorld, worldPoint);
    };
    const auto toModelDirection = [&](Core::Vec3 worldDirection) {
        return Core::Mat4TransformDirection(inverseEntityWorld, worldDirection).Normalized();
    };

    // ---- 足IK（骨盤調整で頭の位置が変わるため視線IKより先に行う） ----
    if (footIkEnabled && !cache.legs.empty()) {
        struct FootTarget {
            bool hasHit = false;
            Core::Vec3 targetWorld{}; // 足ボーンの目標位置（ワールド）
            Core::Vec3 normal{0.0f, 1.0f, 0.0f};
            float delta = 0.0f; // アニメーション位置からの高さ変化
            float heightAbove = 0.0f; // 目標接地面からの足の浮き（0以上）
            float speedWeight = 1.0f; // 速度判定による接地度（0: 遊脚、1: 接地側）
            float plantTarget = 0.0f; // 平滑化前の接地ウェイト（ロック判定用）
            float weight = 0.0f; // 接地ウェイト（0: 遊脚、1: 接地）
        };
        std::vector<FootTarget> targets(cache.legs.size());
        const float rayLength = std::max(animator.footRayLength, 0.0f);
        // 閾値0でも「接地ちょうどで1」になるよう下限を設ける。
        const float plantHeight =
            std::max(animator.footPlantHeight, 0.0f) * entityScale + 1e-4f;
        const float plantSpeed =
            std::max(animator.footPlantSpeed, 0.0f) * entityScale + 1e-4f;
        // エンティティの移動速度（足の速度から差し引いて、身体に対する
        // 相対速度で遊脚判定する。InPlaceでもエンティティ移動でも同じ判定になる）。
        const Core::Vec3 entityPosition = Mat4TranslationOf(entityWorld);
        Core::Vec3 entityVelocity{};
        if (state.hasPrevIkEntityPosition && ikDt > 0.0f) {
            entityVelocity = (entityPosition - state.prevIkEntityPosition) * (1.0f / ikDt);
        }
        if (ikDt > 0.0f) {
            state.prevIkEntityPosition = entityPosition;
            state.hasPrevIkEntityPosition = true;
        }
        // キャラクターの正面（水平成分のみ）。接地中の足は身体に対して後ろへ、
        // 遊脚は前へ動くため、前進速度が遊脚の強い手がかりになる。
        Core::Vec3 entityForward =
            Core::Mat4TransformDirection(entityWorld, {0.0f, 0.0f, -1.0f});
        entityForward.y = 0.0f;
        const bool hasForward = entityForward.Length() > 1e-4f;
        if (hasForward) {
            entityForward = entityForward.Normalized();
        }
        // 第1パス: 各足の相対速度と地面までの高さを測る。
        for (std::size_t i = 0; i < cache.legs.size(); ++i) {
            State::IkCache::LegChain& leg = state.ikCache.legs[i];
            const Core::Vec3 footPos = boneWorldPos(leg.end);
            Core::Vec3 relativeVelocity{};
            if (leg.hasPrevFootPosition && ikDt > 0.0f) {
                relativeVelocity =
                    (footPos - leg.prevFootPosition) * (1.0f / ikDt) - entityVelocity;
                const float speedLimit = 20.0f * entityScale;
                relativeVelocity.x = std::clamp(relativeVelocity.x, -speedLimit, speedLimit);
                relativeVelocity.y = std::clamp(relativeVelocity.y, -speedLimit, speedLimit);
                relativeVelocity.z = std::clamp(relativeVelocity.z, -speedLimit, speedLimit);
            }
            if (ikDt > 0.0f) {
                leg.prevFootPosition = footPos;
                leg.hasPrevFootPosition = true;
            }
            const float forwardSpeed =
                hasForward ? Core::Vec3Dot(relativeVelocity, entityForward) : 0.0f;
            const float upwardSpeed = Core::Vec3Dot(relativeVelocity, entityUp);
            // 前へ速く動く足・速く上昇する足は遊脚。接地中の足は身体に対して
            // 後ろへ動くため前進速度は負になり、静止した足はどちらも0になる。
            const float swingScore =
                std::max(SmoothStep(0.0f, plantSpeed, forwardSpeed),
                         SmoothStep(plantSpeed * 0.3f, plantSpeed, upwardSpeed));
            targets[i].speedWeight = 1.0f - swingScore;
            const Core::Vec3 origin = footPos + entityUp * (rayLength * 0.5f);
            RaycastHit hit;
            // 始点を足より上に置く分だけ長く飛ばし、足から rayLength だけ
            // 下の地面まで届くようにする（footRayLength の意味と一致させる）。
            if (!scene->Raycast(origin, entityUp * -1.0f, rayLength * 1.5f, entity.id, hit)) {
                continue; // 地面が見つからない足は第3パスでウェイトを落とす
            }
            const float offset = animator.footHeightOffset > 0.0f
                                     ? animator.footHeightOffset
                                     : leg.autoOffset;
            targets[i].normal = hit.normal;
            targets[i].targetWorld = hit.point + entityUp * (offset * entityScale);
            targets[i].delta = Core::Vec3Dot(targets[i].targetWorld - footPos, entityUp);
            targets[i].heightAbove = std::max(-targets[i].delta, 0.0f);
            targets[i].hasHit = true;
        }
        // 両足とも地面から離れている間（ジャンプ・落下）は空中として扱い、
        // 足を地面へ伸ばさない。
        const float airborneHeight = std::max(plantHeight * 2.0f, 0.3f * entityScale);
        bool airborne = true;
        for (const FootTarget& target : targets) {
            if (target.hasHit && target.heightAbove <= airborneHeight) {
                airborne = false;
                break;
            }
        }
        // 骨盤調整: 遊脚でない足（速度判定で接地側）のうち低い方に合わせて
        // 骨盤を下げる（上げはしない）。段差を下る静止した足は速度が0のため
        // 骨盤を下げて接地し、歩行中の遊脚は骨盤を引きずらない。
        // 調整量は時間平滑化し、接地足の切り替わりで跳ねないようにする。
        float appliedShift = 0.0f;
        if (animator.footPelvisAdjust && cache.hipsBone >= 0) {
            float targetShift = state.pelvisShift;
            bool anyPlanted = false;
            if (!airborne) {
                for (std::size_t i = 0; i < targets.size(); ++i) {
                    const FootTarget& target = targets[i];
                    // 脚長の半分以上浮いた足は骨盤を下げない（従来の適用範囲）。
                    const float reachLimit =
                        cache.legs[i].legLength * entityScale * 0.5f;
                    if (!target.hasHit || target.heightAbove > reachLimit) {
                        continue;
                    }
                    // 接地判定の境界で骨盤目標が跳ばないよう、速度判定の
                    // 確度に応じて寄与を滑らかに増減させる。
                    const float contributorWeight =
                        SmoothStep(0.4f, 0.8f, target.speedWeight);
                    if (contributorWeight <= 0.0f) {
                        continue;
                    }
                    const float candidate = target.delta * contributorWeight;
                    targetShift = anyPlanted ? std::min(targetShift, candidate)
                                             : candidate;
                    anyPlanted = true;
                }
            } else {
                targetShift = 0.0f;
                anyPlanted = true;
            }
            if (anyPlanted) {
                targetShift = std::clamp(targetShift, -rayLength, 0.0f);
                if (!state.pelvisShiftInitialized) {
                    state.pelvisShift = targetShift;
                    state.pelvisShiftInitialized = true;
                } else if (ikDt > 0.0f) {
                    // 歩行周期の揺れを拾わないよう、骨盤はやや緩やかに追従する。
                    const float alpha = ExpSmoothingAlpha(ikDt, 0.35f);
                    state.pelvisShift += (targetShift - state.pelvisShift) * alpha;
                }
            }
            appliedShift = state.pelvisShift;
            const float shift = state.pelvisShift;
            if (shift < -1e-6f) {
                const int hips = cache.hipsBone;
                const Core::Vec3 newHipsPos = boneWorldPos(hips) + entityUp * shift;
                Core::Mat4 desiredWorld = Mat4RotationOf(worlds[hips]);
                const Core::Vec3 modelPos = toModelPoint(newHipsPos);
                desiredWorld.m[3][0] = modelPos.x;
                desiredWorld.m[3][1] = modelPos.y;
                desiredWorld.m[3][2] = modelPos.z;
                const int parent = skeleton.bones[hips].parent;
                pose[hips].local =
                    parent >= 0 && parent < static_cast<int>(worlds.size())
                        ? Core::Mat4Multiply(desiredWorld,
                                             Core::Mat4Inverse(worlds[parent]))
                        : desiredWorld;
                ComputeBoneWorlds(skeleton, pose, worlds);
            }
        }
        // 第3パス: 接地ウェイトを決める。高さは骨盤調整後の足の浮きで測るため、
        // 段差を下る足は骨盤が下がった分だけ接地しやすくなる。
        for (std::size_t i = 0; i < cache.legs.size(); ++i) {
            State::IkCache::LegChain& leg = state.ikCache.legs[i];
            float targetWeight = 0.0f;
            if (targets[i].hasHit && !airborne) {
                const float adjustedHeight =
                    std::max(targets[i].heightAbove + appliedShift, 0.0f);
                const float heightWeight =
                    1.0f - SmoothStep(0.0f, plantHeight, adjustedHeight);
                targetWeight = std::min(heightWeight, targets[i].speedWeight);
            }
            if (!leg.plantWeightInitialized) {
                leg.plantWeight = targetWeight;
                leg.plantWeightInitialized = true;
            } else if (ikDt > 0.0f) {
                // ウェイトは時間で滑らかに変化させる（急な切り替えを防ぐ）。
                const float alpha = ExpSmoothingAlpha(ikDt, 0.07f);
                leg.plantWeight += (targetWeight - leg.plantWeight) * alpha;
            }
            targets[i].weight = std::clamp(leg.plantWeight, 0.0f, 1.0f);
            targets[i].plantTarget = targetWeight;
        }
        // フットロック: 接地中の足の目標位置を地面上の一点へ固定し、
        // アニメーション側の微小な滑り（脚長比と移動速度の不一致や
        // 蹴り出し時のドラッグ）を抑える。固定点は地面の見かけの動きに
        // 合わせて移す: エンティティ移動では静止し、その場再生では
        // ルートモーションの見た目速度ぶん後ろへ流れる。
        {
            const RootMotionMode rootMode =
                state.prevRootMode >= 0 ? static_cast<RootMotionMode>(state.prevRootMode)
                                        : RootMotionMode::BoneRoot;
            // クリップのルート変位の増分から地面スクロール速度を求める
            // （その場再生では見た目の速度が0になるため、変位そのものを使う）。
            // ループ巻き戻し・クリップ切替で変位が跳ぶフレームは前回の増分で代用する。
            Core::Vec3 rootDeltaModel{};
            if (state.lockRootOffsetValid && ikDt > 0.0f) {
                rootDeltaModel = state.rootOffset - state.prevLockRootOffset;
                const float deltaLength = rootDeltaModel.Length();
                const float prevLength = state.prevLockRootDelta.Length();
                if (prevLength > 1e-6f && deltaLength > prevLength * 3.0f &&
                    Core::Vec3Dot(rootDeltaModel, state.prevLockRootDelta) < 0.0f) {
                    rootDeltaModel = state.prevLockRootDelta;
                }
                if (!IsFiniteVec3(rootDeltaModel)) {
                    rootDeltaModel = {};
                }
            }
            state.prevLockRootOffset = state.rootOffset;
            state.prevLockRootDelta = rootDeltaModel;
            state.lockRootOffsetValid = true;
            Core::Vec3 rootVelocityWorld{};
            if (ikDt > 0.0f) {
                rootVelocityWorld = Core::Mat4TransformDirection(
                    entityWorld, rootDeltaModel * (1.0f / ikDt));
            }
            Core::Vec3 lockVelocity = entityVelocity;
            if (rootMode != RootMotionMode::BoneRoot) {
                lockVelocity = entityVelocity - rootVelocityWorld;
            }
            lockVelocity =
                lockVelocity - entityUp * Core::Vec3Dot(lockVelocity, entityUp);
            for (std::size_t i = 0; i < cache.legs.size(); ++i) {
                State::IkCache::LegChain& leg = state.ikCache.legs[i];
                if (leg.lockActive && ikDt > 0.0f) {
                    leg.lockPosition = leg.lockPosition + lockVelocity * ikDt;
                }
                if (targets[i].hasHit) {
                    // 高さは現在の接地面へ追従させる（段差でも浮かない）。
                    leg.lockPosition.y = targets[i].targetWorld.y;
                }
                const float plantTarget = targets[i].plantTarget;
                if (!leg.lockActive && targets[i].hasHit && !airborne && plantTarget > 0.5f) {
                    leg.lockActive = true;
                    // 現在のIK目標位置から固定を始める（着脱時の跳ねを防ぐ。
                    // 高さは以降のフレームで接地面へ追従する）。
                    const Core::Vec3 animatedFootPos = boneWorldPos(leg.end);
                    leg.lockPosition =
                        animatedFootPos +
                        (targets[i].targetWorld - animatedFootPos) * targets[i].weight;
                } else if (leg.lockActive &&
                           (plantTarget < 0.5f || !targets[i].hasHit || airborne)) {
                    // 蹴り出しで足が離れ始めたら早めに解除する
                    // （遅れるとアニメーション位置との差が跳ねになる）。
                    leg.lockActive = false;
                }
                if (leg.lockActive) {
                    // アニメーション位置から水平に離れすぎたら解除する
                    // （向き転換などで脚が伸び切るのを防ぐ）。
                    const Core::Vec3 animatedFootPos = boneWorldPos(leg.end);
                    Core::Vec3 drift = animatedFootPos - leg.lockPosition;
                    drift = drift - entityUp * Core::Vec3Dot(drift, entityUp);
                    const float maxDrift = leg.legLength * entityScale * 0.3f;
                    if (drift.Length() > maxDrift) {
                        leg.lockActive = false;
                    }
                }
                const float lockTarget = leg.lockActive ? 1.0f : 0.0f;
                if (ikDt > 0.0f) {
                    // 固定は緩やかに、解除はやや速く効かせる。
                    const float alpha =
                        ExpSmoothingAlpha(ikDt, leg.lockActive ? 0.12f : 0.07f);
                    leg.lockWeight += (lockTarget - leg.lockWeight) * alpha;
                } else if (!leg.plantWeightInitialized) {
                    leg.lockWeight = lockTarget;
                }
                leg.lockWeight = std::clamp(leg.lockWeight, 0.0f, 1.0f);
            }
        }
        // 各脚を解く。目標位置はアニメーション位置と接地面位置を
        // 接地ウェイトでブレンドし、遊脚はアニメーションどおりに浮かせる。
        for (std::size_t i = 0; i < cache.legs.size(); ++i) {
            if (!targets[i].hasHit ||
                (targets[i].weight <= 1e-3f && cache.legs[i].lockWeight <= 1e-3f)) {
                continue;
            }
            const State::IkCache::LegChain& leg = cache.legs[i];
            const float weight = targets[i].weight;
            const Core::Vec3 animatedFootPos = boneWorldPos(leg.end);
            Core::Vec3 blendedTarget =
                animatedFootPos + (targets[i].targetWorld - animatedFootPos) * weight;
            // 蹴り出しで足が前傾するとつま先が地面へめり込むため、
            // めり込む分だけ足首目標を持ち上げる（つま先が接地面に残る）。
            if (leg.tipBone >= 0 && leg.tipBone != leg.end) {
                const Core::Vec3 tipModel =
                    Core::Mat4TransformPoint(worlds[leg.end], leg.tipOffsetLocal);
                const float tipRelY =
                    tipModel.y - Mat4TranslationOf(worlds[leg.end]).y;
                const float raise = std::max(0.0f, -leg.autoOffset - tipRelY) *
                                    entityScale *
                                    std::max(weight, targets[i].plantTarget);
                blendedTarget = blendedTarget + entityUp * raise;
            }
            // フットロック中は水平方向だけ固定点へ寄せ、接地中の滑りを止める。
            // 高さはブレンド側に任せる（蹴り出しで踵が上がる動きを妨げない。
            // 高さまで固定すると、つま先の曲がりでつま先が地面へめり込む）。
            if (leg.lockWeight > 1e-3f) {
                blendedTarget.x +=
                    (leg.lockPosition.x - blendedTarget.x) * leg.lockWeight;
                blendedTarget.z +=
                    (leg.lockPosition.z - blendedTarget.z) * leg.lockWeight;
            }
            // ポール方向: 骨盤の正面を基本に、現在の膝の膨らみを混ぜる。
            Core::Vec3 pole = cache.hipsBone >= 0
                                  ? BoneDirectionModel(skeleton, worlds, cache.hipsBone,
                                                       cache.modelForward)
                                  : cache.modelForward;
            const Core::Vec3 rootPos = Mat4TranslationOf(worlds[leg.root]);
            const Core::Vec3 midPos = Mat4TranslationOf(worlds[leg.mid]);
            const Core::Vec3 endPos = Mat4TranslationOf(worlds[leg.end]);
            const Core::Vec3 rootToEnd = endPos - rootPos;
            const float lineLength = rootToEnd.Length();
            if (lineLength > 1e-6f) {
                const Core::Vec3 dir = rootToEnd * (1.0f / lineLength);
                const Core::Vec3 kneePerp =
                    (midPos - rootPos) - dir * Core::Vec3Dot(midPos - rootPos, dir);
                if (kneePerp.Length() > 0.005f) {
                    pole = (pole + kneePerp.Normalized()).Normalized();
                }
            }
            const auto solveAndAlign = [&](const Core::Vec3& target) {
                SolveTwoBoneIk(skeleton, pose, worlds, leg.root, leg.mid, leg.end,
                               toModelPoint(target), pole, 1.0f);
                // 足首の向きを地面の法線に合わせる（ウェイトで効き具合を調整する）。
                const Core::Vec3 footUpModel =
                    BoneDirectionModel(skeleton, worlds, leg.end, {0.0f, 1.0f, 0.0f});
                const Core::Vec3 normalModel = toModelDirection(targets[i].normal);
                float applied = 0.0f;
                const Core::Quat align =
                    SwingToward(footUpModel, normalModel, kPi * weight, applied);
                if (applied > 1e-6f) {
                    ApplyModelSwing(skeleton, pose, worlds, leg.end, align);
                }
            };
            solveAndAlign(blendedTarget);
            // 向き合わせ後のつま先が地面へめり込んでいたら、足首目標を
            // 持ち上げて解き直す（事前の持ち上げ見積りが外れた場合の補正）。
            if (leg.tipBone >= 0 && leg.tipBone != leg.end) {
                const float offsetUsed = animator.footHeightOffset > 0.0f
                                             ? animator.footHeightOffset
                                             : leg.autoOffset;
                const Core::Vec3 groundPoint =
                    targets[i].targetWorld - entityUp * (offsetUsed * entityScale);
                const Core::Vec3 tipPos = boneWorldPos(leg.tipBone);
                const float penetration =
                    Core::Vec3Dot(groundPoint - tipPos, entityUp);
                if (penetration > 0.001f) {
                    blendedTarget = blendedTarget +
                                    entityUp * (penetration *
                                                std::max(weight, targets[i].plantTarget));
                    solveAndAlign(blendedTarget);
                }
            }
        }
    }

    // ---- 視線IK（胸→首→頭の順に回転を配分する） ----
    // 対象位置と実効ウェイトを指数平滑化し、対象の移動・切替・喪失に
    // 滑らかに追従する（smoothTime=0 で従来の即時追従）。
    // 最大角クランプは平滑化後の方向に対して適用される。
    // 対象解決は同名の自分自身を除外し、非有限の対象位置では正面へ戻す。
    {
        const float smoothTime = state.lookAtSmoothTimeOverride >= 0.0f
                                     ? state.lookAtSmoothTimeOverride
                                     : animator.lookAtSmoothTime;
        const float alpha = ExpSmoothingAlpha(
            ikDt, std::isfinite(smoothTime) ? std::clamp(smoothTime, 0.0f, 5.0f) : 0.15f);
        const Entity* target =
            lookAtActive ? FindIkTarget(*scene, lookAtTargetName, entity.id) : nullptr;
        float desiredWeight = 0.0f;
        bool acquiredNow = false;
        if (target) {
            const Core::Vec3 targetPosition = scene->GetWorldPosition(*target);
            if (IsFiniteVec3(targetPosition)) {
                desiredWeight = std::isfinite(lookAtWeight)
                                    ? std::clamp(lookAtWeight, 0.0f, 1.0f)
                                    : 0.0f;
                if (!state.lookSmoothingInitialized) {
                    // 初回取得時は対象位置とウェイトへ即座に合わせる
                    // （原点からの振れを防ぎ、開始直後から対象を見る）。
                    state.smoothedLookTarget = targetPosition;
                    state.lookSmoothingInitialized = true;
                    acquiredNow = true;
                } else {
                    state.smoothedLookTarget =
                        state.smoothedLookTarget +
                        (targetPosition - state.smoothedLookTarget) * alpha;
                }
            }
        }
        if (acquiredNow) {
            state.smoothedLookWeight = desiredWeight;
        } else {
            state.smoothedLookWeight += (desiredWeight - state.smoothedLookWeight) * alpha;
        }
        if (state.smoothedLookWeight <= 1e-4f) {
            // 正面へ戻り切ったら次回取得時に即座に合わせ直す。
            state.smoothedLookWeight = 0.0f;
            state.lookSmoothingInitialized = false;
        }
    }
    if (state.lookSmoothingInitialized && state.smoothedLookWeight > 1e-4f) {
        {
            const Core::Vec3 targetWorld = state.smoothedLookTarget;
            const float effectiveLookWeight = state.smoothedLookWeight;
            struct LookBone {
                int bone;
                float share;
            };
            std::vector<LookBone> chain;
            // 非有限の配分は0として扱う（NaNで予算計算が壊れないように）。
            const auto shareOf = [](float weight) {
                return std::isfinite(weight) ? std::max(weight, 0.0f) : 0.0f;
            };
            if (cache.chestBone >= 0) {
                chain.push_back({cache.chestBone, shareOf(animator.lookAtChestWeight)});
            }
            if (cache.neckBone >= 0) {
                chain.push_back({cache.neckBone, shareOf(animator.lookAtNeckWeight)});
            }
            if (cache.headBone >= 0) {
                chain.push_back({cache.headBone, shareOf(animator.lookAtHeadWeight)});
            }
            if (!chain.empty()) {
                float shareSum = 0.0f;
                for (const LookBone& item : chain) {
                    shareSum += item.share;
                }
                if (shareSum <= 0.0f) {
                    for (LookBone& item : chain) {
                        item.share = 1.0f;
                    }
                    shareSum = static_cast<float>(chain.size());
                }
                const auto forwardWorld = [&](int bone) {
                    const Core::Vec3 modelForward =
                        BoneDirectionModel(skeleton, worlds, bone, cache.modelForward);
                    return Core::Mat4TransformDirection(entityWorld, modelForward)
                        .Normalized();
                };
                const auto upWorld = [&](int bone) {
                    const Core::Vec3 modelUp =
                        BoneDirectionModel(skeleton, worlds, bone, {0.0f, 1.0f, 0.0f});
                    return Core::Mat4TransformDirection(entityWorld, modelUp).Normalized();
                };
                const int lastBone = chain.back().bone;
                const Core::Vec3 headForward = forwardWorld(lastBone);
                const Core::Vec3 desiredFromHead =
                    (targetWorld - boneWorldPos(lastBone)).Normalized();
                // 非有限の最大角は既定値へ落とす（無制限に回らないように）。
                const float maxAngleDeg = std::isfinite(animator.lookAtMaxAngle)
                                              ? animator.lookAtMaxAngle
                                              : 60.0f;
                const float maxAngle =
                    std::clamp(maxAngleDeg, 0.0f, 180.0f) * (kPi / 180.0f);
                const float clampedAngle =
                    std::min(AngleBetween(headForward, desiredFromHead), maxAngle) *
                    effectiveLookWeight;
                float turned = 0.0f;
                for (std::size_t i = 0; i < chain.size(); ++i) {
                    const int bone = chain[i].bone;
                    const Core::Vec3 forward = forwardWorld(bone);
                    const Core::Vec3 desired =
                        (targetWorld - boneWorldPos(bone)).Normalized();
                    if (desired.Length() <= 0.0f) {
                        continue;
                    }
                    const bool isLast = i + 1 == chain.size();
                    const float budget = isLast
                                             ? std::max(clampedAngle - turned, 0.0f)
                                             : (chain[i].share / shareSum) * clampedAngle;
                    float applied = 0.0f;
                    const Core::Quat swing = LookAtSwing(forward, upWorld(bone), desired,
                                                         entityUp, budget, applied);
                    if (applied <= 1e-6f) {
                        continue;
                    }
                    ApplyWorldSwing(skeleton, pose, worlds, bone, swing, entityWorld);
                    turned += applied;
                }
            }
        }
    }

    // ---- 汎用2ボーンIKチェーン ----
    for (const IkChain& chain : animator.ikChains) {
        if (!chain.enabled || chain.targetName.empty()) {
            continue;
        }
        float weight = chain.weight;
        const auto overrideIt = state.ikChainWeightOverrides.find(chain.rootBoneName);
        if (overrideIt != state.ikChainWeightOverrides.end()) {
            weight = overrideIt->second;
        }
        if (!std::isfinite(weight) || weight <= 0.0f) {
            continue;
        }
        const int root = FindBoneByName(skeleton, chain.rootBoneName);
        const int mid = FindBoneByName(skeleton, chain.midBoneName);
        const int end = FindBoneByName(skeleton, chain.endBoneName);
        if (root < 0 || mid < 0 || end < 0 || root == mid || mid == end || root == end) {
            continue;
        }
        if (!IsBoneAncestor(skeleton, mid, root) || !IsBoneAncestor(skeleton, end, mid)) {
            continue; // 親子関係がチェーンになっていない
        }
        const Entity* target = FindIkTarget(*scene, chain.targetName, entity.id);
        if (!target || !IsFiniteVec3(scene->GetWorldPosition(*target))) {
            continue;
        }
        const Core::Vec3 targetModel = toModelPoint(scene->GetWorldPosition(*target));
        // ポール方向は現在の mid 位置から推定する（退化時はモデルの正面）。
        const Core::Vec3 rootPos = Mat4TranslationOf(worlds[root]);
        const Core::Vec3 midPos = Mat4TranslationOf(worlds[mid]);
        const Core::Vec3 endPos = Mat4TranslationOf(worlds[end]);
        Core::Vec3 pole = cache.modelForward;
        const Core::Vec3 rootToEnd = endPos - rootPos;
        const float lineLength = rootToEnd.Length();
        if (lineLength > 1e-6f) {
            const Core::Vec3 dir = rootToEnd * (1.0f / lineLength);
            const Core::Vec3 perp =
                (midPos - rootPos) - dir * Core::Vec3Dot(midPos - rootPos, dir);
            if (perp.Length() > 1e-4f) {
                pole = perp.Normalized();
            }
        }
        SolveTwoBoneIk(skeleton, pose, worlds, root, mid, end, targetModel, pole, weight);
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
        boneWorlds[i] = HasUsableParent(skeleton, i)
                            ? Core::Mat4Multiply(
                                  local, boneWorlds[static_cast<std::size_t>(bone.parent)])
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
    // 蓄積分を消化できる上限にする（蓄積上限1秒＝60ステップに対応）。
    // 上限が小さいと時間倍率やヒッチでスプリングだけ遅れてしまう。
    constexpr int kMaxSpringSteps = 60;
    int steps = static_cast<int>(runtime.accumulator / kStep);
    steps = std::min(steps, kMaxSpringSteps);
    runtime.accumulator -= static_cast<float>(steps) * kStep;
    if (runtime.accumulator >= kStep) {
        runtime.accumulator = 0.0f; // 消化しきれない分は捨てて暴走を防ぐ
    }
    // バインド姿勢でのボーン間距離（モデル空間）を求めておく。
    const auto bindLength = [&](int bone) {
        if (bone < 0 || bone >= static_cast<int>(boneCount)) {
            return 0.0f;
        }
        const int parent = skeleton.bones[bone].parent;
        if (parent < 0 || parent >= static_cast<int>(boneCount)) {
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
        const bool parentUsable = HasUsableParent(skeleton, i);
        const Core::Mat4 parentWorld =
            parentUsable ? newWorlds[static_cast<std::size_t>(bone.parent)]
                         : Core::Mat4Identity();
        const int chainIndex = runtime.boneChainIndex[i];
        const Core::Mat4 animatedLocal = i < pose.size() ? pose[i].local : bone.bindLocal;
        if (chainIndex < 0 || i >= pose.size()) {
            newWorlds[i] = parentUsable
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
        if (bone.parent >= 0 &&
            bone.parent < static_cast<int>(skeleton.bones.size()) &&
            matches(skeleton.bones[bone.parent].name, nullptr)) {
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
