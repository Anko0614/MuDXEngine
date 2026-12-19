#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "EditorTooltips.h"
#include "imgui.h"

#include "../Engine/IblMath.h"
#include "../Engine/LightMath.h"
#include "../Engine/MeshStatsInfo.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// シーンの統計表示（Scene Statsパネル）の基盤。
// エンティティ・コンポーネント・メッシュ・テクスチャの集計は読み取り専用で、
// シーンを変更しない。メッシュとテクスチャの実情報は SceneRenderer から
// 解決関数経由で受け取る（集計ロジック自体はD3D非依存でテストできる）。

// 重いエンティティ上位リストの1件（三角形数の多い順）。
struct SceneStatsHeavyEntity {
    std::uint32_t entityId = 0;
    std::string name;
    std::string meshLabel;
    std::uint64_t triangleCount = 0;
    std::uint64_t vertexCount = 0;
};

// シーン統計の集計結果。
struct SceneStats {
    std::uint32_t entityCount = 0;
    std::uint32_t rootCount = 0;           // 親を持たないエンティティ数
    std::uint32_t prefabInstanceCount = 0; // プレハブリンクを持つルート数

    // コンポーネント種別ごとの個数（表示順に並べたもの）。
    std::vector<std::pair<std::string, std::uint32_t>> componentCounts;
    std::uint32_t lightCount = 0;
    std::uint32_t directionalLightCount = 0;
    std::uint32_t pointLightCount = 0;
    std::uint32_t spotLightCount = 0;
    std::uint32_t shadowLightCount = 0; // 影を描くライト数（上限適用後）
    std::uint32_t particleEmitterCount = 0;
    std::uint32_t scriptCount = 0;
    std::uint32_t audioSourceCount = 0;

    // メッシュ（MeshRendererを持つエンティティが対象）。
    std::uint32_t meshInstanceCount = 0;   // 配置されているメッシュ数
    std::uint32_t uniqueMeshCount = 0;     // ユニークなメッシュ数
    std::uint32_t unresolvedMeshCount = 0; // 読み込めず代替で数えたメッシュ数（ユニーク単位）
    std::uint64_t totalVertexCount = 0;    // 全インスタンス分
    std::uint64_t totalTriangleCount = 0;
    std::uint64_t uniqueVertexCount = 0;   // ユニークメッシュ分
    std::uint64_t uniqueTriangleCount = 0;

    // テクスチャ（ユニーク単位。メモリ量は推定値）。
    std::uint32_t uniqueTextureCount = 0;
    std::uint32_t unresolvedTextureCount = 0; // 寸法が取得できなかったもの
    std::uint64_t estimatedTextureBytes = 0;

    std::vector<SceneStatsHeavyEntity> heavyEntities; // 三角形数の多い順
};

// エンティティのメッシュ情報を解決する（MeshRendererが無い場合は false）。
using SceneStatsMeshResolver =
    std::function<bool(const Engine::Entity&, Engine::MeshStatsInfo&)>;
// テクスチャの読み込み経路の種別（キャッシュと読み込み方法が異なる）。
enum class SceneStatsTextureKind {
    Linear, // スプライト等の2Dテクスチャ
    Model,  // モデル用sRGBテクスチャ
    Sky,    // スカイボックス用パノラマ画像（縮小読み込み）
};
// テクスチャパスの情報を解決する。
// 参照を返せた場合は true（読み込み失敗でも resolved=false の参照を返す）。
using SceneStatsTextureResolver = std::function<bool(
    const std::string& path, SceneStatsTextureKind kind, Engine::MeshTextureStatsRef&)>;
// フォントのグリフアトラスの情報を解決する（空パスはOS標準フォント）。
// 参照を返せた場合は true（読み込み失敗でも resolved=false の参照を返す）。
using SceneStatsFontResolver =
    std::function<bool(const std::string& fontPath, Engine::MeshTextureStatsRef&)>;

// 組み込みプリミティブメッシュの頂点・三角形数
// （SceneRenderer の生成コードと一致させること）。
inline Engine::MeshStatsInfo PrimitiveMeshStatsInfo(Engine::MeshType type) {
    Engine::MeshStatsInfo info;
    switch (type) {
    case Engine::MeshType::Cube:
        info.meshKey = "primitive:Cube";
        info.label = "Cube";
        info.vertexCount = 24;
        info.triangleCount = 12;
        break;
    case Engine::MeshType::Plane:
        info.meshKey = "primitive:Plane";
        info.label = "Plane";
        info.vertexCount = 4;
        info.triangleCount = 2;
        break;
    case Engine::MeshType::Cylinder:
        info.meshKey = "primitive:Cylinder";
        info.label = "Cylinder";
        info.vertexCount = 200; // 20分割 × (側面4 + 上面3 + 底面3)
        info.triangleCount = 80;
        break;
    case Engine::MeshType::Sphere:
        info.meshKey = "primitive:Sphere";
        info.label = "Sphere";
        info.vertexCount = 768; // 緯度12 × 経度16 × 4
        info.triangleCount = 384;
        break;
    case Engine::MeshType::Custom:
        info.meshKey = "primitive:Cube";
        info.label = "Cube";
        info.vertexCount = 24;
        info.triangleCount = 12;
        info.resolved = false;
        break;
    }
    return info;
}

// シーン統計を集計する。topCount は重いエンティティ上位リストの件数。
// fontResolver はテキストのフォントアトラス用（省略時は数えない）。
inline SceneStats ComputeSceneStats(const Engine::Scene& scene,
                                    const SceneStatsMeshResolver& meshResolver,
                                    const SceneStatsTextureResolver& textureResolver,
                                    std::size_t topCount = 8,
                                    const SceneStatsFontResolver& fontResolver = nullptr) {
    SceneStats stats;
    std::uint32_t meshRendererCount = 0;
    std::uint32_t spriteRendererCount = 0;
    std::uint32_t textRendererCount = 0;
    std::uint32_t cameraCount = 0;
    std::uint32_t rotatorCount = 0;
    std::uint32_t colliderCount = 0;
    std::uint32_t rigidbodyCount = 0;
    std::uint32_t animatorCount = 0;
    std::uint32_t uiElementCount = 0;

    // ユニークメッシュ（キー→情報）とユニークテクスチャ（キー→参照）。
    std::map<std::string, Engine::MeshStatsInfo> uniqueMeshes;
    std::map<std::string, Engine::MeshTextureStatsRef> uniqueTextures;
    const auto addTextureRef = [&uniqueTextures](const Engine::MeshTextureStatsRef& ref) {
        if (ref.key.empty()) {
            return;
        }
        const auto it = uniqueTextures.find(ref.key);
        if (it == uniqueTextures.end()) {
            uniqueTextures.emplace(ref.key, ref);
        } else if (!it->second.resolved && ref.resolved) {
            it->second = ref; // 解決できた情報で上書きする
        }
    };
    const auto addTexturePath = [&](const std::string& path, SceneStatsTextureKind kind) {
        if (path.empty() || !textureResolver) {
            return;
        }
        Engine::MeshTextureStatsRef ref;
        if (textureResolver(path, kind, ref)) {
            addTextureRef(ref);
        }
    };

    std::vector<SceneStatsHeavyEntity> heavy;
    // スカイボックスのパノラマ画像（縮小読み込みした実テクスチャで数える）。
    // 背景OFFでも環境光IBLの源として読み込まれるため、その場合も数える。
    // 強さの判定は描画側と同じくクランプ後の値で行う（生の NaN は
    // >0 が偽になるが、描画側は既定値 1.0 へ寄せて IBL を使う）。
    Engine::IblSettings clampedIbl = scene.ibl;
    Engine::ClampIblSettings(clampedIbl);
    if (scene.sky.useTexture &&
        (scene.sky.enabled || (clampedIbl.enabled && clampedIbl.intensity > 0.0f))) {
        addTexturePath(scene.sky.texturePath, SceneStatsTextureKind::Sky);
    }
    for (const Engine::Entity& entity : scene.GetEntities()) {
        ++stats.entityCount;
        if (entity.parentId == 0) {
            ++stats.rootCount;
        }
        if (!entity.prefabPath.empty()) {
            ++stats.prefabInstanceCount;
        }
        if (entity.spriteRenderer) {
            ++spriteRendererCount;
            addTexturePath(entity.spriteRenderer->texturePath, SceneStatsTextureKind::Linear);
        }
        if (entity.textRenderer) {
            ++textRendererCount;
            // フォントアトラスは文字がある場合にだけ確保されるため、
            // 空テキストのエンティティでは数えない。
            if (fontResolver && !entity.textRenderer->text.empty()) {
                Engine::MeshTextureStatsRef ref;
                if (fontResolver(entity.textRenderer->fontPath, ref)) {
                    addTextureRef(ref);
                }
            }
        }
        if (entity.light) {
            ++stats.lightCount;
            switch (entity.light->type) {
            case Engine::LightType::Directional: ++stats.directionalLightCount; break;
            case Engine::LightType::Point: ++stats.pointLightCount; break;
            case Engine::LightType::Spot: ++stats.spotLightCount; break;
            }
        }
        if (entity.camera) {
            ++cameraCount;
        }
        if (entity.rotator) {
            ++rotatorCount;
        }
        if (entity.collider) {
            ++colliderCount;
        }
        if (entity.rigidbody) {
            ++rigidbodyCount;
        }
        if (entity.script) {
            ++stats.scriptCount;
        }
        if (entity.audioSource) {
            ++stats.audioSourceCount;
        }
        if (entity.particleEmitter) {
            ++stats.particleEmitterCount;
            addTexturePath(entity.particleEmitter->texturePath, SceneStatsTextureKind::Linear);
        }
        if (entity.animator) {
            ++animatorCount;
        }
        if (entity.uiElement) {
            ++uiElementCount;
            addTexturePath(entity.uiElement->texturePath, SceneStatsTextureKind::Linear);
            // フォントアトラスは文字がある場合にだけ確保されるため、
            // 空テキストの要素では数えない（TextRendererと同じ扱い）。
            if (fontResolver && !entity.uiElement->text.empty()) {
                Engine::MeshTextureStatsRef ref;
                if (fontResolver(entity.uiElement->fontPath, ref)) {
                    addTextureRef(ref);
                }
            }
        }
        if (!entity.meshRenderer) {
            continue;
        }
        ++meshRendererCount;
        ++stats.meshInstanceCount;
        Engine::MeshStatsInfo info;
        const bool resolved =
            meshResolver && meshResolver(entity, info);
        if (!resolved) {
            // プリミティブは解決関数なしでも数値が分かる。Customだけ未解決とする。
            info = PrimitiveMeshStatsInfo(entity.meshRenderer->mesh);
            if (entity.meshRenderer->mesh == Engine::MeshType::Custom) {
                info.meshKey = "model:" + entity.meshRenderer->modelPath;
                info.label = entity.meshRenderer->modelPath;
                info.resolved = false;
            }
        }
        stats.totalVertexCount += info.vertexCount;
        stats.totalTriangleCount += info.triangleCount;
        if (uniqueMeshes.find(info.meshKey) == uniqueMeshes.end()) {
            uniqueMeshes.emplace(info.meshKey, info);
        }
        for (const Engine::MeshTextureStatsRef& ref : info.textures) {
            addTextureRef(ref);
        }
        heavy.push_back(SceneStatsHeavyEntity{entity.id, entity.name, info.label,
                                              info.triangleCount, info.vertexCount});
    }

    // 影を描くライトは描画側と同じ選択（方向性1灯＋スポット4灯＋ポイント4灯）で決まる。
    {
        std::vector<Engine::ShadowCandidate> candidates;
        for (const Engine::Entity& entity : scene.GetEntities()) {
            if (entity.light) {
                const Engine::LightComponent light =
                    Engine::SanitizeLightComponent(*entity.light);
                candidates.push_back(Engine::ShadowCandidate{
                    entity.id, light.type, light.castShadow, light.shadowStrength,
                    Engine::LightImportance(light)});
            }
        }
        const Engine::ShadowSelection selection = Engine::SelectShadowLights(candidates);
        stats.shadowLightCount =
            (selection.hasDirectional ? 1u : 0u) +
            static_cast<std::uint32_t>(selection.spotIndexByEntity.size()) +
            static_cast<std::uint32_t>(selection.pointIndexByEntity.size());
    }

    stats.uniqueMeshCount = static_cast<std::uint32_t>(uniqueMeshes.size());
    for (const auto& [key, info] : uniqueMeshes) {
        (void)key;
        stats.uniqueVertexCount += info.vertexCount;
        stats.uniqueTriangleCount += info.triangleCount;
        if (!info.resolved) {
            ++stats.unresolvedMeshCount;
        }
    }
    stats.uniqueTextureCount = static_cast<std::uint32_t>(uniqueTextures.size());
    for (const auto& [key, ref] : uniqueTextures) {
        (void)key;
        if (ref.resolved) {
            stats.estimatedTextureBytes +=
                Engine::EstimateTextureBytes(ref.width, ref.height);
        } else {
            ++stats.unresolvedTextureCount;
        }
    }

    // 三角形数の多い順（同数なら名前・ID順で安定させる）。
    std::sort(heavy.begin(), heavy.end(),
              [](const SceneStatsHeavyEntity& a, const SceneStatsHeavyEntity& b) {
                  if (a.triangleCount != b.triangleCount) {
                      return a.triangleCount > b.triangleCount;
                  }
                  if (a.name != b.name) {
                      return a.name < b.name;
                  }
                  return a.entityId < b.entityId;
              });
    if (heavy.size() > topCount) {
        heavy.resize(topCount);
    }
    stats.heavyEntities = std::move(heavy);

    stats.componentCounts = {
        {"Mesh Renderer", meshRendererCount},
        {"Sprite Renderer", spriteRendererCount},
        {"Text Renderer", textRendererCount},
        {"Light", stats.lightCount},
        {"Camera", cameraCount},
        {"Rotator", rotatorCount},
        {"Collider", colliderCount},
        {"Rigidbody", rigidbodyCount},
        {"Script", stats.scriptCount},
        {"Audio Source", stats.audioSourceCount},
        {"Particle Emitter", stats.particleEmitterCount},
        {"Animator", animatorCount},
        {"UI Element", uiElementCount},
    };
    return stats;
}

// 統計に影響するシーン内容の指紋（変更検知用）。
// エンティティ構成・コンポーネント有無・メッシュ/テクスチャのパス・
// 影の有効無効・名前だけを混ぜる。Transform等の値変更では変わらないため、
// Play中の物理移動で再計算が走らない。
inline std::uint64_t SceneStatsFingerprint(const Engine::Scene& scene) {
    std::uint64_t hash = 1469598103934665603ull; // FNV-1a 64bit の初期値
    const auto mix = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    const auto mixString = [&mix](const std::string& text) {
        mix(static_cast<std::uint64_t>(text.size()));
        for (const unsigned char c : text) {
            mix(static_cast<std::uint64_t>(c));
        }
    };
    mix(static_cast<std::uint64_t>(scene.GetEntities().size()));
    // スカイボックスのパノラマ画像はテクスチャ推定に効く。
    mix(scene.sky.enabled ? 1u : 0u);
    mix(scene.sky.useTexture ? 1u : 0u);
    mixString(scene.sky.texturePath);
    // 環境光IBLの有効・強さ0かどうかもパノラマ読み込みの有無に効く。
    // 強さは集計側と同じくクランプ後の値で判定する（NaN 強さでは
    // 集計は数えるのに指紋が変わらず再計算が走らない、というずれを防ぐ）。
    Engine::IblSettings clampedIbl = scene.ibl;
    Engine::ClampIblSettings(clampedIbl);
    mix(clampedIbl.enabled ? 1u : 0u);
    mix(clampedIbl.intensity > 0.0f ? 1u : 0u);
    for (const Engine::Entity& entity : scene.GetEntities()) {
        mix(static_cast<std::uint64_t>(entity.id));
        mix(static_cast<std::uint64_t>(entity.parentId));
        mixString(entity.name);
        mixString(entity.prefabPath);
        std::uint64_t flags = 0;
        if (entity.meshRenderer) flags |= 1ull << 0;
        if (entity.spriteRenderer) flags |= 1ull << 1;
        if (entity.textRenderer) flags |= 1ull << 2;
        if (entity.light) flags |= 1ull << 3;
        if (entity.camera) flags |= 1ull << 4;
        if (entity.rotator) flags |= 1ull << 5;
        if (entity.collider) flags |= 1ull << 6;
        if (entity.rigidbody) flags |= 1ull << 7;
        if (entity.script) flags |= 1ull << 8;
        if (entity.audioSource) flags |= 1ull << 9;
        if (entity.particleEmitter) flags |= 1ull << 10;
        if (entity.animator) flags |= 1ull << 11;
        if (entity.uiElement) flags |= 1ull << 12;
        mix(flags);
        if (entity.meshRenderer) {
            mix(static_cast<std::uint64_t>(entity.meshRenderer->mesh));
            mix(entity.meshRenderer->checkerTexture ? 1u : 0u);
            mixString(entity.meshRenderer->modelPath);
            mixString(entity.meshRenderer->texturePath);
            // マテリアル関係のテクスチャ解決に効くパスも混ぜる
            // （マテリアルの内容変更はレンダラーの世代番号で検知する）。
            mixString(entity.meshRenderer->emissiveTexturePath);
            mixString(entity.meshRenderer->normalTexturePath);
            mixString(entity.meshRenderer->roughnessTexturePath);
            mixString(entity.meshRenderer->metallicTexturePath);
            mixString(entity.meshRenderer->ambientOcclusionTexturePath);
            mixString(entity.meshRenderer->materialPath);
        }
        if (entity.spriteRenderer) {
            mixString(entity.spriteRenderer->texturePath);
        }
        if (entity.textRenderer) {
            // フォントアトラスの有無・種類がテクスチャ推定に効く。
            mixString(entity.textRenderer->fontPath);
            mix(entity.textRenderer->text.empty() ? 0u : 1u);
        }
        if (entity.particleEmitter) {
            mixString(entity.particleEmitter->texturePath);
        }
        if (entity.uiElement) {
            mixString(entity.uiElement->texturePath);
            mixString(entity.uiElement->fontPath);
            mix(entity.uiElement->text.empty() ? 0u : 1u);
        }
        if (entity.light) {
            mix(entity.light->castShadow ? 1u : 0u);
            mix(entity.light->shadowStrength > 0.0f ? 1u : 0u);
            mix(static_cast<std::uint32_t>(entity.light->type));
            std::uint32_t rangeBits = 0;
            std::memcpy(&rangeBits, &entity.light->range, sizeof(rangeBits));
            mix(rangeBits);
            std::uint32_t intensityBits = 0;
            std::memcpy(&intensityBits, &entity.light->intensity, sizeof(intensityBits));
            mix(intensityBits);
        }
    }
    return hash;
}

// 数値を桁区切り付きで整形する（例: 1234567 -> "1,234,567"）。
inline std::string FormatCount(std::uint64_t value) {
    const std::string digits = std::to_string(value);
    std::string out;
    int group = 0;
    for (std::size_t i = digits.size(); i-- > 0;) {
        out.push_back(digits[i]);
        if (++group == 3 && i != 0) {
            out.push_back(',');
            group = 0;
        }
    }
    std::reverse(out.begin(), out.end());
    return out;
}

// バイト数を読みやすく整形する（例: 1536 -> "1.5 KB"）。
// 丸めで 1024.0 になる境界（例: 1048575 -> "1024.0 KB"）は上の単位へ繰り上げる。
inline std::string FormatBytes(std::uint64_t bytes) {
    char buffer[64];
    if (bytes < 1024) {
        std::snprintf(buffer, sizeof(buffer), "%llu B",
                      static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024ull &&
               static_cast<double>(bytes) / 1024.0 < 1023.95) {
        std::snprintf(buffer, sizeof(buffer), "%.1f KB",
                      static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ull * 1024ull * 1024ull &&
               static_cast<double>(bytes) / (1024.0 * 1024.0) < 1023.95) {
        std::snprintf(buffer, sizeof(buffer), "%.1f MB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.2f GB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buffer;
}

// フレーム時間の直近サンプルから平均・最大・FPSを求める。
class FrameStatsAccumulator {
public:
    explicit FrameStatsAccumulator(std::size_t capacity = 240)
        : m_capacity(capacity == 0 ? 1 : capacity) {}

    // フレーム時間を1件記録する（非有限・0以下は無視する）。
    // 1秒を超える値は停止・最小化・ウィンドウドラッグ等の異常値として無視し、
    // FPSと最大値が長時間壊れないようにする。
    void AddSample(float frameTimeMs) {
        if (!std::isfinite(frameTimeMs) || frameTimeMs <= 0.0f || frameTimeMs > 1000.0f) {
            return;
        }
        if (m_samples.size() < m_capacity) {
            m_samples.push_back(frameTimeMs);
        } else {
            m_samples[m_next] = frameTimeMs;
            m_next = (m_next + 1) % m_capacity;
        }
    }

    std::size_t SampleCount() const { return m_samples.size(); }

    float AverageMs() const {
        if (m_samples.empty()) {
            return 0.0f;
        }
        double sum = 0.0;
        for (const float sample : m_samples) {
            sum += static_cast<double>(sample);
        }
        return static_cast<float>(sum / static_cast<double>(m_samples.size()));
    }

    float MaxMs() const {
        float maxValue = 0.0f;
        for (const float sample : m_samples) {
            maxValue = std::max(maxValue, sample);
        }
        return maxValue;
    }

    float Fps() const {
        const float average = AverageMs();
        return average > 0.0f ? 1000.0f / average : 0.0f;
    }

private:
    std::size_t m_capacity;
    std::vector<float> m_samples;
    std::size_t m_next = 0;
};

// Play中の実測値（パネル表示用）。
struct SceneStatsRuntimeInfo {
    bool playing = false;
    bool paused = false;
    float fps = 0.0f;
    float frameAverageMs = 0.0f;
    float frameMaxMs = 0.0f;
    std::uint32_t drawCallsTotal = 0;
    std::uint32_t drawCallsShadow = 0;
    std::uint32_t drawCallsOutline = 0;
    std::size_t aliveParticles = 0;
    // ライト統計（描画側の実測）。
    std::uint32_t lightCount = 0;
    std::uint32_t localLightCount = 0;
    std::uint32_t droppedLightCount = 0;
    std::uint32_t clusterMaxLights = 0;
    std::uint32_t clusterAssignments = 0;
    std::uint32_t shadowLightCount = 0;
};

// パネル描画の結果（重いエンティティ行のクリック）。
struct SceneStatsPanelResult {
    std::uint32_t clickedEntityId = 0; // 0: クリックなし
};

// テスト用に重いエンティティ行の矩形を返す（本番では nullptr）。
struct SceneStatsPanelLayout {
    struct RowRect {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        std::uint32_t entityId = 0;
    };
    std::vector<RowRect> heavyRows;
};

namespace detail {

// ラベルと値を2列で1行表示する。
inline void StatsRow(const char* label, const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(value.c_str());
}

} // namespace detail

// Scene Statsパネルの中身を描く（ウィンドウの Begin/End は呼び出し側）。
// 重いエンティティ行をクリックすると、そのエンティティIDを返す。
inline SceneStatsPanelResult DrawSceneStatsPanelContent(
    const SceneStats& stats, const SceneStatsRuntimeInfo& runtime,
    std::uint32_t selectedEntityId, SceneStatsPanelLayout* layout = nullptr) {
    SceneStatsPanelResult result;
    if (layout) {
        layout->heavyRows.clear();
    }

    if (ImGui::CollapsingHeader("Entities", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##stats_entities", 2, ImGuiTableFlags_SizingStretchProp)) {
            detail::StatsRow("Total", FormatCount(stats.entityCount));
            detail::StatsRow("Roots", FormatCount(stats.rootCount));
            detail::StatsRow("Prefab Instances", FormatCount(stats.prefabInstanceCount));
            ImGui::EndTable();
        }
    }

    if (ImGui::CollapsingHeader("Components", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##stats_components", 2, ImGuiTableFlags_SizingStretchProp)) {
            for (const auto& [label, count] : stats.componentCounts) {
                detail::StatsRow(label.c_str(), FormatCount(count));
            }
            detail::StatsRow("Shadow-casting Lights", FormatCount(stats.shadowLightCount));
            detail::StatsRow("Directional Lights", FormatCount(stats.directionalLightCount));
            detail::StatsRow("Point Lights", FormatCount(stats.pointLightCount));
            detail::StatsRow("Spot Lights", FormatCount(stats.spotLightCount));
            ImGui::EndTable();
        }
    }

    if (ImGui::CollapsingHeader("Meshes", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##stats_meshes", 2, ImGuiTableFlags_SizingStretchProp)) {
            detail::StatsRow("Instances", FormatCount(stats.meshInstanceCount));
            detail::StatsRow("Unique Meshes", FormatCount(stats.uniqueMeshCount));
            detail::StatsRow("Vertices (total)", FormatCount(stats.totalVertexCount));
            detail::StatsRow("Triangles (total)", FormatCount(stats.totalTriangleCount));
            detail::StatsRow("Vertices (unique)", FormatCount(stats.uniqueVertexCount));
            detail::StatsRow("Triangles (unique)", FormatCount(stats.uniqueTriangleCount));
            if (stats.unresolvedMeshCount > 0) {
                detail::StatsRow("Unresolved Models",
                                 FormatCount(stats.unresolvedMeshCount));
            }
            ImGui::EndTable();
        }
    }

    if (ImGui::CollapsingHeader("Textures (estimated)", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##stats_textures", 2, ImGuiTableFlags_SizingStretchProp)) {
            detail::StatsRow("Unique Textures", FormatCount(stats.uniqueTextureCount));
            detail::StatsRow("Estimated Memory", FormatBytes(stats.estimatedTextureBytes));
            if (stats.unresolvedTextureCount > 0) {
                detail::StatsRow("Unresolved Textures",
                                 FormatCount(stats.unresolvedTextureCount));
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("RGBA8, single mip level. GPU allocation may differ.");
    }

    if (ImGui::CollapsingHeader("Heavy Entities (by triangles)",
                                ImGuiTreeNodeFlags_DefaultOpen)) {
        if (stats.heavyEntities.empty()) {
            ImGui::TextDisabled("No mesh entities.");
        }
        for (const SceneStatsHeavyEntity& heavy : stats.heavyEntities) {
            const std::string label = heavy.name + " (" + heavy.meshLabel + ") - " +
                                      FormatCount(heavy.triangleCount) + " tris";
            ImGui::PushID(static_cast<int>(heavy.entityId));
            if (ImGui::Selectable(label.c_str(), heavy.entityId == selectedEntityId)) {
                result.clickedEntityId = heavy.entityId;
            }
            if (layout) {
                const ImVec2 min = ImGui::GetItemRectMin();
                const ImVec2 max = ImGui::GetItemRectMax();
                layout->heavyRows.push_back(
                    SceneStatsPanelLayout::RowRect{min.x, min.y, max.x, max.y, heavy.entityId});
            }
            ItemTip(kTipStatsHeavyEntity);
            ImGui::PopID();
        }
        if (!stats.heavyEntities.empty()) {
            ImGui::TextDisabled("Click an entity to select it.");
        }
    }

    if (ImGui::CollapsingHeader("Runtime", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##stats_runtime", 2, ImGuiTableFlags_SizingStretchProp)) {
            char buffer[64];
            std::snprintf(buffer, sizeof(buffer), "%.1f", runtime.fps);
            detail::StatsRow("FPS", buffer);
            std::snprintf(buffer, sizeof(buffer), "%.2f ms", runtime.frameAverageMs);
            detail::StatsRow("Frame Time (avg)", buffer);
            std::snprintf(buffer, sizeof(buffer), "%.2f ms", runtime.frameMaxMs);
            detail::StatsRow("Frame Time (max)", buffer);
            detail::StatsRow("Draw Calls", FormatCount(runtime.drawCallsTotal));
            detail::StatsRow("Draw Calls (shadow)", FormatCount(runtime.drawCallsShadow));
            detail::StatsRow("Draw Calls (outline)", FormatCount(runtime.drawCallsOutline));
            detail::StatsRow("Alive Particles",
                             FormatCount(static_cast<std::uint64_t>(runtime.aliveParticles)));
            detail::StatsRow("Lights (local)", FormatCount(runtime.localLightCount));
            detail::StatsRow("Shadow Lights", FormatCount(runtime.shadowLightCount));
            detail::StatsRow("Max Lights / Cluster", FormatCount(runtime.clusterMaxLights));
            detail::StatsRow("Cluster Assignments",
                             FormatCount(runtime.clusterAssignments));
            if (runtime.droppedLightCount > 0) {
                detail::StatsRow("Dropped Lights", FormatCount(runtime.droppedLightCount));
            }
            ImGui::EndTable();
        }
        // ドローコールはGameビュー分を数える（Game非表示時はSceneビュー分）。
        ImGui::TextDisabled("Draw calls: Game view (Scene view while Game is hidden).");
        if (!runtime.playing) {
            ImGui::TextDisabled("Measured on the editor frame (includes edit preview).");
        } else if (runtime.paused) {
            ImGui::TextDisabled("Paused: simulation is stopped, rendering continues.");
        }
    }
    return result;
}

} // namespace MuDX::Editor
