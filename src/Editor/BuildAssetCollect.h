#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "../Engine/IblMath.h"
#include "../Engine/Material.h"
#include "../Engine/Scene.h"
#include "../Engine/TextureProcessing.h"

namespace MuDX::Editor {

// Build Game 用に、シーンが参照するアセットとスクリプトを集める。
// スカイボックスのパノラマ画像はシーン共通設定からの参照であり、
// エンティティ走査だけでは漏れるため、ここで合わせて集める
// （実ImGuiハーネス外の単体テストでそのまま検証できるよう分離した）。
inline void CollectSceneAssetPaths(const Engine::Scene& scene,
                                   std::set<std::string>& assetPaths,
                                   std::vector<std::string>& scriptPaths) {
    // パノラマは背景描画（sky.enabled）だけでなく、環境光IBLの源としても
    // 使われる（SceneRenderer::EnsureEnvironmentMaps は sky.enabled を
    // 見ない）。背景OFFでもIBLが使う場合は集めないと、ビルド版だけ
    // グラデーション環境へ落ちて照明が変わってしまう。
    // 強さの判定は描画側と同じくクランプ後の値で行う（生の NaN は
    // >0 が偽になるが、描画側は既定値 1.0 へ寄せて IBL を使うため、
    // 生値で判定すると収集だけが漏れる）。
    Engine::IblSettings clampedIbl = scene.ibl;
    Engine::ClampIblSettings(clampedIbl);
    const bool panoramaUsed =
        scene.sky.enabled || (clampedIbl.enabled && clampedIbl.intensity > 0.0f);
    if (panoramaUsed && scene.sky.useTexture && !scene.sky.texturePath.empty()) {
        assetPaths.insert(scene.sky.texturePath);
    }
    for (const Engine::Entity& entity : scene.GetEntities()) {
        if (entity.meshRenderer) {
            if (!entity.meshRenderer->texturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->texturePath);
            }
            if (!entity.meshRenderer->modelPath.empty()) {
                assetPaths.insert(entity.meshRenderer->modelPath);
            }
            if (!entity.meshRenderer->emissiveTexturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->emissiveTexturePath);
            }
            if (!entity.meshRenderer->normalTexturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->normalTexturePath);
            }
            if (!entity.meshRenderer->roughnessTexturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->roughnessTexturePath);
            }
            if (!entity.meshRenderer->metallicTexturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->metallicTexturePath);
            }
            if (!entity.meshRenderer->ambientOcclusionTexturePath.empty()) {
                assetPaths.insert(entity.meshRenderer->ambientOcclusionTexturePath);
            }
            // マテリアルアセット自体を集める（内部のテクスチャは
            // CollectMaterialTexturePaths で別途展開する）。
            if (!entity.meshRenderer->materialPath.empty()) {
                assetPaths.insert(entity.meshRenderer->materialPath);
            }
        }
        if (entity.spriteRenderer && !entity.spriteRenderer->texturePath.empty()) {
            assetPaths.insert(entity.spriteRenderer->texturePath);
        }
        if (entity.textRenderer && !entity.textRenderer->fontPath.empty()) {
            assetPaths.insert(entity.textRenderer->fontPath);
        }
        if (entity.audioSource && !entity.audioSource->clipPath.empty()) {
            assetPaths.insert(entity.audioSource->clipPath);
        }
        if (entity.animator) {
            if (!entity.animator->motionPath.empty()) {
                assetPaths.insert(entity.animator->motionPath);
            }
            for (const Engine::AnimationState& state : entity.animator->states) {
                if (!state.motionPath.empty()) {
                    assetPaths.insert(state.motionPath);
                }
            }
        }
        if (entity.particleEmitter && !entity.particleEmitter->texturePath.empty()) {
            assetPaths.insert(entity.particleEmitter->texturePath);
        }
        if (entity.uiElement) {
            if (!entity.uiElement->texturePath.empty()) {
                assetPaths.insert(entity.uiElement->texturePath);
            }
            if (!entity.uiElement->fontPath.empty()) {
                assetPaths.insert(entity.uiElement->fontPath);
            }
        }
        if (entity.script && !entity.script->scriptPath.empty()) {
            scriptPaths.push_back(entity.script->scriptPath);
        }
    }
}

// マテリアルアセットが参照するテクスチャを集める（Build Game の展開用）。
// マテリアルJSONテキストを読み、空でないテクスチャパスを assetPaths へ入れる。
// 読めない場合は何も集めない（描画側でもインライン値へフォールバックする）。
inline void CollectMaterialTexturePaths(const std::string& materialJsonText,
                                        std::set<std::string>& assetPaths) {
    Engine::MaterialData material;
    if (!Engine::ParseMaterialJson(materialJsonText, material)) {
        return;
    }
    const auto add = [&assetPaths](const std::string& path) {
        if (!path.empty()) {
            assetPaths.insert(path);
        }
    };
    add(material.baseColorTexturePath);
    add(material.normalTexturePath);
    add(material.roughnessTexturePath);
    add(material.metallicTexturePath);
    add(material.ambientOcclusionTexturePath);
    add(material.emissiveTexturePath);
}

// クッキング用に、テクスチャごとの用途（色/法線/データ/2D）を集める。
// 用途で圧縮形式とsRGBが変わるため、参照スロットごとに記録する。
inline void CollectSceneTextureUsages(
    const Engine::Scene& scene,
    std::map<std::string, std::set<Engine::TextureUsage>>& usages) {
    const auto add = [&usages](const std::string& path, Engine::TextureUsage usage) {
        if (!path.empty()) {
            usages[path].insert(usage);
        }
    };
    for (const Engine::Entity& entity : scene.GetEntities()) {
        if (entity.meshRenderer) {
            add(entity.meshRenderer->texturePath, Engine::TextureUsage::Color);
            add(entity.meshRenderer->emissiveTexturePath, Engine::TextureUsage::Color);
            add(entity.meshRenderer->normalTexturePath, Engine::TextureUsage::Normal);
            add(entity.meshRenderer->roughnessTexturePath, Engine::TextureUsage::Data);
            add(entity.meshRenderer->metallicTexturePath, Engine::TextureUsage::Data);
            add(entity.meshRenderer->ambientOcclusionTexturePath,
                Engine::TextureUsage::Data);
        }
        if (entity.spriteRenderer) {
            add(entity.spriteRenderer->texturePath, Engine::TextureUsage::Sprite);
        }
        if (entity.particleEmitter) {
            add(entity.particleEmitter->texturePath, Engine::TextureUsage::Sprite);
        }
        if (entity.uiElement) {
            add(entity.uiElement->texturePath, Engine::TextureUsage::Sprite);
        }
    }
}

// マテリアルアセット内のテクスチャ用途を集める（クッキング用）。
inline void CollectMaterialTextureUsages(
    const std::string& materialJsonText,
    std::map<std::string, std::set<Engine::TextureUsage>>& usages) {
    Engine::MaterialData material;
    if (!Engine::ParseMaterialJson(materialJsonText, material)) {
        return;
    }
    const auto add = [&usages](const std::string& path, Engine::TextureUsage usage) {
        if (!path.empty()) {
            usages[path].insert(usage);
        }
    };
    add(material.baseColorTexturePath, Engine::TextureUsage::Color);
    add(material.emissiveTexturePath, Engine::TextureUsage::Color);
    add(material.normalTexturePath, Engine::TextureUsage::Normal);
    add(material.roughnessTexturePath, Engine::TextureUsage::Data);
    add(material.metallicTexturePath, Engine::TextureUsage::Data);
    add(material.ambientOcclusionTexturePath, Engine::TextureUsage::Data);
}

} // namespace MuDX::Editor
