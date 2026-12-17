#pragma once

#include <cstdint>
#include <optional>
#include <vector>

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

} // namespace detail

// playScene の指定エンティティの値を editScene の同IDエンティティへ書き戻す。
// IDはシーンJSONの往復と同一シーンファイルの再読み込みで安定するため、
// Play開始時のシーン（およびその再読み込み）に対してだけ使うこと。
inline PlayEditCopyResult CopyPlayValuesToEditScene(Engine::Scene& editScene,
                                                    const Engine::Scene& playScene,
                                                    const std::vector<std::uint32_t>& entityIds) {
    PlayEditCopyResult result;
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
    return result;
}

} // namespace MuDX::Editor
