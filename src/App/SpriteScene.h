#pragma once

#include "../Core/Math.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/SpriteBatch.h"
#include "../Graphics/Texture.h"
#include "../Platform/Input.h"

namespace MuDX::App {

// M2のサンプルシーン: スプライト表示とキーボード入力の動作確認。
// 矢印キー / WASD でプレイヤーが動き、Q/E で回転する。
class SpriteScene {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input);
    void Update(float deltaTime);
    void Render();

private:
    Graphics::GraphicsDevice* m_graphics = nullptr;
    Platform::Input* m_input = nullptr;
    Graphics::SpriteBatch m_spriteBatch;
    Graphics::Texture m_backgroundTexture;
    Graphics::Texture m_playerTexture;

    Core::Vec2 m_playerPosition{100.0f, 100.0f};
    float m_playerRotation = 0.0f;
};

} // namespace MuDX::App
