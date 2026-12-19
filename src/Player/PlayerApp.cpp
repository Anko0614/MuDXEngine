#include "PlayerApp.h"

#include <filesystem>
#include <fstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "../Core/Log.h"
#include "../Core/Math.h"

namespace MuDX::Player {

namespace {

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), length);
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

} // namespace

bool PlayerApp::Initialize(Engine::Engine& engine, const std::wstring& baseDirectory,
                           const std::string& startScene, const std::string& titleOverride) {
    m_engine = &engine;
    m_baseDirectory = baseDirectory;

    if (!m_sceneRenderer.Initialize(engine.GetGraphics())) {
        return false;
    }
    // アセットの相対パスはプロジェクトフォルダを基準に解決する。
    m_sceneRenderer.SetAssetBaseDirectory(baseDirectory);
    // Playerは配布フォルダへキャッシュを書かない（同梱済みの
    // クックデータを読むだけにする。無ければ原本から変換する）。
    m_sceneRenderer.SetImportCacheWriteEnabled(false);
    m_scriptSystem.SetAssetBaseDirectory(baseDirectory);
    m_animationSystem.SetAssetBaseDirectory(baseDirectory);
    engine.GetAudio().SetAssetBaseDirectory(baseDirectory);
    m_scriptSystem.SetAudioSystem(&engine.GetAudio());
    m_scriptSystem.SetParticleSystem(&m_particleSystem);
    m_scriptSystem.SetAnimationSystem(&m_animationSystem);
    m_scriptSystem.SetScreenUiSystem(&m_screenUi);
    // Playerではルートモーションをエンティティへ適用する。
    m_animationSystem.SetApplyRootMotionToEntities(true);
    // Playerはコンパイル済み GameScripts.dll を読む（.csのコンパイルはエディタ側で行う）。
    m_scriptSystem.SetMode(Engine::ScriptSystem::Mode::LoadPrebuilt);

    if (!LoadScene(startScene)) {
        Core::LogInfo("start scene not loaded; using default scene");
        m_scene.CreateDefaultScene();
        m_currentScenePath.clear();
        // スクリプトのStart()より先にシステム側を開始する。
        m_particleSystem.StartScene(m_scene);
        m_animationSystem.StartScene(m_scene);
        engine.GetAudio().PlaySceneSources(m_scene);
        m_scriptSystem.Start(m_scene, &engine.GetInput());
    }

    engine.GetWindow().SetTitle(
        Utf8ToWide(titleOverride.empty() ? m_scene.name : titleOverride));
    Core::LogInfo("MuDX Player initialized");
    return true;
}

bool PlayerApp::LoadScene(const std::string& relativePath) {
    const std::filesystem::path sceneFile =
        std::filesystem::path(m_baseDirectory) /
        std::filesystem::path(std::u8string(relativePath.begin(), relativePath.end()));
    std::ifstream stream(sceneFile, std::ios::binary);
    if (!stream) {
        Core::LogError("Scene file not found: " + relativePath);
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    m_scriptSystem.Stop();
    m_screenUi.Reset();
    m_engine->GetInput().SetUiMouseConsumed(false);
    m_engine->GetAudio().StopAll();
    // 前シーンの入力（遷移のきっかけになったキー押下やマウス移動量）が
    // 新シーンの Start / 最初のステップへ混入しないよう破棄する。
    m_engine->GetInput().ClearStepState();
    if (!m_scene.Deserialize(text)) {
        Core::LogError("Failed to load scene: " + relativePath);
        return false;
    }
    m_currentScenePath = relativePath;
    // スクリプトのStart()でのアニメーションパラメータ設定等が
    // システム側の開始処理で消えないよう、システム側を先に開始する。
    m_particleSystem.StartScene(m_scene);
    m_animationSystem.StartScene(m_scene);
    m_engine->GetAudio().PlaySceneSources(m_scene);
    m_scriptSystem.Start(m_scene, &m_engine->GetInput());
    return true;
}

void PlayerApp::FrameUpdate(float deltaTime) {
    (void)deltaTime;
    Platform::Input& input = m_engine->GetInput();
    const Core::Vec2 mouse = input.GetMousePosition();
    const float screenWidth = static_cast<float>(m_engine->GetGraphics().GetWidth());
    const float screenHeight = static_cast<float>(m_engine->GetGraphics().GetHeight());
    const bool mouseInside =
        mouse.x >= 0.0f && mouse.y >= 0.0f && mouse.x < screenWidth && mouse.y < screenHeight;
    m_screenUi.Update(m_scene, screenWidth, screenHeight, mouse.x, mouse.y, mouseInside,
                      input.IsMouseButtonPhysicallyDown(Platform::MouseButton::Left),
                      input.IsMouseButtonPressed(Platform::MouseButton::Left),
                      input.IsMouseButtonReleased(Platform::MouseButton::Left));
    // ボタン押下が始まったフレームは、蓄積済みのステップ入力も捨てる
    // （押下前の移動量やボタン状態がゲーム側へ漏れないように）。
    if (m_screenUi.PressStartedThisFrame()) {
        input.SuppressMouseUntilRelease();
    }
    input.SetUiMouseConsumed(m_screenUi.ConsumedMouse());
    // クリックはフレーム単位で通知する（シーン遷移はステップ側で処理される）。
    m_scriptSystem.DispatchUiClicks(m_scene, m_screenUi.ConsumeClicks());
}

void PlayerApp::Update(float deltaTime) {
    // スクリプト（入力→速度設定など）→ アニメーション → 物理 → 衝突通知、の順で進める。
    // ルートモーションのエンティティ移動を物理より前に適用し、
    // めり込みが同じステップで押し戻されるようにする（エディタPlayと同じ順序）。
    m_scriptSystem.Update(m_scene, deltaTime, m_engine->GetInput());
    m_animationSystem.Update(m_scene, deltaTime);
    m_scene.Update(deltaTime);
    m_particleSystem.Update(m_scene, deltaTime);
    m_scriptSystem.DispatchCollisions(m_scene);
    // スクリプトからのシーン遷移要求があれば、ステップの終わりに差し替える。
    std::string loadPath;
    if (m_scriptSystem.ConsumeSceneLoadRequest(loadPath)) {
        const std::string target = loadPath.empty() ? m_currentScenePath : loadPath;
        if (!target.empty() && !LoadScene(target)) {
            // 読み込み失敗時は現在のシーンのスクリプトを再開する。
            m_particleSystem.StartScene(m_scene);
            m_animationSystem.StartScene(m_scene);
            m_engine->GetAudio().PlaySceneSources(m_scene);
            m_scriptSystem.Start(m_scene, &m_engine->GetInput());
        }
        // 遷移を消費したフレームは残りステップを実行しない。
        m_engine->StopRemainingStepsThisFrame();
    }
}

void PlayerApp::Render() {
    const float aspect = static_cast<float>(m_engine->GetGraphics().GetWidth()) /
                         static_cast<float>(m_engine->GetGraphics().GetHeight());
    Core::Mat4 view;
    Core::Mat4 projection;
    if (!m_scene.GetMainCameraProjection(aspect, view, projection)) {
        // メインカメラがない場合は既定の視点で描く。
        view = Core::Mat4LookAtLH({0.0f, 2.0f, -6.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        projection = Core::Mat4PerspectiveFovLH(1.0471975f, aspect, 0.1f, 200.0f);
    }
    m_sceneRenderer.Render(m_scene, view, projection, {}, false, false, &m_particleSystem,
                           &m_animationSystem, &m_screenUi, true, m_engine->GetClearColor());
}

} // namespace MuDX::Player
