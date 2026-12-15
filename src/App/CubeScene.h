#pragma once

#include "../Engine/Camera.h"
#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"
#include "../Platform/Input.h"

namespace MuDX::App {

// M3のサンプルシーン: 回転する立方体と3Dカメラ。
// WASD で移動、矢印キーまたはマウスドラッグで視点回転、Q/E で上下移動。
class CubeScene {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input);
    void Update(float deltaTime);
    void Render();

private:
    void DrawCube(const Core::Mat4& world, const Core::Mat4& viewProjection);

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Platform::Input* m_input = nullptr;
    Engine::Camera m_camera;

    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::VertexBuffer m_vertexBuffer;
    Graphics::IndexBuffer m_indexBuffer;
    Graphics::ConstantBuffer m_constantBuffer;

    float m_angle = 0.0f;
    Core::Vec2 m_previousMouse{};
    bool m_hasPreviousMouse = false;
};

} // namespace MuDX::App
