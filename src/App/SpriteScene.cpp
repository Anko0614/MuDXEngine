#include "SpriteScene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "../Core/Log.h"

namespace MuDX::App {

namespace {

// 市松模様のテクスチャを生成する（背景用）。
bool CreateCheckerTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 128;
    constexpr std::uint32_t kCell = 16;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);

    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const bool isLight = ((x / kCell) + (y / kCell)) % 2 == 0;
            const std::uint8_t value = isLight ? 70 : 45;
            std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
            pixel[0] = value;
            pixel[1] = value + 10;
            pixel[2] = value + 25;
            pixel[3] = 255;
        }
    }
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize);
}

// 円形グラデーションのテクスチャを生成する（プレイヤー用）。
// 縁の外側は透明にして、アルファブレンドの確認もできるようにする。
bool CreateCircleTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 64;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);

    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) / kSize * 2.0f - 1.0f;
            const float dy = (static_cast<float>(y) + 0.5f) / kSize * 2.0f - 1.0f;
            const float distance = std::sqrt(dx * dx + dy * dy);

            std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
            if (distance <= 1.0f) {
                const float t = distance;
                pixel[0] = static_cast<std::uint8_t>(255 - t * 40);
                pixel[1] = static_cast<std::uint8_t>(220 - t * 140);
                pixel[2] = static_cast<std::uint8_t>(80 - t * 40);
                pixel[3] = 255;
            } else {
                pixel[0] = pixel[1] = pixel[2] = pixel[3] = 0;
            }
        }
    }
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize);
}

} // namespace

bool SpriteScene::Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input) {
    m_graphics = &graphics;
    m_input = &input;

    if (!m_spriteBatch.Initialize(graphics)) {
        return false;
    }
    if (!CreateCheckerTexture(graphics, m_backgroundTexture)) {
        return false;
    }
    if (!CreateCircleTexture(graphics, m_playerTexture)) {
        return false;
    }

    Core::LogInfo("SpriteScene initialized");
    return true;
}

void SpriteScene::Update(float deltaTime) {
    constexpr float kSpeed = 320.0f;       // ピクセル/秒
    constexpr float kRotationSpeed = 2.0f; // ラジアン/秒
    constexpr float kPlayerSize = 96.0f;

    Core::Vec2 move{};
    if (m_input->IsKeyDown(Platform::Key::Left) || m_input->IsKeyDown(Platform::Key::A)) {
        move.x -= 1.0f;
    }
    if (m_input->IsKeyDown(Platform::Key::Right) || m_input->IsKeyDown(Platform::Key::D)) {
        move.x += 1.0f;
    }
    if (m_input->IsKeyDown(Platform::Key::Up) || m_input->IsKeyDown(Platform::Key::W)) {
        move.y -= 1.0f;
    }
    if (m_input->IsKeyDown(Platform::Key::Down) || m_input->IsKeyDown(Platform::Key::S)) {
        move.y += 1.0f;
    }

    // 斜め移動が速くならないよう正規化する。
    const float length = move.Length();
    if (length > 0.0f) {
        move = move * (1.0f / length);
        m_playerPosition = m_playerPosition + move * (kSpeed * deltaTime);
    }

    if (m_input->IsKeyDown(Platform::Key::Q)) {
        m_playerRotation -= kRotationSpeed * deltaTime;
    }
    if (m_input->IsKeyDown(Platform::Key::E)) {
        m_playerRotation += kRotationSpeed * deltaTime;
    }

    // ウィンドウの外へ出ないよう位置を制限する。
    const float maxX = static_cast<float>(m_graphics->GetWidth()) - kPlayerSize;
    const float maxY = static_cast<float>(m_graphics->GetHeight()) - kPlayerSize;
    m_playerPosition.x = std::clamp(m_playerPosition.x, 0.0f, std::max(0.0f, maxX));
    m_playerPosition.y = std::clamp(m_playerPosition.y, 0.0f, std::max(0.0f, maxY));
}

void SpriteScene::Render() {
    constexpr float kTileSize = 128.0f;
    constexpr float kPlayerSize = 96.0f;

    m_spriteBatch.Begin();

    // 背景: 市松模様を画面全体に敷き詰める。
    const float width = static_cast<float>(m_graphics->GetWidth());
    const float height = static_cast<float>(m_graphics->GetHeight());
    for (float y = 0.0f; y < height; y += kTileSize) {
        for (float x = 0.0f; x < width; x += kTileSize) {
            m_spriteBatch.Draw(m_backgroundTexture, {x, y}, {kTileSize, kTileSize});
        }
    }

    // プレイヤー: 回転付きで描画する。
    m_spriteBatch.Draw(m_playerTexture, m_playerPosition, {kPlayerSize, kPlayerSize},
                       {1.0f, 1.0f, 1.0f, 1.0f}, m_playerRotation);

    m_spriteBatch.End();
}

} // namespace MuDX::App
