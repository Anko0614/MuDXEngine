#pragma once

#include <array>

#include "../Core/Math.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/SpriteBatch.h"
#include "../Graphics/TextRenderer.h"
#include "../Graphics/Texture.h"
#include "../Platform/Audio.h"
#include "../Platform/Input.h"

namespace MuDX::App {

// M4a: ブロック崩し。
// マウス / 左右キーでパドルを動かし、スペースキーでボールを発射する。
class BreakoutScene {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input,
                    Platform::AudioPlayer& audio);
    void Reset();
    void Update(float deltaTime);
    void Render();

private:
    enum class State {
        Ready,      // 発射待ち（ボールはパドルの上）
        Playing,    // プレイ中
        StageClear, // ステージクリア（スペースで次へ）
        GameOver,   // ゲームオーバー（スペースで再開）
    };

    static constexpr int kBrickCols = 12;
    static constexpr int kBrickRows = 6;

    void ResetGame();
    void ResetStage();
    void ResetBall();
    void LaunchBall();
    void UpdatePaddle(float deltaTime);
    void UpdateBall(float deltaTime);

    float PlayfieldLeft() const;
    float PlayfieldRight() const;
    float PlayfieldTop() const;
    float PlayfieldBottom() const;
    Core::Vec2 BrickPosition(int col, int row) const;
    float BrickWidth() const;

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Platform::Input* m_input = nullptr;
    Platform::AudioPlayer* m_audio = nullptr;
    Graphics::SpriteBatch m_spriteBatch;
    Graphics::TextRenderer m_textRenderer;
    Graphics::Texture m_whiteTexture;
    Graphics::Texture m_ballTexture;

    State m_state = State::Ready;
    Core::Vec2 m_paddleCenter{};
    Core::Vec2 m_ballPosition{};
    Core::Vec2 m_ballVelocity{};
    std::array<bool, kBrickCols * kBrickRows> m_bricks{};

    int m_score = 0;
    int m_lives = 3;
    int m_stage = 1;
    float m_previousMouseX = -1.0f;
};

} // namespace MuDX::App
