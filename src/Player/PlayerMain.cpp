// MuDXプレイヤーのエントリポイント。
// エディタの「Build Game」で出力される実行ファイルの実体。
// 実行ファイルと同じフォルダの scene.json を読み込む（引数でシーン指定も可能）。

#include <filesystem>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "../Engine/Project.h"
#include "PlayerApp.h"

namespace {

std::wstring GetExeDirectory() {
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path().wstring();
}

std::wstring AnsiToWide(const char* text) {
    const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, -1, result.data(), length);
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

} // namespace

int main(int argc, char* argv[]) {
    const std::wstring exeDirectory = GetExeDirectory();

    // プロジェクト形式（project.json）があれば、名前・ウィンドウサイズ・開始シーンを使う。
    MuDX::Engine::ProjectSettings project;
    const bool projectMode = argc <= 1 &&
                             MuDX::Engine::LoadProjectSettings(
                                 std::filesystem::path(exeDirectory) / L"project.json", project);

    MuDX::Engine::EngineConfig config;
    config.title = L"MuDX Game";
    config.width = 1280;
    config.height = 720;
    config.clearColor = {0.05f, 0.06f, 0.10f, 1.0f};
    config.exitOnEscape = true;
    if (projectMode) {
        config.width = project.windowWidth;
        config.height = project.windowHeight;
        config.msaaSamples = project.msaaSamples;
    }

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        return 1;
    }

    std::wstring baseDirectory = exeDirectory;
    std::string startScene = "scene.json";
    std::string titleOverride;
    if (argc > 1) {
        // 引数でシーンが指定された場合は、そのフォルダを基準にする。
        const std::filesystem::path scenePath(AnsiToWide(argv[1]));
        baseDirectory = scenePath.parent_path().wstring();
        startScene = scenePath.filename().string();
    } else if (projectMode) {
        startScene = project.startScene;
        titleOverride = project.name;
    }

    MuDX::Player::PlayerApp player;
    if (!player.Initialize(engine, baseDirectory, startScene, titleOverride)) {
        MuDX::Core::LogError("Player initialization failed");
        return 1;
    }

    return engine.Run(
        [&player](float deltaTime) { player.Update(deltaTime); },
        [&player]() { player.Render(); },
        [&player](float deltaTime) { player.FrameUpdate(deltaTime); });
}
