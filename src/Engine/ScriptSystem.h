#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "../Platform/Input.h"
#include "Scene.h"

namespace MuDX::Engine {

// Luaスクリプトの実行管理（Play / Player中のみ動く）。
//
// スクリプト側の約束:
// - グローバル関数 on_start() / on_update(dt) / on_collision(other) /
//   on_trigger(other) を定義すると、対応するタイミングで呼ばれる。
// - self が自分のエンティティ。self:move(x,y,z) などのメソッドが使える。
// - input.is_key_down("W") / input.is_key_pressed("Space") で入力を読む。
// - log("...") と print(...) はConsole（ログ）に出力される。
// - find_entity("名前") / create_entity("名前") で他エンティティを扱える。
// スクリプトでエラーが起きてもエンジンは止まらず、そのスクリプトだけ無効化される。
class ScriptSystem {
public:
    ScriptSystem();
    ~ScriptSystem();

    ScriptSystem(const ScriptSystem&) = delete;
    ScriptSystem& operator=(const ScriptSystem&) = delete;

    // スクリプト相対パスの解決基準フォルダ（エディタ: シーンのフォルダ、Player: exeのフォルダ）。
    void SetAssetBaseDirectory(const std::wstring& directory);

    // スクリプトを読み込み on_start を呼ぶ（Play開始 / Player起動時）。
    void Start(Scene& scene);
    // on_update を呼ぶ（固定タイムステップから呼ぶ。物理の前に実行する）。
    void Update(Scene& scene, float deltaTime, const Platform::Input& input);
    // 物理で発生した衝突イベントを on_collision / on_trigger へ通知する（物理の後に呼ぶ）。
    void DispatchCollisions(Scene& scene);
    // スクリプト実行を終了する（Stop / 終了時）。
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace MuDX::Engine
