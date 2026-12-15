#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"

namespace MuDX::App {

// M1のサンプルシーン: 回転する三角形を描画する。
// 頂点バッファ、シェーダ、定数バッファ（変換行列）の動作確認が目的。
class TriangleScene {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics);
    void Update(float deltaTime);
    void Render();

private:
    Graphics::GraphicsDevice* m_graphics = nullptr;
    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::VertexBuffer m_vertexBuffer;
    Graphics::ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizerState;
    float m_angle = 0.0f;
};

} // namespace MuDX::App
