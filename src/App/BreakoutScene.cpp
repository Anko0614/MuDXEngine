#include "BreakoutScene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "../Core/Log.h"

namespace MuDX::App {

namespace {

constexpr float kPaddleWidth = 110.0f;
constexpr float kPaddleHeight = 14.0f;
constexpr float kBallRadius = 8.0f;
constexpr float kBrickHeight = 24.0f;
constexpr float kBrickGap = 4.0f;
constexpr float kPaddleKeyboardSpeed = 760.0f;
constexpr float kMaxBounceAngle = 1.05f; // パドル端での跳ね返り角（約60度）

// 段ごとのブロックの色と得点（上段ほど高得点）。
constexpr Core::Color kRowColors[] = {
    {0.95f, 0.30f, 0.30f, 1.0f},
    {0.95f, 0.55f, 0.25f, 1.0f},
    {0.95f, 0.85f, 0.30f, 1.0f},
    {0.40f, 0.85f, 0.40f, 1.0f},
    {0.30f, 0.75f, 0.90f, 1.0f},
    {0.45f, 0.50f, 0.95f, 1.0f},
};
constexpr int kRowScores[] = {60, 50, 40, 30, 20, 10};

// 効果音（音符の並び）。周波数はMIDIノート番号から変換する。
const Platform::Note kLaunchSound[] = {
    {Platform::MidiToFrequency(60), 0.06f}, {Platform::MidiToFrequency(72), 0.10f}};
const Platform::Note kLoseLifeSound[] = {
    {Platform::MidiToFrequency(64), 0.12f}, {Platform::MidiToFrequency(60), 0.12f},
    {Platform::MidiToFrequency(55), 0.20f}};
const Platform::Note kGameOverSound[] = {
    {Platform::MidiToFrequency(64), 0.15f}, {Platform::MidiToFrequency(62), 0.15f},
    {Platform::MidiToFrequency(60), 0.15f}, {Platform::MidiToFrequency(55), 0.40f}};
const Platform::Note kStageClearSound[] = {
    {Platform::MidiToFrequency(72), 0.09f}, {Platform::MidiToFrequency(76), 0.09f},
    {Platform::MidiToFrequency(79), 0.09f}, {Platform::MidiToFrequency(84), 0.25f}};

bool CreateWhiteTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    const std::uint8_t pixel[] = {255, 255, 255, 255};
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixel, 1, 1);
}

bool CreateBallTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 32;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4, 0);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) / kSize * 2.0f - 1.0f;
            const float dy = (static_cast<float>(y) + 0.5f) / kSize * 2.0f - 1.0f;
            if (dx * dx + dy * dy <= 1.0f) {
                std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
                pixel[0] = pixel[1] = pixel[2] = pixel[3] = 255;
            }
        }
    }
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize);
}

} // namespace

bool BreakoutScene::Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input,
                               Platform::AudioPlayer& audio) {
    m_graphics = &graphics;
    m_input = &input;
    m_audio = &audio;

    if (!m_spriteBatch.Initialize(graphics)) {
        return false;
    }
    if (!m_textRenderer.Initialize(graphics)) {
        return false;
    }
    if (!CreateWhiteTexture(graphics, m_whiteTexture)) {
        return false;
    }
    if (!CreateBallTexture(graphics, m_ballTexture)) {
        return false;
    }

    ResetGame();
    Core::LogInfo("BreakoutScene initialized");
    return true;
}

float BreakoutScene::PlayfieldLeft() const {
    return 24.0f;
}

float BreakoutScene::PlayfieldRight() const {
    return static_cast<float>(m_graphics->GetWidth()) - 24.0f;
}

float BreakoutScene::PlayfieldTop() const {
    return 64.0f;
}

float BreakoutScene::PlayfieldBottom() const {
    return static_cast<float>(m_graphics->GetHeight()) - 16.0f;
}

float BreakoutScene::BrickWidth() const {
    const float fieldWidth = PlayfieldRight() - PlayfieldLeft();
    return (fieldWidth - kBrickGap * (kBrickCols + 1)) / kBrickCols;
}

Core::Vec2 BreakoutScene::BrickPosition(int col, int row) const {
    const float x = PlayfieldLeft() + kBrickGap + col * (BrickWidth() + kBrickGap);
    const float y = PlayfieldTop() + 24.0f + row * (kBrickHeight + kBrickGap);
    return {x, y};
}

void BreakoutScene::Reset() {
    ResetGame();
}

void BreakoutScene::ResetGame() {
    m_score = 0;
    m_lives = 3;
    m_stage = 1;
    ResetStage();
}

void BreakoutScene::ResetStage() {
    m_bricks.fill(true);
    m_paddleCenter = {(PlayfieldLeft() + PlayfieldRight()) * 0.5f, PlayfieldBottom() - 24.0f};
    ResetBall();
    m_state = State::Ready;
}

void BreakoutScene::ResetBall() {
    m_ballPosition = {m_paddleCenter.x, m_paddleCenter.y - kPaddleHeight * 0.5f - kBallRadius};
    m_ballVelocity = {};
}

void BreakoutScene::LaunchBall() {
    const float speed = 440.0f + static_cast<float>(m_stage - 1) * 30.0f;
    const float angle = -0.35f;
    m_ballVelocity = {speed * std::sin(angle), -speed * std::cos(angle)};
    m_state = State::Playing;
    m_audio->PlayNotes(kLaunchSound, std::size(kLaunchSound), Platform::Waveform::Square, 0.30f);
}

void BreakoutScene::UpdatePaddle(float deltaTime) {
    const float mouseX = m_input->GetMousePosition().x;
    if (m_previousMouseX >= 0.0f && mouseX != m_previousMouseX) {
        // マウスが動いたらマウス位置へ追従する。
        m_paddleCenter.x = mouseX;
    }
    m_previousMouseX = mouseX;

    if (m_input->IsKeyDown(Platform::Key::Left) || m_input->IsKeyDown(Platform::Key::A)) {
        m_paddleCenter.x -= kPaddleKeyboardSpeed * deltaTime;
    }
    if (m_input->IsKeyDown(Platform::Key::Right) || m_input->IsKeyDown(Platform::Key::D)) {
        m_paddleCenter.x += kPaddleKeyboardSpeed * deltaTime;
    }

    const float halfWidth = kPaddleWidth * 0.5f;
    m_paddleCenter.x = std::clamp(m_paddleCenter.x,
                                  PlayfieldLeft() + halfWidth, PlayfieldRight() - halfWidth);
    m_paddleCenter.y = PlayfieldBottom() - 24.0f;
}

void BreakoutScene::UpdateBall(float deltaTime) {
    m_ballPosition = m_ballPosition + m_ballVelocity * deltaTime;

    // 左右と上の壁で跳ね返る。
    if (m_ballPosition.x - kBallRadius < PlayfieldLeft()) {
        m_ballPosition.x = PlayfieldLeft() + kBallRadius;
        m_ballVelocity.x = std::abs(m_ballVelocity.x);
        m_audio->PlayTone(200.0f, 0.04f, Platform::Waveform::Square, 0.25f);
    }
    if (m_ballPosition.x + kBallRadius > PlayfieldRight()) {
        m_ballPosition.x = PlayfieldRight() - kBallRadius;
        m_ballVelocity.x = -std::abs(m_ballVelocity.x);
        m_audio->PlayTone(200.0f, 0.04f, Platform::Waveform::Square, 0.25f);
    }
    if (m_ballPosition.y - kBallRadius < PlayfieldTop()) {
        m_ballPosition.y = PlayfieldTop() + kBallRadius;
        m_ballVelocity.y = std::abs(m_ballVelocity.y);
        m_audio->PlayTone(200.0f, 0.04f, Platform::Waveform::Square, 0.25f);
    }

    // 下に落ちたら残機を減らす。
    if (m_ballPosition.y - kBallRadius > PlayfieldBottom()) {
        --m_lives;
        if (m_lives <= 0) {
            m_state = State::GameOver;
            m_audio->PlayNotes(kGameOverSound, std::size(kGameOverSound),
                               Platform::Waveform::Triangle, 0.40f);
        } else {
            ResetBall();
            m_state = State::Ready;
            m_audio->PlayNotes(kLoseLifeSound, std::size(kLoseLifeSound),
                               Platform::Waveform::Triangle, 0.40f);
        }
        return;
    }

    // パドルとの衝突。当たる位置で跳ね返る角度が変わる。
    const float paddleLeft = m_paddleCenter.x - kPaddleWidth * 0.5f;
    const float paddleTop = m_paddleCenter.y - kPaddleHeight * 0.5f;
    if (m_ballVelocity.y > 0.0f &&
        m_ballPosition.x + kBallRadius >= paddleLeft &&
        m_ballPosition.x - kBallRadius <= paddleLeft + kPaddleWidth &&
        m_ballPosition.y + kBallRadius >= paddleTop &&
        m_ballPosition.y - kBallRadius <= paddleTop + kPaddleHeight) {
        const float offset = std::clamp(
            (m_ballPosition.x - m_paddleCenter.x) / (kPaddleWidth * 0.5f), -1.0f, 1.0f);
        const float angle = offset * kMaxBounceAngle;
        const float speed = m_ballVelocity.Length();
        m_ballVelocity = {speed * std::sin(angle), -speed * std::cos(angle)};
        m_ballPosition.y = paddleTop - kBallRadius;
        m_audio->PlayTone(320.0f, 0.05f, Platform::Waveform::Square, 0.30f);
    }

    // ブロックとの衝突（円と矩形の最近接点で判定）。
    const float brickWidth = BrickWidth();
    for (int row = 0; row < kBrickRows; ++row) {
        bool hit = false;
        for (int col = 0; col < kBrickCols; ++col) {
            const int index = row * kBrickCols + col;
            if (!m_bricks[index]) {
                continue;
            }
            const Core::Vec2 pos = BrickPosition(col, row);
            const float closestX = std::clamp(m_ballPosition.x, pos.x, pos.x + brickWidth);
            const float closestY = std::clamp(m_ballPosition.y, pos.y, pos.y + kBrickHeight);
            const float dx = m_ballPosition.x - closestX;
            const float dy = m_ballPosition.y - closestY;
            if (dx * dx + dy * dy > kBallRadius * kBallRadius) {
                continue;
            }

            m_bricks[index] = false;
            m_score += kRowScores[row];
            // 上段（高得点）ほど高い音にする。
            m_audio->PlayTone(Platform::MidiToFrequency(76 + (kBrickRows - 1 - row) * 2),
                              0.07f, Platform::Waveform::Square, 0.30f);

            // 侵入が浅い軸で跳ね返す。
            const float overlapX =
                (brickWidth * 0.5f + kBallRadius) - std::abs(m_ballPosition.x - (pos.x + brickWidth * 0.5f));
            const float overlapY =
                (kBrickHeight * 0.5f + kBallRadius) - std::abs(m_ballPosition.y - (pos.y + kBrickHeight * 0.5f));
            if (overlapX < overlapY) {
                m_ballVelocity.x = (m_ballPosition.x < pos.x + brickWidth * 0.5f)
                                       ? -std::abs(m_ballVelocity.x)
                                       : std::abs(m_ballVelocity.x);
            } else {
                m_ballVelocity.y = (m_ballPosition.y < pos.y + kBrickHeight * 0.5f)
                                       ? -std::abs(m_ballVelocity.y)
                                       : std::abs(m_ballVelocity.y);
            }
            hit = true;
            break;
        }
        if (hit) {
            break;
        }
    }

    // 全ブロックを壊したらステージクリア。
    bool anyLeft = false;
    for (bool alive : m_bricks) {
        anyLeft = anyLeft || alive;
    }
    if (!anyLeft) {
        m_state = State::StageClear;
        m_audio->PlayNotes(kStageClearSound, std::size(kStageClearSound),
                           Platform::Waveform::Square, 0.35f);
    }
}

void BreakoutScene::Update(float deltaTime) {
    UpdatePaddle(deltaTime);

    switch (m_state) {
    case State::Ready:
        ResetBall();
        // 押した瞬間だけ発射する（メニューのクリックで即発射しないようにする）。
        if (m_input->IsKeyPressed(Platform::Key::Space) || m_input->IsMouseButtonPressed(0)) {
            LaunchBall();
        }
        break;
    case State::Playing:
        UpdateBall(deltaTime);
        break;
    case State::StageClear:
        if (m_input->IsKeyPressed(Platform::Key::Space)) {
            ++m_stage;
            ResetStage();
        }
        break;
    case State::GameOver:
        if (m_input->IsKeyPressed(Platform::Key::Space)) {
            ResetGame();
        }
        break;
    }
}

void BreakoutScene::Render() {
    const float width = static_cast<float>(m_graphics->GetWidth());
    const float left = PlayfieldLeft();
    const float right = PlayfieldRight();
    const float top = PlayfieldTop();
    const float bottom = PlayfieldBottom();

    m_spriteBatch.Begin();

    // プレイフィールドの枠。
    const Core::Color frameColor{0.35f, 0.45f, 0.65f, 1.0f};
    m_spriteBatch.Draw(m_whiteTexture, {left - 4.0f, top - 4.0f}, {4.0f, bottom - top + 4.0f}, frameColor);
    m_spriteBatch.Draw(m_whiteTexture, {right, top - 4.0f}, {4.0f, bottom - top + 4.0f}, frameColor);
    m_spriteBatch.Draw(m_whiteTexture, {left - 4.0f, top - 4.0f}, {right - left + 8.0f, 4.0f}, frameColor);

    // ブロック。
    const float brickWidth = BrickWidth();
    for (int row = 0; row < kBrickRows; ++row) {
        for (int col = 0; col < kBrickCols; ++col) {
            if (!m_bricks[row * kBrickCols + col]) {
                continue;
            }
            m_spriteBatch.Draw(m_whiteTexture, BrickPosition(col, row),
                               {brickWidth, kBrickHeight}, kRowColors[row]);
        }
    }

    // パドルとボール。
    m_spriteBatch.Draw(m_whiteTexture,
                       {m_paddleCenter.x - kPaddleWidth * 0.5f, m_paddleCenter.y - kPaddleHeight * 0.5f},
                       {kPaddleWidth, kPaddleHeight}, {0.85f, 0.90f, 1.0f, 1.0f});
    m_spriteBatch.Draw(m_ballTexture,
                       {m_ballPosition.x - kBallRadius, m_ballPosition.y - kBallRadius},
                       {kBallRadius * 2.0f, kBallRadius * 2.0f}, {1.0f, 0.95f, 0.60f, 1.0f});

    // HUD。
    const Core::Color textColor{0.90f, 0.95f, 1.0f, 1.0f};
    m_textRenderer.DrawText(m_spriteBatch, "SCORE " + std::to_string(m_score), {24.0f, 16.0f}, 3.0f, textColor);
    const std::string stageText = "STAGE " + std::to_string(m_stage);
    m_textRenderer.DrawText(m_spriteBatch, stageText,
                            {(width - m_textRenderer.MeasureText(stageText, 3.0f)) * 0.5f, 16.0f}, 3.0f, textColor);
    const std::string livesText = "LIVES " + std::to_string(m_lives);
    m_textRenderer.DrawText(m_spriteBatch, livesText,
                            {width - 24.0f - m_textRenderer.MeasureText(livesText, 3.0f), 16.0f}, 3.0f, textColor);

    // 状態に応じた中央メッセージ。
    const auto drawCentered = [&](const std::string& text, float y, float scale, const Core::Color& color) {
        m_textRenderer.DrawText(m_spriteBatch, text,
                                {(width - m_textRenderer.MeasureText(text, scale)) * 0.5f, y}, scale, color);
    };
    switch (m_state) {
    case State::Ready:
        drawCentered("PRESS SPACE", bottom - 120.0f, 3.0f, textColor);
        break;
    case State::StageClear:
        drawCentered("STAGE CLEAR!", (top + bottom) * 0.5f - 40.0f, 4.0f, {0.50f, 1.0f, 0.60f, 1.0f});
        drawCentered("PRESS SPACE", (top + bottom) * 0.5f + 10.0f, 3.0f, textColor);
        break;
    case State::GameOver:
        drawCentered("GAME OVER", (top + bottom) * 0.5f - 40.0f, 4.0f, {1.0f, 0.45f, 0.45f, 1.0f});
        drawCentered("PRESS SPACE", (top + bottom) * 0.5f + 10.0f, 3.0f, textColor);
        break;
    case State::Playing:
        break;
    }

    m_spriteBatch.End();
}

} // namespace MuDX::App
