#pragma once

#include "../Engine/Engine.h"
#include "../Graphics/SpriteBatch.h"
#include "../Graphics/TextRenderer.h"
#include "../Graphics/Texture.h"
#include "BreakoutScene.h"
#include "CoinScene.h"
#include "EditorScene.h"

namespace MuDX::App {

// メニューと各ゲームの画面遷移を管理する。
// メニュー: 上下キー+Enter / 1・2キー / クリックで選択、Escで終了。
// ゲーム中: Escでメニューへ戻る。
class Game {
public:
    bool Initialize(Engine::Engine& engine);
    void Update(float deltaTime);
    void Render();

private:
    enum class Screen {
        Menu,
        Breakout,
        CoinGame,
        Editor,
    };

    void UpdateMenu();
    void RenderMenu();
    void RenderFpsOverlay();
    void StartGame(Screen screen);
    void BackToMenu();
    // メニューの選択肢の矩形（左上座標と大きさ）を返す。
    void OptionRect(int index, float& outX, float& outY, float& outWidth, float& outHeight) const;

    Engine::Engine* m_engine = nullptr;
    Graphics::SpriteBatch m_spriteBatch;
    Graphics::TextRenderer m_textRenderer;
    Graphics::Texture m_whiteTexture;

    BreakoutScene m_breakout;
    CoinScene m_coinGame;
    EditorScene m_editor;

    Screen m_screen = Screen::Menu;
    int m_selected = 0;
    bool m_showFps = true; // F1キーで切り替える
};

} // namespace MuDX::App
