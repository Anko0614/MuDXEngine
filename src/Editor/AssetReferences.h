#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "AssetTree.h"
#include "EditorTooltips.h"
#include "imgui.h"
#include "../Engine/IblMath.h"
#include "../Engine/Material.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// アセットの参照先表示（Asset Referencesパネル）の基盤。
// 対象アセットが、どのシーン・どのプレハブ・どのエンティティから
// 参照されているかを集計する。集計は読み取り専用で、シーンや
// ファイルを変更しない。
//
// 拾う参照はJSON（シーン・プレハブ・project.json）に書かれたものに限る。
// 対象は MeshRenderer のモデル/テクスチャ、SpriteRenderer のテクスチャ、
// TextRenderer のフォント、AudioSource の音声、ParticleEmitter の
// テクスチャ、Animator のモーション（ステート分含む）、Script の .cs、
// プレハブリンク、project.json の開始シーン。
// スクリプト内の文字列リテラル（Scene.LoadScene("...") や
// Audio.Play("...") 等）や、モデルファイル内部のテクスチャ参照
// （OBJの .mtl 等）は対象外とする。
//
// パス比較は区切り文字を '/' に統一し、ASCIIの大文字小文字を区別せず、
// '.' と '..' の要素を字句的に畳んで行う（Windowsの実挙動と、既存の
// プレハブパス比較の意味論に合わせる）。
//
// プレハブインスタンスはシーン内に展開済みデータで保持されるため、
// インスタンス内部の参照はシーン側のデータからそのまま辿れる。
// その際、どのインスタンス（ネスト含む）経由の参照かを経路として記録し、
// プレハブファイル側の定義と区別して表示する。展開は行わないため、
// 循環するプレハブ参照があっても無限ループしない。

// 参照の種類（コンポーネントのどの項目からの参照か）。
enum class AssetReferenceKind {
    Model,           // MeshRenderer のモデル
    MeshTexture,     // MeshRenderer のテクスチャ
    SpriteTexture,   // SpriteRenderer のテクスチャ
    Font,            // TextRenderer のフォント
    AudioClip,       // AudioSource の音声
    ParticleTexture, // ParticleEmitter のテクスチャ
    UiTexture,       // UiElement のテクスチャ
    UiFont,          // UiElement のフォント
    Motion,          // Animator 本体のモーション
    StateMotion,     // Animator ステートのモーション
    Script,          // Script の .cs
    PrefabLink,      // プレハブインスタンスのリンク先
    StartScene,      // project.json の開始シーン
    SkyTexture,      // スカイボックスのパノラマ画像（シーン共通設定）
    Material,        // MeshRenderer のマテリアルアセット
    MaterialTexture, // マテリアルアセット内のテクスチャ
};

// プレハブインスタンス経由の参照の経路1段分（外側から内側へ並ぶ）。
struct AssetReferenceInstanceStep {
    std::uint32_t rootId = 0;    // インスタンスルートのエンティティID（参照元ファイル内）
    std::string rootName;        // インスタンスルートの名前
    std::string prefabPath;      // リンク先プレハブ（書かれている表記のまま）
};

// 参照1件（参照元ファイルは含まない。ファイル情報は Source 側で持つ）。
struct AssetReferenceRecord {
    std::string assetPath; // 参照先アセット（書かれている表記のまま）
    AssetReferenceKind kind = AssetReferenceKind::Model;
    std::string componentLabel; // "MeshRenderer" 等（開始シーンでは空）
    std::string detailLabel;    // "Model" / ステート名等
    std::string entityName;
    std::uint32_t entityId = 0; // 参照元ファイル内でのID（開始シーンでは0）
    // 空なら直接参照。空でなければプレハブインスタンス経由の参照で、
    // 経路は外側のインスタンスから順に並ぶ。
    std::vector<AssetReferenceInstanceStep> instanceChain;
};

// 参照元ファイル1件分の集計。
struct AssetReferenceSource {
    std::string filePath; // プロジェクト基準の相対パス（project settings は "project.json"）
    bool isPrefab = false;
    bool isProjectSettings = false;
    bool isMaterial = false; // マテリアルファイルからの参照
    std::vector<AssetReferenceRecord> records;
};

// 全ファイルの参照インデックス（ファイル走査の結果）。
struct AssetReferenceIndex {
    std::vector<AssetReferenceSource> sources;
    std::vector<std::string> failedFiles; // 読めなかったファイル（相対パス）
};

// インデックス構築への入力1件。scene が nullptr の場合は読み込み失敗として扱う。
// マテリアルファイルの場合は isMaterial を true にし、material を渡す
// （nullptr なら読み込み失敗として扱う）。
struct AssetReferenceFileInput {
    std::string relativePath;
    bool isPrefab = false;
    const Engine::Scene* scene = nullptr;
    bool isMaterial = false;
    const Engine::MaterialData* material = nullptr;
};

// 参照先アセットに対するヒット1件（参照元ファイル情報付き）。
struct AssetReferenceHit {
    std::string sourceFile; // プロジェクト基準の相対パス（未保存シーンは空）
    bool sourceIsPrefab = false;
    bool sourceIsProjectSettings = false;
    bool sourceIsMaterial = false;
    bool isCurrentScene = false; // 現在開いているシーン（メモリ上）からの参照か
    AssetReferenceRecord record;
};

// パス比較用の正規化（AssetTree のプレハブパス比較と同じ意味論）。
inline std::string NormalizeAssetReferencePath(const std::string& path) {
    return NormalizePrefabPathForCompare(path);
}

inline bool IsSameAssetReferencePath(const std::string& a, const std::string& b) {
    return NormalizeAssetReferencePath(a) == NormalizeAssetReferencePath(b);
}

namespace assetref_detail {

// エンティティの祖先（自身を含む）を辿り、プレハブインスタンスの経路を作る。
// includeSelf が true なら自身がインスタンスルートの場合も含める
// （コンポーネント参照用）。false なら親以上だけを見る（リンク参照用）。
// 親子循環があっても止まるよう、訪問済みIDで打ち切る。
inline std::vector<AssetReferenceInstanceStep> BuildInstanceChain(
    const Engine::Entity& entity,
    const std::map<std::uint32_t, const Engine::Entity*>& byId, bool includeSelf) {
    std::vector<AssetReferenceInstanceStep> chainReversed;
    std::unordered_set<std::uint32_t> visited;
    const Engine::Entity* current = &entity;
    if (!includeSelf) {
        const auto parentIt = byId.find(current->parentId);
        current = parentIt == byId.end() ? nullptr : parentIt->second;
    }
    while (current && visited.insert(current->id).second) {
        if (!current->prefabPath.empty()) {
            AssetReferenceInstanceStep step;
            step.rootId = current->id;
            step.rootName = current->name;
            step.prefabPath = current->prefabPath;
            chainReversed.push_back(std::move(step));
        }
        const auto parentIt = byId.find(current->parentId);
        current = parentIt == byId.end() ? nullptr : parentIt->second;
    }
    // 外側から内側への順に直す。
    std::vector<AssetReferenceInstanceStep> chain(chainReversed.rbegin(), chainReversed.rend());
    return chain;
}

inline void AddRecord(std::vector<AssetReferenceRecord>& records, const std::string& assetPath,
                      AssetReferenceKind kind, const char* componentLabel,
                      const std::string& detailLabel, const Engine::Entity& entity,
                      const std::vector<AssetReferenceInstanceStep>& chain) {
    if (assetPath.empty()) {
        return;
    }
    AssetReferenceRecord record;
    record.assetPath = assetPath;
    record.kind = kind;
    record.componentLabel = componentLabel;
    record.detailLabel = detailLabel;
    record.entityName = entity.name;
    record.entityId = entity.id;
    record.instanceChain = chain;
    records.push_back(std::move(record));
}

} // namespace assetref_detail

// シーン（またはプレハブを読み込んだシーン）内の全参照を集める。
// 空パスは参照なしとして扱う。モデルパスは MeshType によらず、
// 書かれているものは参照として数える（BuildGame の収集と揃える）。
inline std::vector<AssetReferenceRecord> CollectSceneReferences(const Engine::Scene& scene) {
    std::map<std::uint32_t, const Engine::Entity*> byId;
    for (const Engine::Entity& entity : scene.GetEntities()) {
        byId.emplace(entity.id, &entity);
    }

    std::vector<AssetReferenceRecord> records;
    // スカイボックスのパノラマ画像はシーン共通設定からの参照（エンティティ無し）。
    // クリック時はシーンを開くだけで選択はしない（ID 0 は選択対象外）。
    // 実際に使われる場合（背景表示、または環境光IBLの源として使用）だけを
    // 実参照として数える。グラデーション使用中（useTexture=false）の残り
    // パスや、背景もIBLも使わない設定済みパスは、描画にもBuildGameの
    // 収集にも現れないため数えない（BuildGame の収集条件と揃える）。
    // 強さの判定は描画側と同じくクランプ後の値で行う。
    Engine::IblSettings clampedIbl = scene.ibl;
    Engine::ClampIblSettings(clampedIbl);
    const bool panoramaUsed =
        scene.sky.enabled || (clampedIbl.enabled && clampedIbl.intensity > 0.0f);
    if (panoramaUsed && scene.sky.useTexture && !scene.sky.texturePath.empty()) {
        AssetReferenceRecord record;
        record.assetPath = scene.sky.texturePath;
        record.kind = AssetReferenceKind::SkyTexture;
        record.componentLabel = "Sky";
        record.detailLabel = "Panorama";
        record.entityName = "Scene";
        record.entityId = 0;
        records.push_back(std::move(record));
    }
    for (const Engine::Entity& entity : scene.GetEntities()) {
        const std::vector<AssetReferenceInstanceStep> chain =
            assetref_detail::BuildInstanceChain(entity, byId, true);
        if (!entity.prefabPath.empty()) {
            // リンク参照の経路は外側のインスタンスだけ（自身のリンクが参照そのもの）。
            assetref_detail::AddRecord(
                records, entity.prefabPath, AssetReferenceKind::PrefabLink, "Prefab",
                "Instance", entity,
                assetref_detail::BuildInstanceChain(entity, byId, false));
        }
        if (entity.meshRenderer) {
            assetref_detail::AddRecord(records, entity.meshRenderer->modelPath,
                                       AssetReferenceKind::Model, "MeshRenderer", "Model",
                                       entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->texturePath,
                                       AssetReferenceKind::MeshTexture, "MeshRenderer",
                                       "Texture", entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->emissiveTexturePath,
                                       AssetReferenceKind::MeshTexture, "MeshRenderer",
                                       "Emissive Texture", entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->normalTexturePath,
                                       AssetReferenceKind::MeshTexture, "MeshRenderer",
                                       "Normal Texture", entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->roughnessTexturePath,
                                       AssetReferenceKind::MeshTexture, "MeshRenderer",
                                       "Roughness Texture", entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->metallicTexturePath,
                                       AssetReferenceKind::MeshTexture, "MeshRenderer",
                                       "Metallic Texture", entity, chain);
            assetref_detail::AddRecord(
                records, entity.meshRenderer->ambientOcclusionTexturePath,
                AssetReferenceKind::MeshTexture, "MeshRenderer",
                "Ambient Occlusion Texture", entity, chain);
            assetref_detail::AddRecord(records, entity.meshRenderer->materialPath,
                                       AssetReferenceKind::Material, "MeshRenderer",
                                       "Material", entity, chain);
        }
        if (entity.spriteRenderer) {
            assetref_detail::AddRecord(records, entity.spriteRenderer->texturePath,
                                       AssetReferenceKind::SpriteTexture, "SpriteRenderer",
                                       "Texture", entity, chain);
        }
        if (entity.textRenderer) {
            assetref_detail::AddRecord(records, entity.textRenderer->fontPath,
                                       AssetReferenceKind::Font, "TextRenderer", "Font",
                                       entity, chain);
        }
        if (entity.audioSource) {
            assetref_detail::AddRecord(records, entity.audioSource->clipPath,
                                       AssetReferenceKind::AudioClip, "AudioSource", "Clip",
                                       entity, chain);
        }
        if (entity.particleEmitter) {
            assetref_detail::AddRecord(records, entity.particleEmitter->texturePath,
                                       AssetReferenceKind::ParticleTexture, "ParticleEmitter",
                                       "Texture", entity, chain);
        }
        if (entity.uiElement) {
            assetref_detail::AddRecord(records, entity.uiElement->texturePath,
                                       AssetReferenceKind::UiTexture, "UiElement", "Texture",
                                       entity, chain);
            assetref_detail::AddRecord(records, entity.uiElement->fontPath,
                                       AssetReferenceKind::UiFont, "UiElement", "Font",
                                       entity, chain);
        }
        if (entity.animator) {
            assetref_detail::AddRecord(records, entity.animator->motionPath,
                                       AssetReferenceKind::Motion, "Animator", "Motion",
                                       entity, chain);
            for (const Engine::AnimationState& state : entity.animator->states) {
                assetref_detail::AddRecord(records, state.motionPath,
                                           AssetReferenceKind::StateMotion, "Animator",
                                           "State '" + state.name + "'", entity, chain);
            }
        }
        if (entity.script) {
            assetref_detail::AddRecord(records, entity.script->scriptPath,
                                       AssetReferenceKind::Script, "Script", "Script", entity,
                                       chain);
        }
    }
    return records;
}

// マテリアルアセット内のテクスチャ参照を集める。
// エンティティに属さない参照のため entityName は空、entityId は0
// （クリック時は参照元マテリアルをProjectパネルで選択する）。
inline std::vector<AssetReferenceRecord> CollectMaterialReferences(
    const Engine::MaterialData& material) {
    std::vector<AssetReferenceRecord> records;
    const auto add = [&records](const std::string& assetPath, const char* detailLabel) {
        if (assetPath.empty()) {
            return;
        }
        AssetReferenceRecord record;
        record.assetPath = assetPath;
        record.kind = AssetReferenceKind::MaterialTexture;
        record.componentLabel = "Material";
        record.detailLabel = detailLabel;
        records.push_back(std::move(record));
    };
    add(material.baseColorTexturePath, "Base Color Texture");
    add(material.normalTexturePath, "Normal Texture");
    add(material.roughnessTexturePath, "Roughness Texture");
    add(material.metallicTexturePath, "Metallic Texture");
    add(material.ambientOcclusionTexturePath, "Ambient Occlusion Texture");
    add(material.emissiveTexturePath, "Emissive Texture");
    return records;
}

// 走査対象ファイル1件（列挙結果）。
struct AssetReferenceFileEntry {
    std::string relativePath; // プロジェクト基準の相対パス
    bool isPrefab = false;
    bool isMaterial = false;
    std::filesystem::path fullPath;
};

// 走査対象ファイルを列挙する。シーンは scenes/ 配下、プレハブは
// プロジェクト配下（プロジェクト未オープン時は assets/ 配下）を再帰走査し、
// .mudx 配下の作業ファイルは除く。走査中にファイルが消えたり読めなくなっても
// 例外にせず、その分を飛ばして続ける（error_code 版だけを使う）。
// toRelative はフルパスをプロジェクト基準の相対パス（UTF-8）へ変換する
// コールバックで、変換できない場合は false を返す。
inline std::vector<AssetReferenceFileEntry> EnumerateAssetReferenceFiles(
    const std::filesystem::path& baseDir, bool projectOpen,
    const std::function<bool(const std::filesystem::path&, std::string&)>& toRelative) {
    namespace fs = std::filesystem;
    std::vector<AssetReferenceFileEntry> entries;
    const auto addEntry = [&entries, &toRelative](const fs::path& fullPath, bool isPrefab,
                                                  bool isMaterial = false) {
        std::string relativeUtf8;
        if (!toRelative(fullPath, relativeUtf8) || relativeUtf8.empty()) {
            return;
        }
        AssetReferenceFileEntry entry;
        entry.relativePath = relativeUtf8;
        entry.isPrefab = isPrefab;
        entry.isMaterial = isMaterial;
        entry.fullPath = fullPath;
        entries.push_back(std::move(entry));
    };
    const auto kindOf = [](const fs::path& path) {
        // 種類判定はファイル名の拡張子だけで行う。非ASCIIのファイル名でも
        // 拡張子が壊れないよう UTF-8 の形で渡す。
        const std::u8string name = path.filename().u8string();
        return ClassifyAssetPath(std::string(name.begin(), name.end()));
    };

    // シーンは scenes/ 配下（Projectパネルと BuildGame と同じ範囲）。
    std::error_code error;
    const fs::path scenesDir = baseDir / "scenes";
    for (auto it = fs::directory_iterator(scenesDir, error);
         !error && it != fs::directory_iterator(); it.increment(error)) {
        std::error_code statusError;
        if (!it->is_regular_file(statusError) || kindOf(it->path()) != AssetKind::Scene) {
            continue;
        }
        addEntry(it->path(), false);
    }

    // プレハブはプロジェクト配下を再帰走査する（.mudx 配下の作業ファイルは除く）。
    // プロジェクト未オープン時はシーンフォルダ配下を広く歩かないよう assets/ に限る。
    error.clear();
    const fs::path prefabScanRoot = projectOpen ? baseDir : baseDir / "assets";
    for (auto it = fs::recursive_directory_iterator(prefabScanRoot, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code statusError;
        if (it->is_directory(statusError)) {
            if (it->path().filename() == ".mudx") {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(statusError)) {
            continue;
        }
        const AssetKind kind = kindOf(it->path());
        if (kind == AssetKind::Prefab) {
            addEntry(it->path(), true);
        } else if (kind == AssetKind::Material) {
            // マテリアルファイル内のテクスチャ参照も走査対象にする。
            addEntry(it->path(), false, true);
        }
    }

    std::sort(entries.begin(), entries.end(),
              [](const AssetReferenceFileEntry& a, const AssetReferenceFileEntry& b) {
                  if (a.relativePath != b.relativePath) {
                      return CompareAssetNames(a.relativePath, b.relativePath) < 0;
                  }
                  return a.isPrefab < b.isPrefab;
              });
    return entries;
}

// 列挙結果から走査キャッシュの指紋を作る。開始シーン・現在のシーン・
// 各対象ファイルのサイズと更新時刻を含めるため、外部編集やファイルの
// 追加・削除で指紋が変わり、走査し直される。走査範囲外の入力
// （Projectパネルの表示用キャッシュ等）に依存しない。
inline std::string BuildAssetReferenceFingerprint(
    const std::vector<AssetReferenceFileEntry>& entries, const std::string& startScenePath,
    const std::string& currentScenePath) {
    namespace fs = std::filesystem;
    std::string fingerprint;
    fingerprint += startScenePath;
    fingerprint += '\n';
    fingerprint += currentScenePath;
    fingerprint += '\n';
    for (const AssetReferenceFileEntry& entry : entries) {
        std::error_code error;
        const std::uintmax_t fileSize = fs::file_size(entry.fullPath, error);
        const auto writeTime = fs::last_write_time(entry.fullPath, error);
        fingerprint += entry.relativePath;
        fingerprint += entry.isMaterial ? "|material|" : (entry.isPrefab ? "|prefab|" : "|scene|");
        fingerprint += error ? "?" : std::to_string(fileSize);
        fingerprint += '|';
        fingerprint += error ? "?" : std::to_string(writeTime.time_since_epoch().count());
        fingerprint += '\n';
    }
    return fingerprint;
}

// ファイル走査の結果から参照インデックスを構築する。
// startScenePath が空でなければ project.json の開始シーン参照を加える。
inline AssetReferenceIndex BuildAssetReferenceIndex(
    const std::vector<AssetReferenceFileInput>& files, const std::string& startScenePath) {
    AssetReferenceIndex index;
    for (const AssetReferenceFileInput& file : files) {
        if (file.isMaterial) {
            if (!file.material) {
                index.failedFiles.push_back(file.relativePath);
                continue;
            }
            AssetReferenceSource source;
            source.filePath = file.relativePath;
            source.isMaterial = true;
            source.records = CollectMaterialReferences(*file.material);
            index.sources.push_back(std::move(source));
            continue;
        }
        if (!file.scene) {
            index.failedFiles.push_back(file.relativePath);
            continue;
        }
        AssetReferenceSource source;
        source.filePath = file.relativePath;
        source.isPrefab = file.isPrefab;
        source.records = CollectSceneReferences(*file.scene);
        index.sources.push_back(std::move(source));
    }
    if (!startScenePath.empty()) {
        AssetReferenceSource source;
        source.filePath = "project.json";
        source.isProjectSettings = true;
        AssetReferenceRecord record;
        record.assetPath = startScenePath;
        record.kind = AssetReferenceKind::StartScene;
        record.detailLabel = "Start Scene";
        source.records.push_back(std::move(record));
        index.sources.push_back(std::move(source));
    }
    return index;
}

// 対象アセットへの参照を全て集める（パス比較は正規化して行う）。
// 並びは参照元ファイル・エンティティ名・種類の順で決定的にする。
inline std::vector<AssetReferenceHit> FindAssetReferences(const AssetReferenceIndex& index,
                                                          const std::string& targetPath) {
    std::vector<AssetReferenceHit> hits;
    if (targetPath.empty()) {
        return hits;
    }
    const std::string normalizedTarget = NormalizeAssetReferencePath(targetPath);
    for (const AssetReferenceSource& source : index.sources) {
        for (const AssetReferenceRecord& record : source.records) {
            if (NormalizeAssetReferencePath(record.assetPath) != normalizedTarget) {
                continue;
            }
            AssetReferenceHit hit;
            hit.sourceFile = source.filePath;
            hit.sourceIsPrefab = source.isPrefab;
            hit.sourceIsProjectSettings = source.isProjectSettings;
            hit.sourceIsMaterial = source.isMaterial;
            hit.record = record;
            hits.push_back(std::move(hit));
        }
    }
    std::sort(hits.begin(), hits.end(), [](const AssetReferenceHit& a, const AssetReferenceHit& b) {
        if (a.sourceFile != b.sourceFile) {
            return CompareAssetNames(a.sourceFile, b.sourceFile) < 0;
        }
        if (a.record.entityName != b.record.entityName) {
            return CompareAssetNames(a.record.entityName, b.record.entityName) < 0;
        }
        if (a.record.kind != b.record.kind) {
            return a.record.kind < b.record.kind;
        }
        return a.record.entityId < b.record.entityId;
    });
    return hits;
}

// 対象アセットへの参照件数（ツールチップ表示用）。
inline std::size_t CountAssetReferences(const AssetReferenceIndex& index,
                                        const std::string& targetPath) {
    return FindAssetReferences(index, targetPath).size();
}

// 現在のシーン（メモリ上）からの参照をヒット形式へ変換する。
// sourceFile は現在のシーンの相対パス（未保存シーンは空）。
inline std::vector<AssetReferenceHit> CurrentSceneReferenceHits(const Engine::Scene& scene,
                                                                const std::string& sourceFile,
                                                                const std::string& targetPath) {
    std::vector<AssetReferenceHit> hits;
    if (targetPath.empty()) {
        return hits;
    }
    const std::string normalizedTarget = NormalizeAssetReferencePath(targetPath);
    for (const AssetReferenceRecord& record : CollectSceneReferences(scene)) {
        if (NormalizeAssetReferencePath(record.assetPath) != normalizedTarget) {
            continue;
        }
        AssetReferenceHit hit;
        hit.sourceFile = sourceFile;
        hit.isCurrentScene = true;
        hit.record = record;
        hits.push_back(std::move(hit));
    }
    std::sort(hits.begin(), hits.end(), [](const AssetReferenceHit& a, const AssetReferenceHit& b) {
        if (a.record.entityName != b.record.entityName) {
            return CompareAssetNames(a.record.entityName, b.record.entityName) < 0;
        }
        if (a.record.kind != b.record.kind) {
            return a.record.kind < b.record.kind;
        }
        return a.record.entityId < b.record.entityId;
    });
    return hits;
}

// インスタンス経路の表示文字列（空経路では空文字列）。
// 例: "in instance 'Crystal' (assets/crystal.prefab.json)"
// ネスト時は " > " でつなぐ。
inline std::string FormatInstanceChain(const std::vector<AssetReferenceInstanceStep>& chain) {
    std::string text;
    for (const AssetReferenceInstanceStep& step : chain) {
        if (!text.empty()) {
            text += " > ";
        } else {
            text = "in instance ";
        }
        text += "'" + step.rootName + "' (" + step.prefabPath + ")";
    }
    return text;
}

// 参照行の表示文字列（エンティティ名と参照項目）。
inline std::string FormatReferenceLabel(const AssetReferenceRecord& record) {
    if (record.kind == AssetReferenceKind::StartScene) {
        return "Start Scene";
    }
    if (record.entityName.empty()) {
        // マテリアル内のテクスチャ参照など、エンティティに属さない参照。
        std::string label = record.componentLabel;
        if (!record.detailLabel.empty()) {
            label += " (" + record.detailLabel + ")";
        }
        return label;
    }
    std::string label = record.entityName + " - " + record.componentLabel;
    if (!record.detailLabel.empty()) {
        label += " (" + record.detailLabel + ")";
    }
    return label;
}

// ---- パネル描画 ----

// パネルへ渡す表示データ（ヒットは現在のシーン分とファイル分を合わせたもの）。
struct AssetReferencesPanelData {
    std::string targetPath;      // 選択中アセットの相対パス（空なら未選択）
    std::string targetKindLabel; // "Texture" 等（AssetKindName）
    std::string currentSceneLabel; // 現在のシーンの表示名（"scenes/main.json" 等）
    std::vector<AssetReferenceHit> hits;
    std::vector<std::string> failedFiles;
    bool playing = false; // Play中は他シーンへのジャンプと設定変更を無効化する
};

// パネル描画の結果。
struct AssetReferencesPanelResult {
    int clickedHitIndex = -1; // hits の添字（-1: クリックなし）
    bool refreshClicked = false;
};

// テスト用に参照行の矩形を返す（本番では nullptr）。
struct AssetReferencesPanelLayout {
    struct RowRect {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        int hitIndex = -1;
    };
    std::vector<RowRect> rows;
    RowRect refreshButton;
};

namespace assetref_detail {

// ヒットがクリック可能か（プレハブファイル内の参照は開くシーンが無いため不可）。
// Play中は現在のシーン内の選択だけを許可する。
// 現在シーンのエンティティ無し参照（スカイボックス等）は選択対象が無いため不可
// （他シーン分はシーンを開く操作として許可する）。
inline bool IsHitClickable(const AssetReferenceHit& hit, bool playing) {
    if (hit.sourceIsMaterial) {
        return true; // Projectパネルでマテリアルを選択するだけのためPlay中も可
    }
    if (hit.sourceIsPrefab) {
        return false;
    }
    if (hit.isCurrentScene) {
        return hit.record.entityId != 0 || hit.sourceIsProjectSettings;
    }
    return !playing;
}

// 参照行1件を描く。クリックされたら true を返す。
inline bool DrawReferenceHitRow(const AssetReferenceHit& hit, int hitIndex, bool playing,
                                AssetReferencesPanelLayout* layout) {
    const std::string label = FormatReferenceLabel(hit.record);
    const std::string chainText = FormatInstanceChain(hit.record.instanceChain);
    ImGui::PushID(hitIndex);
    bool clicked = false;
    if (IsHitClickable(hit, playing)) {
        clicked = ImGui::Selectable(label.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            if (hit.sourceIsMaterial) {
                ImGui::SetTooltip("Projectパネルでこのマテリアルを選択します。");
            } else if (hit.sourceIsProjectSettings) {
                ImGui::SetTooltip("Project Settingsを開きます。");
            } else if (hit.isCurrentScene) {
                ImGui::SetTooltip("このエンティティを選択します。");
            } else if (hit.record.entityId == 0) {
                ImGui::SetTooltip("%s を開きます。", hit.sourceFile.c_str());
            } else {
                ImGui::SetTooltip("%s を開いてこのエンティティを選択します。",
                                  hit.sourceFile.c_str());
            }
        }
    } else {
        ImGui::TextUnformatted(label.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            if (hit.sourceIsPrefab) {
                ImGui::SetTooltip("このプレハブファイル内の定義です。\n"
                                  "このプレハブを使うシーンは Scenes の下に、"
                                  "現在のシーン分は Current Scene の下に表示されます。");
            } else if (hit.sourceIsProjectSettings) {
                ImGui::SetTooltip("Project Settingsを開くにはPlayを停止してください。");
            } else if (hit.isCurrentScene && hit.record.entityId == 0) {
                ImGui::SetTooltip("シーン設定です（選択できるエンティティはありません）。");
            } else {
                ImGui::SetTooltip("別のシーンへ移動するにはPlayを停止してください。");
            }
        }
    }
    if (layout) {
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        layout->rows.push_back(
            AssetReferencesPanelLayout::RowRect{min.x, min.y, max.x, max.y, hitIndex});
    }
    if (!chainText.empty()) {
        ImGui::Indent();
        ImGui::TextDisabled("%s", chainText.c_str());
        ImGui::Unindent();
    }
    ImGui::PopID();
    return clicked;
}

// 参照元ファイルごとにまとめて節を描く。
inline void DrawReferenceSection(const char* title, const std::vector<AssetReferenceHit>& hits,
                                 const std::vector<int>& indices, bool playing,
                                 AssetReferencesPanelResult& result,
                                 AssetReferencesPanelLayout* layout) {
    if (indices.empty()) {
        return;
    }
    const std::string header = std::string(title) + " (" + std::to_string(indices.size()) + ")";
    if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    std::string lastFile;
    for (int index : indices) {
        const AssetReferenceHit& hit = hits[static_cast<std::size_t>(index)];
        if (hit.sourceFile != lastFile) {
            lastFile = hit.sourceFile;
            if (!hit.isCurrentScene && !hit.sourceIsProjectSettings) {
                ImGui::TextColored(ImVec4(0.65f, 0.75f, 0.95f, 1.0f), "%s", lastFile.c_str());
            }
        }
        if (DrawReferenceHitRow(hit, index, playing, layout)) {
            result.clickedHitIndex = index;
        }
    }
}

} // namespace assetref_detail

// Asset Referencesパネルの中身を描く（ウィンドウの Begin/End は呼び出し側）。
// クリック可能な参照行をクリックすると、そのヒットの添字を返す。
inline AssetReferencesPanelResult DrawAssetReferencesPanelContent(
    const AssetReferencesPanelData& data, AssetReferencesPanelLayout* layout = nullptr) {
    AssetReferencesPanelResult result;
    if (layout) {
        layout->rows.clear();
    }

    if (ImGui::Button("Refresh")) {
        result.refreshClicked = true;
    }
    if (layout) {
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        layout->refreshButton =
            AssetReferencesPanelLayout::RowRect{min.x, min.y, max.x, max.y, -1};
    }
    ItemTip(kTipReferencesRefresh);
    ImGui::SameLine();
    ImGui::TextDisabled("Where the selected asset is used");

    if (data.targetPath.empty()) {
        ImGui::TextDisabled("Select an asset in the Project panel to see where it is used.");
        return result;
    }

    ImGui::Separator();
    ImGui::TextUnformatted(data.targetPath.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", data.targetKindLabel.c_str());
    ImGui::TextDisabled("%zu reference(s)", data.hits.size());

    if (data.hits.empty()) {
        ImGui::TextDisabled("Not used anywhere.");
    } else {
        std::vector<int> currentIndices;
        std::vector<int> sceneIndices;
        std::vector<int> prefabIndices;
        std::vector<int> materialIndices;
        std::vector<int> projectIndices;
        for (std::size_t i = 0; i < data.hits.size(); ++i) {
            const AssetReferenceHit& hit = data.hits[i];
            const int index = static_cast<int>(i);
            if (hit.isCurrentScene) {
                currentIndices.push_back(index);
            } else if (hit.sourceIsProjectSettings) {
                projectIndices.push_back(index);
            } else if (hit.sourceIsPrefab) {
                prefabIndices.push_back(index);
            } else if (hit.sourceIsMaterial) {
                materialIndices.push_back(index);
            } else {
                sceneIndices.push_back(index);
            }
        }
        const std::string currentTitle = "Current Scene - " + data.currentSceneLabel;
        assetref_detail::DrawReferenceSection(currentTitle.c_str(), data.hits, currentIndices,
                                              data.playing, result, layout);
        assetref_detail::DrawReferenceSection("Scenes", data.hits, sceneIndices, data.playing,
                                              result, layout);
        assetref_detail::DrawReferenceSection("Prefabs", data.hits, prefabIndices, data.playing,
                                              result, layout);
        assetref_detail::DrawReferenceSection("Materials", data.hits, materialIndices,
                                              data.playing, result, layout);
        assetref_detail::DrawReferenceSection("Project", data.hits, projectIndices, data.playing,
                                              result, layout);
    }

    if (!data.failedFiles.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("%zu file(s) could not be read:", data.failedFiles.size());
        for (const std::string& failed : data.failedFiles) {
            ImGui::TextDisabled("  %s", failed.c_str());
        }
    }
    ImGui::Separator();
    ImGui::TextDisabled("References inside script string literals (e.g. Scene.LoadScene)\n"
                        "and inside model files are not included.");
    return result;
}

} // namespace MuDX::Editor
