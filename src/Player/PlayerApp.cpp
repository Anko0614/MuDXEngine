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

bool PlayerApp::Initialize(Engine::Engine& engine, const std::wstring& scenePath) {
    m_engine = &engine;

    if (!m_sceneRenderer.Initialize(engine.GetGraphics())) {
        return false;
    }
    // アセットの相対パスはシーンファイルのあるフォルダを基準に解決する。
    m_sceneRenderer.SetAssetBaseDirectory(
        std::filesystem::path(scenePath).parent_path().wstring());
    m_scriptSystem.SetAssetBaseDirectory(
        std::filesystem::path(scenePath).parent_path().wstring());
    // Playerはコンパイル済み GameScripts.dll を読む（.csのコンパイルはエディタ側で行う）。
    m_scriptSystem.SetMode(Engine::ScriptSystem::Mode::LoadPrebuilt);

    std::ifstream stream(std::filesystem::path(scenePath), std::ios::binary);
    if (stream) {
        const std::string text((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
        if (!m_scene.Deserialize(text)) {
            Core::LogError("Failed to load scene; using default scene");
            m_scene.CreateDefaultScene();
        }
    } else {
        Core::LogInfo("scene.json not found; using default scene");
        m_scene.CreateDefaultScene();
    }

    engine.GetWindow().SetTitle(Utf8ToWide(m_scene.name));
    m_scriptSystem.Start(m_scene);
    Core::LogInfo("MuDX Player initialized");
    return true;
}

void PlayerApp::Update(float deltaTime) {
    // スクリプト（入力→速度設定など）→ 物理 → 衝突通知、の順で進める。
    m_scriptSystem.Update(m_scene, deltaTime, m_engine->GetInput());
    m_scene.Update(deltaTime);
    m_scriptSystem.DispatchCollisions(m_scene);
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
    m_sceneRenderer.Render(m_scene, view, projection, 0, false);
}

} // namespace MuDX::Player
