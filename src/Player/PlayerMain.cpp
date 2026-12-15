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
    MuDX::Engine::EngineConfig config;
    config.title = L"MuDX Game";
    config.width = 1280;
    config.height = 720;
    config.clearColor = {0.05f, 0.06f, 0.10f, 1.0f};
    config.exitOnEscape = true;

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        return 1;
    }

    const std::wstring scenePath =
        argc > 1 ? AnsiToWide(argv[1]) : GetExeDirectory() + L"\\scene.json";

    MuDX::Player::PlayerApp player;
    if (!player.Initialize(engine, scenePath)) {
        MuDX::Core::LogError("Player initialization failed");
        return 1;
    }

    return engine.Run(
        [&player](float deltaTime) { player.Update(deltaTime); },
        [&player]() { player.Render(); });
}
