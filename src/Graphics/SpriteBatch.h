#pragma once

#include <cstdint>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "../Core/Math.h"
#include "Buffer.h"
#include "GraphicsDevice.h"
#include "Shader.h"
#include "Texture.h"

namespace MuDX::Graphics {

// スプライト（2D画像）をまとめて描画する。
// 座標は画面ピクセル（左上原点、y下向き）で指定する。
// 内部では平行投影の四角形ポリゴンとして描くため、3Dと同じパイプラインを共有できる。
class SpriteBatch {
public:
    bool Initialize(GraphicsDevice& graphics);

    void Begin();
    // position は左上座標、size はピクセル単位の大きさ、rotation は中心まわりの回転（ラジアン）。
    void Draw(Texture& texture, Core::Vec2 position, Core::Vec2 size,
              const Core::Color& color = {1.0f, 1.0f, 1.0f, 1.0f}, float rotation = 0.0f);
    // テクスチャの一部（UV範囲）だけを描く。フォントアトラスなどで使う。
    void DrawRegion(Texture& texture, Core::Vec2 position, Core::Vec2 size,
                    Core::Vec2 uvMin, Core::Vec2 uvMax,
                    const Core::Color& color = {1.0f, 1.0f, 1.0f, 1.0f}, float rotation = 0.0f);
    void End();

private:
    struct SpriteVertex {
        Core::Vec2 position;
        Core::Vec2 uv;
        Core::Color color;
    };

    void Flush();

    static constexpr std::uint32_t kMaxSprites = 1024;

    GraphicsDevice* m_graphics = nullptr;
    VertexShader m_vertexShader;
    PixelShader m_pixelShader;
    ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_indexBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthStencilState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizerState;

    std::vector<SpriteVertex> m_vertices;
    Texture* m_currentTexture = nullptr;
    Core::Mat4 m_projection{};
};

} // namespace MuDX::Graphics
