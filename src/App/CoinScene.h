#pragma once

#include <array>
#include <random>
#include <vector>

#include "../Core/Math.h"
#include "../Engine/Camera.h"
#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"
#include "../Graphics/SpriteBatch.h"
#include "../Graphics/TextRenderer.h"
#include "../Graphics/Texture.h"
#include "../Platform/Audio.h"
#include "../Platform/Input.h"

namespace MuDX::App {

// M4b: 3Dコイン集め。
// アリーナを歩き回り、制限時間内に回転するコインを集める。
// WASD で移動、矢印キー / マウスドラッグで視点回転、スペースキーで開始。
class CoinScene {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input,
                    Platform::AudioPlayer& audio);
    void Reset();
    void Update(float deltaTime);
    void Render();

private:
    struct Mesh {
        Graphics::VertexBuffer vertexBuffer;
        Graphics::IndexBuffer indexBuffer;
    };

    struct Obstacle {
        Core::Vec3 center;
        Core::Vec3 size;
        Core::Color color;
    };

    enum class State {
        Ready,    // 開始待ち
        Playing,  // プレイ中
        Finished, // 時間切れ
    };

    void SpawnCoin(int index);
    void UpdatePlayer(float deltaTime);
    void DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                  Graphics::Texture& texture, const Core::Color& tint = {1.0f, 1.0f, 1.0f, 1.0f});

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Platform::Input* m_input = nullptr;
    Platform::AudioPlayer* m_audio = nullptr;
    Engine::Camera m_camera;

    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
    Graphics::Texture m_groundTexture;
    Graphics::Texture m_whiteTexture;

    Mesh m_groundMesh;
    Mesh m_cubeMesh;
    Mesh m_coinMesh;

    Graphics::SpriteBatch m_spriteBatch;
    Graphics::TextRenderer m_textRenderer;

    std::vector<Obstacle> m_obstacles;
    static constexpr int kCoinCount = 8;
    std::array<Core::Vec3, kCoinCount> m_coinPositions{};

    State m_state = State::Ready;
    Core::Vec3 m_playerPosition{0.0f, 0.0f, -14.0f};
    float m_timeRemaining = 60.0f;
    int m_lastSecond = 60; // 残り時間の秒カウント音用
    int m_coinsCollected = 0;
    float m_elapsed = 0.0f;
    Core::Vec2 m_previousMouse{};
    bool m_hasPreviousMouse = false;
    std::mt19937 m_random;
};

} // namespace MuDX::App
