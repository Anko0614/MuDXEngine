#pragma once

#include <set>
#include <string>
#include <vector>

#include "../Engine/Scene.h"

namespace MuDX::Editor {

// Build Game 用に、シーンが参照するアセットとスクリプトを集める。
// スカイボックスのパノラマ画像はシーン共通設定からの参照であり、
// エンティティ走査だけでは漏れるため、ここで合わせて集める
// （実ImGuiハーネス外の単体テストでそのまま検証できるよう分離した）。
inline void CollectSceneAssetPaths(const Engine::Scene& scene,
                                   std::set<std::string>& assetPaths,
                                   std::vector<std::string>& scriptPaths) {
    if (scene.sky.enabled && scene.sky.useTexture && !scene.sky.texturePath.empty()) {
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

} // namespace MuDX::Editor
