#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../Core/Log.h"
#include "../Engine/Scene.h"

namespace MuDX::Editor {

// Play中の値を編集シーンへ書き戻す処理（「Copy to Edit Scene」）。
// 書き戻すのは値（Transformと、両シーンに存在するコンポーネント）だけであり、
// 構造（エンティティの追加・削除、親子関係、名前、プレハブリンク）は変えない。
// Play中にスクリプトで削除されたエンティティ等、対応が取れないものは
// skipped へ入れて報告する。
struct PlayEditCopyResult {
    int copied = 0;                            // 書き戻したエンティティ数
    std::vector<std::uint32_t> skipped;        // 対応が取れず飛ばしたエンティティID
};

namespace detail {

// 両方に存在するコンポーネントだけをコピーする（構造は変えない）。
template <typename Component>
void CopyComponentIfBoth(std::optional<Component>& destination,
                         const std::optional<Component>& source) {
    if (destination && source) {
        destination = source;
    }
}

// IK対象名の解決先が編集シーンに無ければ空へ落として警告する
// （Play中に生成されたエンティティへの参照を持ち帰って宙に浮かせない）。
inline void DropDanglingIkTargetNames(Engine::Scene& editScene, Engine::Entity& destination) {
    if (!destination.animator) {
        return;
    }
    Engine::AnimatorComponent& animator = *destination.animator;
    const auto dropIfDangling = [&editScene, &destination](std::string& targetName) {
        if (!targetName.empty() && editScene.FindEntityByName(targetName) == nullptr) {
            Core::LogWarning("Editor: copy to edit scene dropped IK target '" + targetName +
                             "' of entity '" + destination.name +
                             "' (not found in the edit scene)");
            targetName.clear();
        }
    };
    dropIfDangling(animator.lookAtTargetName);
    for (Engine::IkChain& chain : animator.ikChains) {
        dropIfDangling(chain.targetName);
    }
}

} // namespace detail

// シーンパス比較用の正規化。区切り文字を '/' へ揃え、"./" と重複した
// 区切りを取り除く（"assets/./a.json" と "assets/a.json" を同一視する）。
inline std::string NormalizePlayScenePath(const std::string& path) {
    std::string normalized;
    normalized.reserve(path.size());
    for (char c : path) {
        normalized.push_back(c == '\\' ? '/' : c);
    }
    std::string result;
    result.reserve(normalized.size());
    std::size_t i = 0;
    while (i < normalized.size()) {
        if (normalized.compare(i, 2, "./") == 0 &&
            (result.empty() || result.back() == '/')) {
            i += 2; // "./" セグメントを取り除く
            continue;
        }
        if (normalized[i] == '/' && !result.empty() && result.back() == '/') {
            ++i; // 重複した区切りを取り除く
            continue;
        }
        result.push_back(normalized[i]);
        ++i;
    }
    return result;
}

// playScene の指定エンティティの値を editScene の同IDエンティティへ書き戻す。
// IDはシーンJSONの往復と同一シーンファイルの再読み込みで安定するため、
// Play開始時のシーン（およびその再読み込み）に対してだけ使うこと。
inline PlayEditCopyResult CopyPlayValuesToEditScene(Engine::Scene& editScene,
                                                    const Engine::Scene& playScene,
                                                    const std::vector<std::uint32_t>& entityIds) {
    PlayEditCopyResult result;
    // コピー前のメインカメラを覚えておく（メインが0件になった場合の復元用）。
    const Engine::Entity* preCopyMain = editScene.FindMainCamera();
    const std::uint32_t preCopyMainId = preCopyMain ? preCopyMain->id : 0;
    for (std::uint32_t id : entityIds) {
        const Engine::Entity* source = playScene.FindEntity(id);
        Engine::Entity* destination = editScene.FindEntity(id);
        if (!source || !destination) {
            result.skipped.push_back(id);
            continue;
        }
        destination->transform = source->transform;
        detail::CopyComponentIfBoth(destination->meshRenderer, source->meshRenderer);
        detail::CopyComponentIfBoth(destination->spriteRenderer, source->spriteRenderer);
        detail::CopyComponentIfBoth(destination->textRenderer, source->textRenderer);
        detail::CopyComponentIfBoth(destination->light, source->light);
        detail::CopyComponentIfBoth(destination->camera, source->camera);
        detail::CopyComponentIfBoth(destination->rotator, source->rotator);
        detail::CopyComponentIfBoth(destination->collider, source->collider);
        detail::CopyComponentIfBoth(destination->rigidbody, source->rigidbody);
        detail::CopyComponentIfBoth(destination->script, source->script);
        detail::CopyComponentIfBoth(destination->audioSource, source->audioSource);
        detail::CopyComponentIfBoth(destination->particleEmitter, source->particleEmitter);
        detail::CopyComponentIfBoth(destination->animator, source->animator);
        detail::CopyComponentIfBoth(destination->uiElement, source->uiElement);
        detail::DropDanglingIkTargetNames(editScene, *destination);
        // メインカメラは1件だけという不変条件を保つ
        // （Play中に切り替えたメインカメラを持ち帰っても二重にならないように）。
        if (destination->camera && destination->camera->isMain) {
            for (Engine::Entity& other : editScene.GetEntities()) {
                if (other.id != destination->id && other.camera) {
                    other.camera->isMain = false;
                }
            }
        }
        ++result.copied;
    }
    // 降格された旧メインだけをコピーした場合などにメインが0件になったら、
    // Playシーンのメインカメラに対応する編集側エンティティをメインにする。
    // 対応が無ければコピー前のメインを維持する（カメラがあるのに
    // メインが0件のシーンを作らない）。
    if (editScene.FindMainCamera() == nullptr) {
        bool restored = false;
        if (const Engine::Entity* playMain = playScene.FindMainCamera()) {
            if (Engine::Entity* counterpart = editScene.FindEntity(playMain->id)) {
                if (counterpart->camera) {
                    counterpart->camera->isMain = true;
                    restored = true;
                }
            }
        }
        if (!restored && preCopyMainId != 0) {
            if (Engine::Entity* previous = editScene.FindEntity(preCopyMainId)) {
                if (previous->camera) {
                    previous->camera->isMain = true;
                }
            }
        }
    }
    return result;
}

} // namespace MuDX::Editor
