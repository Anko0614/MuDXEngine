#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../Platform/Input.h"
#include "Scene.h"

namespace MuDX::Engine {

class AnimationSystem;
class AudioSystem;
class ParticleSystem;
class ScreenUiSystem;

// C#スクリプトの実行管理（Play / Player中のみ動く）。
//
// スクリプトは MuDX.Scripting の ScriptBehaviour を継承したクラスで書く。
// クラス名は .cs ファイル名と一致させる（例: PlayerMove.cs に class PlayerMove）。
// OnStart / OnUpdate / OnCollision / OnTrigger が対応するタイミングで呼ばれる。
//
// 実行基盤は .NET (CoreCLR) をネイティブ側からホストする方式で、
// スクリプトのコンパイルは Roslyn（MuDX.Scripting 内）で行う。
// .NET 8 ランタイムが見つからない場合はエラーをログに出し、スクリプトなしで続行する。
// スクリプトで例外が起きてもエンジンは止まらず、そのスクリプトだけ無効化される。
class ScriptSystem {
public:
    // スクリプトの取得方法。エディタは .cs をコンパイルし、Playerはコンパイル済みDLLを読む。
    enum class Mode {
        CompileSources,
        LoadPrebuilt,
    };

    ScriptSystem();
    ~ScriptSystem();

    ScriptSystem(const ScriptSystem&) = delete;
    ScriptSystem& operator=(const ScriptSystem&) = delete;

    void SetMode(Mode mode);
    // スクリプト相対パスの解決基準フォルダ（エディタ: シーンのフォルダ、Player: exeのフォルダ）。
    void SetAssetBaseDirectory(const std::wstring& directory);
    // スクリプトからの音声再生に使う（Audio.Play など）。
    void SetAudioSystem(AudioSystem* audio);
    // スクリプトからのパーティクル放出に使う。
    void SetParticleSystem(ParticleSystem* particles);
    // スクリプトからのブレンドシェイプ操作に使う。
    void SetAnimationSystem(AnimationSystem* animation);
    // スクリプトからの画面固定UI状態参照（ボタン状態）に使う。
    void SetScreenUiSystem(ScreenUiSystem* screenUi);
    // コンパイル済みスクリプトDLLのパス（Build Game のコピー元）。
    std::wstring GetCompiledAssemblyPath() const;

    // シーンが参照する .cs をコンパイルする（Build Game 用。成功で true）。
    bool CompileScripts(Scene& scene);
    // 指定された .cs 群（アセット基準の相対パス）をまとめてコンパイルする（複数シーン用）。
    bool CompileScriptPaths(const std::vector<std::string>& relativePaths);
    // スクリプトを読み込み OnStart を呼ぶ（Play開始 / Player起動時）。
    // input を渡すと OnStart の中でも入力が読める。
    void Start(Scene& scene, const Platform::Input* input = nullptr);
    // スクリプトからのシーン遷移要求を取り出す。要求があれば true を返し、
    // outPath に遷移先（アセット基準の相対パス。空なら現在のシーンの再読み込み）を入れる。
    bool ConsumeSceneLoadRequest(std::string& outPath);
    // OnUpdate を呼ぶ（固定タイムステップから呼ぶ。物理の前に実行する）。
    void Update(Scene& scene, float deltaTime, const Platform::Input& input);
    // 物理で発生した衝突イベントを OnCollision / OnTrigger へ通知する（物理の後に呼ぶ）。
    void DispatchCollisions(Scene& scene);
    // 画面固定UIボタンのクリックを全スクリプトの OnUiButtonClick へ通知する。
    // clickedButtonIds はクリックされたボタンのエンティティID列。
    void DispatchUiClicks(Scene& scene, const std::vector<std::uint32_t>& clickedButtonIds);
    // スクリプト実行を終了する（Stop / 終了時）。
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace MuDX::Engine
