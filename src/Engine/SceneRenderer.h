#pragma once

#include <cstdint>

#include <d3d11.h>
#include <wrl/client.h>

#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"
#include "../Graphics/Texture.h"
#include "Camera.h"
#include "Scene.h"

namespace MuDX::Engine {

// シーンを描画する。メインカメラがあればそれを使い、なければエディタカメラを使う。
// ライティングは平行光源＋環境光。選択中エンティティの枠と地面グリッドも描ける。
class SceneRenderer {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics);

    // ビュー行列と視野角は呼び出し側が決める（エディタカメラ / メインカメラ）。
    // selectedId が0なら選択枠なし。drawGrid で地面グリッドを描く。
    void Render(const Scene& scene, const Core::Mat4& view, float fovY,
                std::uint32_t selectedId, bool drawGrid);

private:
    struct Mesh {
        Graphics::VertexBuffer vertexBuffer;
        Graphics::IndexBuffer indexBuffer;
    };

    void DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                  Graphics::Texture& texture, const Core::Color& tint, float uvRepeat,
                  D3D11_PRIMITIVE_TOPOLOGY topology);

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
    Graphics::Texture m_whiteTexture;
    Graphics::Texture m_checkerTexture;

    Mesh m_cubeMesh;
    Mesh m_planeMesh;
    Mesh m_cylinderMesh;
    Mesh m_sphereMesh;
    Mesh m_wireCubeMesh;
    Mesh m_gridMesh;

    // Render() がシーンのライトから設定する現在のライト定数。
    Core::Color m_lightDirection{0.4f, 0.8f, -0.3f, 1.0f};
    Core::Color m_lightColor{1.0f, 1.0f, 1.0f, 1.0f};
};

} // namespace MuDX::Engine
