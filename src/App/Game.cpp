#include "Game.h"

#include <cstdint>
#include <string>

#include "../Core/Log.h"

namespace MuDX::App {

namespace {

constexpr const char* kOptionLabels[] = {"1 BREAKOUT", "2 COIN COLLECT"};
constexpr int kOptionCount = 2;
constexpr float kOptionScale = 4.0f;
constexpr float kOptionHeight = 48.0f;

} // namespace

bool Game::Initialize(Engine::Engine& engine) {
    m_engine = &engine;

    if (!m_spriteBatch.Initialize(engine.GetGraphics())) {
        return false;
    }
    if (!m_textRenderer.Initialize(engine.GetGraphics())) {
        return false;
    }
    const std::uint8_t pixel[] = {255, 255, 255, 255};
    if (!m_whiteTexture.CreateFromPixels(engine.GetGraphics().GetDevice(), pixel, 1, 1)) {
        return false;
    }
    if (!m_breakout.Initialize(engine.GetGraphics(), engine.GetInput())) {
        return false;
    }
    if (!m_coinGame.Initialize(engine.GetGraphics(), engine.GetInput())) {
        return false;
    }

    Core::LogInfo("Game initialized");
    return true;
}

void Game::OptionRect(int index, float& outX, float& outY, float& outWidth, float& outHeight) const {
    const float width = static_cast<float>(m_engine->GetGraphics().GetWidth());
    const float height = static_cast<float>(m_engine->GetGraphics().GetHeight());
    const float textWidth = m_textRenderer.MeasureText(kOptionLabels[index], kOptionScale);
    outWidth = textWidth + 48.0f;
    outHeight = kOptionHeight;
    outX = (width - outWidth) * 0.5f;
    outY = height * 0.5f - 40.0f + index * (kOptionHeight + 16.0f);
}

void Game::StartGame(Screen screen) {
    if (screen == Screen::Breakout) {
        m_breakout.Reset();
    } else if (screen == Screen::CoinGame) {
        m_coinGame.Reset();
    }
    m_screen = screen;
}

void Game::UpdateMenu() {
    Platform::Input& input = m_engine->GetInput();

    if (input.IsKeyPressed(Platform::Key::Escape)) {
        m_engine->RequestExit();
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Up) || input.IsKeyPressed(Platform::Key::W)) {
        m_selected = (m_selected + kOptionCount - 1) % kOptionCount;
    }
    if (input.IsKeyPressed(Platform::Key::Down) || input.IsKeyPressed(Platform::Key::S)) {
        m_selected = (m_selected + 1) % kOptionCount;
    }
    if (input.IsKeyPressed(Platform::Key::Num1)) {
        StartGame(Screen::Breakout);
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Num2)) {
        StartGame(Screen::CoinGame);
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Enter) || input.IsKeyPressed(Platform::Key::Space)) {
        StartGame(m_selected == 0 ? Screen::Breakout : Screen::CoinGame);
        return;
    }

    // マウスクリックで選択肢を選ぶ。
    const Core::Vec2 mouse = input.GetMousePosition();
    for (int i = 0; i < kOptionCount; ++i) {
        float x, y, w, h;
        OptionRect(i, x, y, w, h);
        const bool inside = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
        if (inside) {
            m_selected = i;
            if (input.IsMouseButtonPressed(0)) {
                StartGame(i == 0 ? Screen::Breakout : Screen::CoinGame);
                return;
            }
        }
    }
}

void Game::Update(float deltaTime) {
    if (m_screen == Screen::Menu) {
        UpdateMenu();
        return;
    }

    if (m_engine->GetInput().IsKeyPressed(Platform::Key::Escape)) {
        m_screen = Screen::Menu;
        return;
    }

    if (m_screen == Screen::Breakout) {
        m_breakout.Update(deltaTime);
    } else {
        m_coinGame.Update(deltaTime);
    }
}

void Game::RenderMenu() {
    const float width = static_cast<float>(m_engine->GetGraphics().GetWidth());
    const float height = static_cast<float>(m_engine->GetGraphics().GetHeight());
    const Core::Color titleColor{0.90f, 0.95f, 1.0f, 1.0f};
    const Core::Color accentColor{0.35f, 0.55f, 0.90f, 1.0f};

    m_spriteBatch.Begin();

    const std::string title = "MUDXENGINE";
    m_textRenderer.DrawText(m_spriteBatch, title,
                            {(width - m_textRenderer.MeasureText(title, 6.0f)) * 0.5f, height * 0.5f - 180.0f},
                            6.0f, titleColor);
    const std::string subtitle = "SELECT GAME";
    m_textRenderer.DrawText(m_spriteBatch, subtitle,
                            {(width - m_textRenderer.MeasureText(subtitle, 3.0f)) * 0.5f, height * 0.5f - 110.0f},
                            3.0f, {0.65f, 0.75f, 0.90f, 1.0f});

    for (int i = 0; i < kOptionCount; ++i) {
        float x, y, w, h;
        OptionRect(i, x, y, w, h);
        if (i == m_selected) {
            m_spriteBatch.Draw(m_whiteTexture, {x, y}, {w, h}, accentColor);
        }
        const float textWidth = m_textRenderer.MeasureText(kOptionLabels[i], kOptionScale);
        m_textRenderer.DrawText(m_spriteBatch, kOptionLabels[i],
                                {(width - textWidth) * 0.5f, y + (h - 7.0f * kOptionScale) * 0.5f},
                                kOptionScale, titleColor);
    }

    const std::string footer = "UP DOWN + ENTER / CLICK    ESC: EXIT";
    m_textRenderer.DrawText(m_spriteBatch, footer,
                            {(width - m_textRenderer.MeasureText(footer, 2.0f)) * 0.5f, height - 48.0f},
                            2.0f, {0.55f, 0.65f, 0.80f, 1.0f});

    m_spriteBatch.End();
}

void Game::Render() {
    if (m_screen == Screen::Menu) {
        RenderMenu();
        return;
    }

    if (m_screen == Screen::Breakout) {
        m_breakout.Render();
    } else {
        m_coinGame.Render();
    }

    // メニューへ戻る案内を小さく表示する。
    const float width = static_cast<float>(m_engine->GetGraphics().GetWidth());
    const float height = static_cast<float>(m_engine->GetGraphics().GetHeight());
    const std::string hint = "ESC: MENU";
    m_spriteBatch.Begin();
    m_textRenderer.DrawText(m_spriteBatch, hint,
                            {width - 16.0f - m_textRenderer.MeasureText(hint, 2.0f), height - 28.0f},
                            2.0f, {0.55f, 0.65f, 0.80f, 0.9f});
    m_spriteBatch.End();
}

} // namespace MuDX::App
