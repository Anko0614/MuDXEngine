#include "Game.h"

#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>

#include "../Core/Log.h"

namespace MuDX::App {

namespace {

constexpr const char* kOptionLabels[] = {"1 BREAKOUT", "2 COIN COLLECT", "3 EDITOR"};
constexpr int kOptionCount = 3;
constexpr float kOptionScale = 4.0f;
constexpr float kOptionHeight = 48.0f;

// メニューの効果音。
const Platform::Note kDecideSound[] = {
    {Platform::MidiToFrequency(72), 0.07f}, {Platform::MidiToFrequency(79), 0.07f},
    {Platform::MidiToFrequency(84), 0.12f}};

// BGM（コード生成のループ曲）。8分音符単位、4小節で1ループ。
constexpr float kEighthNote = 0.22f;
Platform::Note MakeNote(int midiNote) {
    return {midiNote > 0 ? Platform::MidiToFrequency(midiNote) : 0.0f, kEighthNote};
}
const Platform::Note kBgmMelody[] = {
    // Cメジャー
    MakeNote(76), MakeNote(79), MakeNote(84), MakeNote(79),
    MakeNote(76), MakeNote(79), MakeNote(81), MakeNote(79),
    // Fメジャー
    MakeNote(77), MakeNote(81), MakeNote(84), MakeNote(81),
    MakeNote(77), MakeNote(76), MakeNote(74), MakeNote(76),
    // Gメジャー
    MakeNote(74), MakeNote(79), MakeNote(83), MakeNote(79),
    MakeNote(81), MakeNote(83), MakeNote(86), MakeNote(83),
    // Cメジャー（最後は休符でループへつなぐ）
    MakeNote(84), MakeNote(81), MakeNote(79), MakeNote(76),
    MakeNote(74), MakeNote(76), MakeNote(72), MakeNote(0),
};
const Platform::Note kBgmBass[] = {
    MakeNote(48), MakeNote(55), MakeNote(48), MakeNote(55),
    MakeNote(48), MakeNote(55), MakeNote(48), MakeNote(55),
    MakeNote(53), MakeNote(60), MakeNote(53), MakeNote(60),
    MakeNote(53), MakeNote(60), MakeNote(53), MakeNote(60),
    MakeNote(55), MakeNote(62), MakeNote(55), MakeNote(62),
    MakeNote(55), MakeNote(62), MakeNote(55), MakeNote(62),
    MakeNote(48), MakeNote(55), MakeNote(48), MakeNote(55),
    MakeNote(48), MakeNote(55), MakeNote(43), MakeNote(48),
};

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
    if (!m_breakout.Initialize(engine.GetGraphics(), engine.GetInput(), engine.GetAudio())) {
        return false;
    }
    if (!m_coinGame.Initialize(engine.GetGraphics(), engine.GetInput(), engine.GetAudio())) {
        return false;
    }
    if (!m_editor.Initialize(engine)) {
        return false;
    }

    // BGMを開始する（メニューとゲームで共通）。
    engine.GetAudio().StartBgm(kBgmMelody, std::size(kBgmMelody),
                               kBgmBass, std::size(kBgmBass), 0.16f, 0.20f);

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
    m_engine->GetAudio().PlayNotes(kDecideSound, std::size(kDecideSound),
                                   Platform::Waveform::Square, 0.30f);
    if (screen == Screen::Breakout) {
        m_breakout.Reset();
    } else if (screen == Screen::CoinGame) {
        m_coinGame.Reset();
    } else if (screen == Screen::Editor) {
        m_editor.SetActive(true);
    }
    m_screen = screen;
}

void Game::BackToMenu() {
    if (m_screen == Screen::Editor) {
        m_editor.SetActive(false);
    }
    m_screen = Screen::Menu;
}

void Game::UpdateMenu() {
    Platform::Input& input = m_engine->GetInput();

    if (input.IsKeyPressed(Platform::Key::Escape)) {
        m_engine->RequestExit();
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Up) || input.IsKeyPressed(Platform::Key::W)) {
        m_selected = (m_selected + kOptionCount - 1) % kOptionCount;
        m_engine->GetAudio().PlayTone(880.0f, 0.05f, Platform::Waveform::Square, 0.25f);
    }
    if (input.IsKeyPressed(Platform::Key::Down) || input.IsKeyPressed(Platform::Key::S)) {
        m_selected = (m_selected + 1) % kOptionCount;
        m_engine->GetAudio().PlayTone(880.0f, 0.05f, Platform::Waveform::Square, 0.25f);
    }
    if (input.IsKeyPressed(Platform::Key::Num1)) {
        StartGame(Screen::Breakout);
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Num2)) {
        StartGame(Screen::CoinGame);
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Num3)) {
        StartGame(Screen::Editor);
        return;
    }
    if (input.IsKeyPressed(Platform::Key::Enter) || input.IsKeyPressed(Platform::Key::Space)) {
        StartGame(m_selected == 0 ? Screen::Breakout
                                  : (m_selected == 1 ? Screen::CoinGame : Screen::Editor));
        return;
    }

    // マウスクリックで選択肢を選ぶ。
    const Core::Vec2 mouse = input.GetMousePosition();
    for (int i = 0; i < kOptionCount; ++i) {
        float x, y, w, h;
        OptionRect(i, x, y, w, h);
        const bool inside = mouse.x >= x && mouse.x <= x + w && mouse.y >= y && mouse.y <= y + h;
        if (inside) {
            if (m_selected != i) {
                m_engine->GetAudio().PlayTone(880.0f, 0.05f, Platform::Waveform::Square, 0.25f);
            }
            m_selected = i;
            if (input.IsMouseButtonPressed(0)) {
                StartGame(i == 0 ? Screen::Breakout
                                 : (i == 1 ? Screen::CoinGame : Screen::Editor));
                return;
            }
        }
    }
}

void Game::Update(float deltaTime) {
    // どの画面でも有効な切り替え: F1でFPS表示、Mでミュート。
    // エディタで文字入力中は、入力文字と競合しないよう切り替えを止める。
    Platform::Input& input = m_engine->GetInput();
    const bool editorTyping = m_screen == Screen::Editor && m_editor.WantsKeyboardCapture();
    if (!editorTyping && input.IsKeyPressed(Platform::Key::F1)) {
        m_showFps = !m_showFps;
    }
    if (!editorTyping && input.IsKeyPressed(Platform::Key::M)) {
        Platform::AudioPlayer& audio = m_engine->GetAudio();
        audio.SetMuted(!audio.IsMuted());
    }

    if (m_screen == Screen::Menu) {
        UpdateMenu();
        return;
    }

    if (m_screen == Screen::Editor) {
        // エディタで文字入力中はEscで戻らない（入力のキャンセルに使う）。
        if (m_editor.ConsumeBackToMenuRequest() ||
            (m_engine->GetInput().IsKeyPressed(Platform::Key::Escape) &&
             !m_editor.WantsKeyboardCapture())) {
            BackToMenu();
            return;
        }
        m_editor.Update(deltaTime);
        return;
    }

    if (m_engine->GetInput().IsKeyPressed(Platform::Key::Escape)) {
        BackToMenu();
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

    const std::string footer = "UP DOWN + ENTER / CLICK    ESC: EXIT    F1: FPS  M: MUTE";
    m_textRenderer.DrawText(m_spriteBatch, footer,
                            {(width - m_textRenderer.MeasureText(footer, 2.0f)) * 0.5f, height - 48.0f},
                            2.0f, {0.55f, 0.65f, 0.80f, 1.0f});

    m_spriteBatch.End();
}

void Game::RenderFpsOverlay() {
    if (!m_showFps) {
        return;
    }
    const float height = static_cast<float>(m_engine->GetGraphics().GetHeight());
    const int fps = static_cast<int>(std::round(m_engine->GetFps()));
    const int ms10 = static_cast<int>(std::round(m_engine->GetFrameTimeMs() * 10.0f));
    std::string text = "FPS " + std::to_string(fps) + "  " +
                       std::to_string(ms10 / 10) + "." + std::to_string(ms10 % 10) + "MS";
    if (m_engine->GetAudio().IsMuted()) {
        text += "  MUTE";
    }
    m_spriteBatch.Begin();
    m_textRenderer.DrawText(m_spriteBatch, text, {16.0f, height - 28.0f}, 2.0f,
                            {0.55f, 0.65f, 0.80f, 0.9f});
    m_spriteBatch.End();
}

void Game::Render() {
    if (m_screen == Screen::Menu) {
        RenderMenu();
        RenderFpsOverlay();
        return;
    }

    if (m_screen == Screen::Editor) {
        m_editor.Render();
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

    RenderFpsOverlay();
}

} // namespace MuDX::App
