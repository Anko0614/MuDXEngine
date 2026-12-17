// MuDXエディタのエントリポイント。
// シーンを編集・保存・再生し、ゲームとしてビルドできる。

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "../Core/Log.h"
#include "../Engine/Engine.h"
#include "EditorScene.h"

int main() {
    // ファイルダイアログ（COM）用に初期化する。
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    MuDX::Engine::EngineConfig config;
    config.title = L"MuDX Editor";
    config.width = 1600;
    config.height = 900;
    config.clearColor = {0.05f, 0.06f, 0.10f, 1.0f};
    config.exitOnEscape = false; // Escはエディタ側で使う

    MuDX::Engine::Engine engine;
    if (!engine.Initialize(config)) {
        MuDX::Core::LogError("Engine initialization failed");
        CoUninitialize();
        return 1;
    }

    MuDX::Editor::EditorScene editor;
    if (!editor.Initialize(engine)) {
        MuDX::Core::LogError("Editor initialization failed");
        CoUninitialize();
        return 1;
    }

    const int result = engine.Run(
        [&editor](float deltaTime) { editor.Update(deltaTime); },
        [&editor]() { editor.Render(); },
        [&editor](float deltaTime) { editor.FrameUpdate(deltaTime); },
        [&editor]() { editor.AfterPresent(); });

    CoUninitialize();
    return result;
}
