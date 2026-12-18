#include "AnimationClip.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>

#include "../Core/Log.h"

#include "../../third_party/ufbx/ufbx.h"

namespace MuDX::Engine {

namespace {

// ufbxの行列（3x4アフィン）をエンジンのMat4（行ベクトル方式）へ変換する。
Core::Mat4 ToMat4(const ufbx_matrix& m) {
    Core::Mat4 result{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) {
            result.m[i][j] = static_cast<float>(m.cols[i].v[j]);
        }
    }
    return result;
}

// 行列を平行移動・回転・拡大へ分解する（鏡像はX拡大の符号で吸収）。
void DecomposeMatrix(const Core::Mat4& m, Core::Vec3& outTranslation, Core::Quat& outRotation,
                     Core::Vec3& outScale) {
    outTranslation = {m.m[3][0], m.m[3][1], m.m[3][2]};
    const Core::Vec3 row0{m.m[0][0], m.m[0][1], m.m[0][2]};
    const Core::Vec3 row1{m.m[1][0], m.m[1][1], m.m[1][2]};
    const Core::Vec3 row2{m.m[2][0], m.m[2][1], m.m[2][2]};
    outScale = {row0.Length(), row1.Length(), row2.Length()};
    if (Core::Vec3Dot(row0, Core::Vec3Cross(row1, row2)) < 0.0f) {
        outScale.x = -outScale.x;
    }
    Core::Mat4 rotation = m;
    if (outScale.x != 0.0f) {
        rotation.m[0][0] /= outScale.x;
        rotation.m[0][1] /= outScale.x;
        rotation.m[0][2] /= outScale.x;
    }
    if (outScale.y != 0.0f) {
        rotation.m[1][0] /= outScale.y;
        rotation.m[1][1] /= outScale.y;
        rotation.m[1][2] /= outScale.y;
    }
    if (outScale.z != 0.0f) {
        rotation.m[2][0] /= outScale.z;
        rotation.m[2][1] /= outScale.z;
        rotation.m[2][2] /= outScale.z;
    }
    rotation.m[3][0] = rotation.m[3][1] = rotation.m[3][2] = 0.0f;
    outRotation = Core::QuatFromMat4(rotation);
}

Core::Mat4 ComposeMatrix(const Core::Vec3& translation, const Core::Quat& rotation,
                         const Core::Vec3& scale) {
    return Core::Mat4Multiply(
        Core::Mat4Multiply(Core::Mat4Scaling(scale.x, scale.y, scale.z),
                           Core::Mat4FromQuat(rotation)),
        Core::Mat4Translation(translation.x, translation.y, translation.z));
}

// 2つの行列を補間する（回転はslerp、平行移動と拡大は線形補間）。
Core::Mat4 BlendMatrices(const Core::Mat4& a, const Core::Mat4& b, float weight) {
    Core::Vec3 translationA, translationB, scaleA, scaleB;
    Core::Quat rotationA, rotationB;
    DecomposeMatrix(a, translationA, rotationA, scaleA);
    DecomposeMatrix(b, translationB, rotationB, scaleB);
    const float w = std::clamp(weight, 0.0f, 1.0f);
    const Core::Vec3 translation = {
        translationA.x + (translationB.x - translationA.x) * w,
        translationA.y + (translationB.y - translationA.y) * w,
        translationA.z + (translationB.z - translationA.z) * w,
    };
    const Core::Vec3 scale = {scaleA.x + (scaleB.x - scaleA.x) * w,
                              scaleA.y + (scaleB.y - scaleA.y) * w,
                              scaleA.z + (scaleB.z - scaleA.z) * w};
    return ComposeMatrix(translation, Core::QuatSlerp(rotationA, rotationB, w), scale);
}

// ボーン名の正規化結果。side: 0=なし、1=左、2=右。
struct CanonicalName {
    std::string base;
    int side = 0;
    bool mappable = true; // *_end などの補助ボーンは false
};

// 名前を正規化する（名前空間除去・小文字化・区切り除去・左右の分離）。
CanonicalName CanonicalizeBoneName(const std::string& name) {
    std::string text = name;
    const std::size_t colon = text.rfind(':');
    if (colon != std::string::npos) {
        text = text.substr(colon + 1);
    }
    std::vector<std::string> tokens;
    std::string current;
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            current += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!current.empty()) {
            tokens.push_back(current);
            current.clear();
        }
    }
    if (!current.empty()) {
        tokens.push_back(current);
    }

    CanonicalName result;
    std::string base;
    for (std::string token : tokens) {
        if (token == "l" || token == "left") {
            result.side = 1;
            continue;
        }
        if (token == "r" || token == "right") {
            result.side = 2;
            continue;
        }
        if (token.rfind("left", 0) == 0 && token.size() > 4) {
            result.side = 1;
            token = token.substr(4);
        } else if (token.rfind("right", 0) == 0 && token.size() > 5) {
            result.side = 2;
            token = token.substr(5);
        }
        base += token;
    }
    // Kipfelの "Proxima" 表記ゆれを吸収する。
    const std::size_t proxima = base.find("proxima");
    if (proxima != std::string::npos &&
        (proxima + 7 >= base.size() || base[proxima + 7] != 'l')) {
        base.replace(proxima, 7, "proximal");
    }
    // Kipfelの人差し指付け根は "IndexInterProxima" と名付けられているため、
    // 基節として扱えるよう "interproximal" を "proximal" へ寄せる。
    const std::size_t interProximal = base.find("interproximal");
    if (interProximal != std::string::npos) {
        base.replace(interProximal, 13, "proximal");
    }
    if (base.size() > 3 && base.compare(base.size() - 3, 3, "end") == 0) {
        result.mappable = false; // *_end 補助ボーン
    }
    result.base = base;
    return result;
}

// モーション側の正規化名 → モデル側の正規化名 の別名表。
const std::map<std::string, std::string>& BoneAliases() {
    static const std::map<std::string, std::string> aliases = {
        {"pelvis", "hips"},
        {"spine1", "chest"}, // Spine2 と合わせて Chest へ対応させる
        {"spine2", "chest"},
        {"upperchest", "chest"},
        {"arm", "upperarm"},
        {"forearm", "lowerarm"},
        {"upleg", "upperleg"},
        {"leg", "lowerleg"},
        // Foot は足首ボーン（foot/ankle）へ対応させる。足首ボーンが無い
        // モデルでは BuildRetargetMap 側で Toe へ寄せるフォールバックがある。
        {"toebase", "toe"},
        {"handthumb1", "thumbproximal"},
        {"handthumb2", "thumbintermediate"},
        {"handthumb3", "thumbdistal"},
        {"handindex1", "indexproximal"},
        {"handindex2", "indexintermediate"},
        {"handindex3", "indexdistal"},
        {"handmiddle1", "middleproximal"},
        {"handmiddle2", "middleintermediate"},
        {"handmiddle3", "middledistal"},
        {"handring1", "ringproximal"},
        {"handring2", "ringintermediate"},
        {"handring3", "ringdistal"},
        {"handpinky1", "littleproximal"},
        {"handpinky2", "littleintermediate"},
        {"handpinky3", "littledistal"},
        // Mixamoの指先（4番目）はモデル側の末節へまとめる
        // （最深ボーンのデルタを使うため、指先の曲がりも末節に乗る）。
        {"handthumb4", "thumbdistal"},
        {"handindex4", "indexdistal"},
        {"handmiddle4", "middledistal"},
        {"handring4", "ringdistal"},
        {"handpinky4", "littledistal"},
    };
    return aliases;
}

std::string CanonicalKey(const CanonicalName& name) {
    return name.base + "|" + std::to_string(name.side);
}

} // namespace

Core::Mat4 AnimationClipData::SampleWorld(const AnimationBoneTrack& track, float time) const {
    if (track.worldMatrices.empty()) {
        return Core::Mat4Identity();
    }
    // 非有限の時刻ではインデックス計算が壊れるため先頭フレームとして扱う。
    if (!std::isfinite(time)) {
        time = 0.0f;
    }
    const float frame = std::clamp(time * sampleRate, 0.0f,
                                   static_cast<float>(track.worldMatrices.size() - 1));
    const std::size_t index = static_cast<std::size_t>(frame);
    const float fraction = frame - static_cast<float>(index);
    const std::size_t next = std::min(index + 1, track.worldMatrices.size() - 1);
    if (fraction <= 0.0f || index == next) {
        return track.worldMatrices[index];
    }
    return BlendMatrices(track.worldMatrices[index], track.worldMatrices[next], fraction);
}

bool LoadMotionFbx(const std::wstring& path, MotionData& out) {
    out = MotionData{};

    std::ifstream stream{std::filesystem::path(path), std::ios::binary};
    if (!stream) {
        Core::LogError("LoadMotionFbx: file not found");
        return false;
    }
    const std::vector<char> data((std::istreambuf_iterator<char>(stream)),
                                 std::istreambuf_iterator<char>());
    if (data.empty()) {
        Core::LogError("LoadMotionFbx: empty file");
        return false;
    }

    ufbx_load_opts opts = {};
    opts.target_axes = ufbx_axes_left_handed_y_up; // モデル読み込みと揃える
    opts.target_unit_meters = 1.0f;
    ufbx_error error;
    ufbx_scene* scene = ufbx_load_memory(data.data(), data.size(), &opts, &error);
    if (scene == nullptr) {
        Core::LogError(std::string("LoadMotionFbx: ") + error.description.data);
        return false;
    }

    // ボーンノードを集める（スキンのクラスタ＋祖先。無ければ bone 属性付きノード）。
    std::vector<const ufbx_node*> boneNodes;
    {
        std::set<const ufbx_node*> collected;
        const auto addWithAncestors = [&](const ufbx_node* node) {
            for (const ufbx_node* cursor = node; cursor != nullptr; cursor = cursor->parent) {
                if (!collected.insert(cursor).second) {
                    break;
                }
                boneNodes.push_back(cursor);
            }
        };
        for (std::size_t m = 0; m < scene->meshes.count; ++m) {
            const ufbx_mesh* mesh = scene->meshes.data[m];
            if (mesh->skin_deformers.count == 0) {
                continue;
            }
            const ufbx_skin_deformer* skin = mesh->skin_deformers.data[0];
            for (std::size_t c = 0; c < skin->clusters.count; ++c) {
                addWithAncestors(skin->clusters.data[c]->bone_node);
            }
        }
        if (boneNodes.empty()) {
            for (std::size_t n = 0; n < scene->nodes.count; ++n) {
                if (scene->nodes.data[n]->bone != nullptr) {
                    addWithAncestors(scene->nodes.data[n]);
                }
            }
        }
        const auto depthOf = [](const ufbx_node* node) {
            int depth = 0;
            for (const ufbx_node* cursor = node->parent; cursor != nullptr;
                 cursor = cursor->parent) {
                ++depth;
            }
            return depth;
        };
        std::sort(boneNodes.begin(), boneNodes.end(),
                  [&](const ufbx_node* a, const ufbx_node* b) {
                      const int depthA = depthOf(a);
                      const int depthB = depthOf(b);
                      if (depthA != depthB) {
                          return depthA < depthB;
                      }
                      return a->typed_id < b->typed_id;
                  });
    }
    if (boneNodes.empty() || scene->anim_stacks.count == 0) {
        Core::LogError("LoadMotionFbx: no bones or animation stacks");
        ufbx_free_scene(scene);
        return false;
    }

    std::unordered_map<const ufbx_node*, int> boneIndexOf;
    for (const ufbx_node* node : boneNodes) {
        MotionSkeleton::Bone bone;
        bone.name.assign(node->name.data, node->name.length);
        const auto parentIt = node->parent ? boneIndexOf.find(node->parent) : boneIndexOf.end();
        bone.parent = parentIt != boneIndexOf.end() ? parentIt->second : -1;
        bone.restLocal = ToMat4(ufbx_transform_to_matrix(&node->local_transform));
        bone.restWorld = ToMat4(node->node_to_world);
        boneIndexOf[node] = static_cast<int>(out.skeleton.bones.size());
        out.skeleton.bones.push_back(std::move(bone));
    }

    // アニメーションスタックを30fpsでサンプリングし、FKでワールド行列化して保持する。
    // ローカル行列は ufbx_transform_to_matrix(evaluate_transform) で得られ、
    // FK結果が ufbx_evaluate_scene の node_to_world と一致することを確認済み。
    constexpr float kSampleRate = 30.0f;
    for (std::size_t s = 0; s < scene->anim_stacks.count; ++s) {
        const ufbx_anim_stack* stack = scene->anim_stacks.data[s];
        const double duration = stack->time_end - stack->time_begin;
        // 異常な時間範囲（非有限・巨大）では確保が破綻するためクリップごと飛ばす。
        const int frameCount =
            ComputeClipFrameCount(duration, kSampleRate, boneNodes.size());
        if (frameCount <= 0) {
            Core::LogError("LoadMotionFbx: clip skipped (invalid or too long duration)");
            continue;
        }
        AnimationClipData clip;
        clip.name.assign(stack->name.data, stack->name.length);
        if (clip.name.empty()) {
            clip.name = "Clip " + std::to_string(s);
        }
        clip.duration = static_cast<float>(duration);
        clip.sampleRate = kSampleRate;
        clip.tracks.resize(boneNodes.size());
        for (std::size_t b = 0; b < boneNodes.size(); ++b) {
            clip.tracks[b].bone = static_cast<int>(b);
            clip.tracks[b].worldMatrices.reserve(frameCount);
        }
        std::vector<Core::Mat4> worlds(boneNodes.size());
        for (int frame = 0; frame < frameCount; ++frame) {
            const double time =
                stack->time_begin + std::min(duration, frame / static_cast<double>(kSampleRate));
            for (std::size_t b = 0; b < boneNodes.size(); ++b) {
                const ufbx_transform transform =
                    ufbx_evaluate_transform(stack->anim, boneNodes[b], time);
                const Core::Mat4 local = ToMat4(ufbx_transform_to_matrix(&transform));
                const int parent = out.skeleton.bones[b].parent;
                worlds[b] = parent >= 0 ? Core::Mat4Multiply(local, worlds[parent]) : local;
                clip.tracks[b].worldMatrices.push_back(worlds[b]);
            }
        }
        out.clips.push_back(std::move(clip));
    }

    Core::LogInfo("LoadMotionFbx: " + std::to_string(out.skeleton.bones.size()) + " bones, " +
                  std::to_string(out.clips.size()) + " clips");
    ufbx_free_scene(scene);
    return !out.clips.empty();
}

RetargetMap BuildRetargetMap(const ModelSkeleton& model, const MotionSkeleton& motion) {
    RetargetMap result;

    std::map<std::string, int> modelByKey;
    std::vector<CanonicalName> modelCanonical(model.bones.size());
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        modelCanonical[i] = CanonicalizeBoneName(model.bones[i].name);
        if (modelCanonical[i].mappable) {
            modelByKey.emplace(CanonicalKey(modelCanonical[i]), static_cast<int>(i));
        }
    }

    std::map<int, std::size_t> entryIndexOf;
    int motionHips = -1;
    int modelHips = -1;
    for (std::size_t m = 0; m < motion.bones.size(); ++m) {
        CanonicalName canonical = CanonicalizeBoneName(motion.bones[m].name);
        if (!canonical.mappable) {
            continue;
        }
        const auto aliasIt = BoneAliases().find(canonical.base);
        if (aliasIt != BoneAliases().end()) {
            canonical.base = aliasIt->second;
        }
        // 足首（foot）とつま先（toe）は、モデル側にどちらかしか無い場合に
        // もう一方へ寄せる（足首ボーンの無いモデルでは Foot が Toe の役割を担う）。
        if ((canonical.base == "foot" || canonical.base == "toe") &&
            modelByKey.find(CanonicalKey(canonical)) == modelByKey.end()) {
            CanonicalName fallback = canonical;
            fallback.base = canonical.base == "foot" ? "toe" : "foot";
            if (modelByKey.find(CanonicalKey(fallback)) != modelByKey.end()) {
                canonical = fallback;
            }
        }
        const auto modelIt = modelByKey.find(CanonicalKey(canonical));
        if (modelIt == modelByKey.end()) {
            continue;
        }
        const int modelBone = modelIt->second;
        auto entryIt = entryIndexOf.find(modelBone);
        if (entryIt == entryIndexOf.end()) {
            RetargetEntry entry;
            entry.modelBone = modelBone;
            entry.isRoot = modelCanonical[modelBone].base == "hips";
            entryIndexOf[modelBone] = result.entries.size();
            result.entries.push_back(std::move(entry));
            entryIt = entryIndexOf.find(modelBone);
        }
        result.entries[entryIt->second].motionBones.push_back(static_cast<int>(m));
        if (result.entries[entryIt->second].isRoot && motionHips < 0) {
            motionHips = static_cast<int>(m);
            modelHips = modelBone;
        }
    }
    std::sort(result.entries.begin(), result.entries.end(),
              [](const RetargetEntry& a, const RetargetEntry& b) {
                  return a.modelBone < b.modelBone;
              });
    result.mappedCount = static_cast<int>(result.entries.size());

    if (motionHips >= 0 && modelHips >= 0) {
        const float modelHeight = model.bones[modelHips].bindWorld.m[3][1];
        const float motionHeight = motion.bones[motionHips].restWorld.m[3][1];
        // 非有限の高さ比でルート変位全体が壊れないよう検証する。
        if (std::isfinite(modelHeight) && std::isfinite(motionHeight) &&
            motionHeight > 0.01f && modelHeight > 0.01f) {
            result.rootHeightRatio = modelHeight / motionHeight;
        }
    }
    Core::LogInfo("Retarget: mapped " + std::to_string(result.mappedCount) + " of " +
                  std::to_string(model.bones.size()) + " model bones");
    return result;
}

void EvaluateRestPose(const ModelSkeleton& model, std::vector<BonePose>& outPoses) {
    outPoses.assign(model.bones.size(), BonePose{});
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        outPoses[i].local = model.bones[i].bindLocal;
    }
}

void EvaluateRetargetedPose(const ModelSkeleton& model, const MotionData& motion,
                            const RetargetMap& map, const AnimationClipData& clip, float time,
                            std::vector<BonePose>& outPoses) {
    EvaluateRestPose(model, outPoses);

    std::unordered_map<int, const AnimationBoneTrack*> trackOf;
    for (const AnimationBoneTrack& track : clip.tracks) {
        trackOf[track.bone] = &track;
    }

    // モデル側のワールド行列を親→子の順に求める。
    std::vector<Core::Mat4> worlds(model.bones.size());

    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        const ModelBone& bone = model.bones[i];
        // 親は自分より前にある前提（壊れた骨格でも範囲外を読まない）。
        const bool parentUsable =
            bone.parent >= 0 && static_cast<std::size_t>(bone.parent) < i;
        const RetargetEntry* entry = map.Find(static_cast<int>(i));
        if (entry == nullptr || entry->motionBones.empty()) {
            // 対応付け無し: レストのローカルで親に追従する。
            worlds[i] = parentUsable
                            ? Core::Mat4Multiply(bone.bindLocal,
                                                 worlds[static_cast<std::size_t>(bone.parent)])
                            : bone.bindLocal;
            continue;
        }

        // 最も深いモーションボーンのワールドデルタを使う
        // （親側のモーションもワールド行列に含まれている）。
        const int motionBone = entry->motionBones.back();
        if (motionBone < 0 ||
            motionBone >= static_cast<int>(motion.skeleton.bones.size())) {
            worlds[i] = parentUsable
                            ? Core::Mat4Multiply(bone.bindLocal,
                                                 worlds[static_cast<std::size_t>(bone.parent)])
                            : bone.bindLocal;
            continue;
        }
        const MotionSkeleton::Bone& motionBoneData = motion.skeleton.bones[motionBone];
        Core::Mat4 motionWorld = motionBoneData.restWorld;
        const auto trackIt = trackOf.find(motionBone);
        if (trackIt != trackOf.end()) {
            motionWorld = clip.SampleWorld(*trackIt->second, time);
        }
        // ワールドデルタ D = レストワールドの逆 × 現在のワールド。
        const Core::Mat4 delta =
            Core::Mat4Multiply(Core::Mat4Inverse(motionBoneData.restWorld), motionWorld);

        if (entry->isRoot) {
            // ルートは平行移動も腰の高さ比でスケールして転送する。
            Core::Mat4 scaledDelta = delta;
            scaledDelta.m[3][0] *= map.rootHeightRatio;
            scaledDelta.m[3][1] *= map.rootHeightRatio;
            scaledDelta.m[3][2] *= map.rootHeightRatio;
            worlds[i] = Core::Mat4Multiply(bone.bindWorld, scaledDelta);
            outPoses[i].local =
                parentUsable
                    ? Core::Mat4Multiply(
                          worlds[i],
                          Core::Mat4Inverse(worlds[static_cast<std::size_t>(bone.parent)]))
                    : worlds[i];
            continue;
        }

        // 非ルートは回転デルタだけを転送し、原点は親チェーン（FK）で決める。
        // 回転デルタはクォータニオンへ分解せず行列のまま適用する。
        // 左手系変換で鏡像（行列式-1）を含むバインド行列では、鏡像を
        // 拡大の符号へ吸収して取り出した回転同士を合成しても正しい
        // ワールド回転にならず、肩のようにレスト回転の大きいボーンで
        // デルタが大きく壊れるため（実測: 20°のデルタが176°になった）。
        Core::Mat4 deltaRotation = delta;
        deltaRotation.m[3][0] = deltaRotation.m[3][1] = deltaRotation.m[3][2] = 0.0f;
        for (int row = 0; row < 3; ++row) {
            const Core::Vec3 axis{deltaRotation.m[row][0], deltaRotation.m[row][1],
                                  deltaRotation.m[row][2]};
            const float length = axis.Length();
            if (length > 1e-8f && std::isfinite(length)) {
                deltaRotation.m[row][0] /= length;
                deltaRotation.m[row][1] /= length;
                deltaRotation.m[row][2] /= length;
            }
        }
        // レストと現在の鏡像が一致しない等の理由でデルタに鏡像が残る場合は、
        // X行を反転して真の回転にする（スケールは転送しない）。
        {
            const Core::Vec3 row0{deltaRotation.m[0][0], deltaRotation.m[0][1],
                                  deltaRotation.m[0][2]};
            const Core::Vec3 row1{deltaRotation.m[1][0], deltaRotation.m[1][1],
                                  deltaRotation.m[1][2]};
            const Core::Vec3 row2{deltaRotation.m[2][0], deltaRotation.m[2][1],
                                  deltaRotation.m[2][2]};
            if (Core::Vec3Dot(row0, Core::Vec3Cross(row1, row2)) < 0.0f) {
                deltaRotation.m[0][0] = -deltaRotation.m[0][0];
                deltaRotation.m[0][1] = -deltaRotation.m[0][1];
                deltaRotation.m[0][2] = -deltaRotation.m[0][2];
            }
        }
        Core::Mat4 desiredWorld = Core::Mat4Multiply(bone.bindWorld, deltaRotation);
        const Core::Vec3 bindTranslation{bone.bindLocal.m[3][0], bone.bindLocal.m[3][1],
                                         bone.bindLocal.m[3][2]};
        const Core::Vec3 position =
            parentUsable
                ? Core::Mat4TransformPoint(worlds[static_cast<std::size_t>(bone.parent)],
                                           bindTranslation)
                : bindTranslation;
        desiredWorld.m[3][0] = position.x;
        desiredWorld.m[3][1] = position.y;
        desiredWorld.m[3][2] = position.z;
        worlds[i] = desiredWorld;
        outPoses[i].local =
            parentUsable
                ? Core::Mat4Multiply(
                      desiredWorld,
                      Core::Mat4Inverse(worlds[static_cast<std::size_t>(bone.parent)]))
                : desiredWorld;
    }
}

bool EvaluateRootPosition(const ModelSkeleton& model, const MotionData& motion,
                          const RetargetMap& map, const AnimationClipData& clip, float time,
                          Core::Vec3& outPosition, int& outModelBone) {
    outModelBone = -1;
    const RetargetEntry* rootEntry = nullptr;
    for (const RetargetEntry& entry : map.entries) {
        if (entry.isRoot && !entry.motionBones.empty()) {
            rootEntry = &entry;
            break;
        }
    }
    if (!rootEntry || rootEntry->modelBone < 0 ||
        rootEntry->modelBone >= static_cast<int>(model.bones.size())) {
        return false;
    }
    outModelBone = rootEntry->modelBone;
    const int motionBone = rootEntry->motionBones.back();
    if (motionBone < 0 || motionBone >= static_cast<int>(motion.skeleton.bones.size())) {
        outModelBone = -1;
        return false;
    }
    const MotionSkeleton::Bone& motionBoneData = motion.skeleton.bones[motionBone];
    Core::Mat4 motionWorld = motionBoneData.restWorld;
    for (const AnimationBoneTrack& track : clip.tracks) {
        if (track.bone == motionBone) {
            motionWorld = clip.SampleWorld(track, time);
            break;
        }
    }
    // EvaluateRetargetedPose のルート処理と同じデルタ転送でワールド位置を求める。
    const Core::Mat4 delta =
        Core::Mat4Multiply(Core::Mat4Inverse(motionBoneData.restWorld), motionWorld);
    Core::Mat4 scaledDelta = delta;
    scaledDelta.m[3][0] *= map.rootHeightRatio;
    scaledDelta.m[3][1] *= map.rootHeightRatio;
    scaledDelta.m[3][2] *= map.rootHeightRatio;
    const Core::Mat4 world =
        Core::Mat4Multiply(model.bones[outModelBone].bindWorld, scaledDelta);
    outPosition = {world.m[3][0], world.m[3][1], world.m[3][2]};
    // 非有限のルート位置はルートモーション無効として扱う
    // （NaNがポーズやエンティティ位置へ伝播するのを防ぐ）。
    if (!std::isfinite(outPosition.x) || !std::isfinite(outPosition.y) ||
        !std::isfinite(outPosition.z) || !std::isfinite(map.rootHeightRatio)) {
        outModelBone = -1;
        return false;
    }
    return true;
}

void BlendPoses(const std::vector<BonePose>& a, const std::vector<BonePose>& b, float weight,
                std::vector<BonePose>& out) {
    const std::size_t count = std::min(a.size(), b.size());
    out.assign(count, BonePose{});
    for (std::size_t i = 0; i < count; ++i) {
        out[i].local = BlendMatrices(a[i].local, b[i].local, weight);
    }
}

} // namespace MuDX::Engine
