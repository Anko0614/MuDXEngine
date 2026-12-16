#include "SpriteBatch.h"

#include <cmath>
#include <cstring>

#include "../Core/Log.h"

namespace MuDX::Graphics {

namespace {

constexpr const char* kShaderSource = R"(
cbuffer Transform : register(b0)
{
    row_major float4x4 projection;
};

Texture2D spriteTexture : register(t0);
SamplerState spriteSampler : register(s0);

struct VSInput
{
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 0.0f, 1.0f), projection);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    return spriteTexture.Sample(spriteSampler, input.uv) * input.color;
}
)";

struct TransformConstants {
    Core::Mat4 projection;
};

} // namespace

bool SpriteBatch::Initialize(GraphicsDevice& graphics) {
    m_graphics = &graphics;
    ID3D11Device* device = graphics.GetDevice();

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    if (!m_vertexShader.Create(device, kShaderSource, "VSMain", layout,
                               static_cast<UINT>(std::size(layout)))) {
        return false;
    }
    if (!m_pixelShader.Create(device, kShaderSource, "PSMain")) {
        return false;
    }
    if (!m_constantBuffer.Create(device, sizeof(TransformConstants))) {
        return false;
    }

    // 動的頂点バッファ（毎フレーム書き換える）。
    D3D11_BUFFER_DESC vertexDesc{};
    vertexDesc.ByteWidth = sizeof(SpriteVertex) * kMaxSprites * 4;
    vertexDesc.Usage = D3D11_USAGE_DYNAMIC;
    vertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vertexDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    HRESULT hr = device->CreateBuffer(&vertexDesc, nullptr, &m_vertexBuffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (sprite vertex) failed");
        return false;
    }

    // インデックスは四角形の並びが固定なので事前に作っておく。
    std::vector<std::uint32_t> indices;
    indices.reserve(kMaxSprites * 6);
    for (std::uint32_t i = 0; i < kMaxSprites; ++i) {
        const std::uint32_t base = i * 4;
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    }

    D3D11_BUFFER_DESC indexDesc{};
    indexDesc.ByteWidth = static_cast<UINT>(sizeof(std::uint32_t) * indices.size());
    indexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    indexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;

    D3D11_SUBRESOURCE_DATA indexInit{};
    indexInit.pSysMem = indices.data();

    hr = device->CreateBuffer(&indexDesc, &indexInit, &m_indexBuffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (sprite index) failed");
        return false;
    }

    // サンプラー: 線形補間、端はクランプ。
    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

    hr = device->CreateSamplerState(&samplerDesc, &m_samplerState);
    if (FAILED(hr)) {
        Core::LogError("CreateSamplerState failed");
        return false;
    }

    // アルファブレンド（半透明の重なりを自然に見せる）。
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    hr = device->CreateBlendState(&blendDesc, &m_blendState);
    if (FAILED(hr)) {
        Core::LogError("CreateBlendState failed");
        return false;
    }

    // 2D描画では深度テストを使わず、描画順で重ねる。
    D3D11_DEPTH_STENCIL_DESC depthDesc{};
    depthDesc.DepthEnable = FALSE;
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
    depthDesc.StencilEnable = FALSE;

    hr = device->CreateDepthStencilState(&depthDesc, &m_depthStencilState);
    if (FAILED(hr)) {
        Core::LogError("CreateDepthStencilState failed");
        return false;
    }

    D3D11_RASTERIZER_DESC rasterizerDesc{};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = TRUE;
    // Feature Level 10.0 でもMSAA描画先でアンチエイリアスが効くようにする。
    rasterizerDesc.MultisampleEnable = TRUE;

    hr = device->CreateRasterizerState(&rasterizerDesc, &m_rasterizerState);
    if (FAILED(hr)) {
        Core::LogError("CreateRasterizerState failed");
        return false;
    }

    m_vertices.reserve(kMaxSprites * 4);
    return true;
}

void SpriteBatch::Begin() {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    // 画面ピクセル座標（左上原点、y下向き）の平行投影。
    m_projection = Core::Mat4OrthographicOffCenterLH(
        0.0f, static_cast<float>(m_graphics->GetWidth()),
        0.0f, static_cast<float>(m_graphics->GetHeight()), 0.0f, 1.0f);

    TransformConstants constants{m_projection};
    m_constantBuffer.Update(context, &constants, sizeof(constants));

    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    context->OMSetBlendState(m_blendState.Get(), nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(m_depthStencilState.Get(), 0);
    context->RSSetState(m_rasterizerState.Get());

    m_vertices.clear();
    m_currentTexture = nullptr;
}

void SpriteBatch::Draw(Texture& texture, Core::Vec2 position, Core::Vec2 size,
                       const Core::Color& color, float rotation) {
    DrawRegion(texture, position, size, {0.0f, 0.0f}, {1.0f, 1.0f}, color, rotation);
}

void SpriteBatch::DrawRegion(Texture& texture, Core::Vec2 position, Core::Vec2 size,
                             Core::Vec2 uvMin, Core::Vec2 uvMax,
                             const Core::Color& color, float rotation) {
    if (m_currentTexture != &texture) {
        Flush();
        m_currentTexture = &texture;
    }
    if (m_vertices.size() >= kMaxSprites * 4) {
        Flush();
    }

    // 中心まわりに回転できるよう、中心からの相対座標で4頂点を作る。
    const Core::Vec2 center{position.x + size.x * 0.5f, position.y + size.y * 0.5f};
    const float halfW = size.x * 0.5f;
    const float halfH = size.y * 0.5f;
    const Core::Vec2 offsets[4] = {
        {-halfW, -halfH}, {halfW, -halfH}, {halfW, halfH}, {-halfW, halfH}};
    const Core::Vec2 uvs[4] = {
        {uvMin.x, uvMin.y}, {uvMax.x, uvMin.y}, {uvMax.x, uvMax.y}, {uvMin.x, uvMax.y}};

    const float c = std::cos(rotation);
    const float s = std::sin(rotation);

    for (int i = 0; i < 4; ++i) {
        const Core::Vec2 rotated{
            offsets[i].x * c - offsets[i].y * s,
            offsets[i].x * s + offsets[i].y * c};
        m_vertices.push_back({{center.x + rotated.x, center.y + rotated.y}, uvs[i], color});
    }
}

void SpriteBatch::Flush() {
    if (m_vertices.empty() || !m_currentTexture) {
        return;
    }

    ID3D11DeviceContext* context = m_graphics->GetContext();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = context->Map(m_vertexBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) {
        Core::LogError("SpriteBatch vertex Map failed");
        m_vertices.clear();
        return;
    }
    std::memcpy(mapped.pData, m_vertices.data(), sizeof(SpriteVertex) * m_vertices.size());
    context->Unmap(m_vertexBuffer.Get(), 0);

    const UINT stride = sizeof(SpriteVertex);
    const UINT offset = 0;
    context->IASetVertexBuffers(0, 1, m_vertexBuffer.GetAddressOf(), &stride, &offset);
    context->IASetIndexBuffer(m_indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11ShaderResourceView* textureView = m_currentTexture->GetView();
    context->PSSetShaderResources(0, 1, &textureView);

    const std::uint32_t spriteCount = static_cast<std::uint32_t>(m_vertices.size() / 4);
    context->DrawIndexed(spriteCount * 6, 0, 0);

    m_vertices.clear();
}

void SpriteBatch::End() {
    Flush();

    // 描画ステートを既定に戻し、3D描画へ影響しないようにする。
    ID3D11DeviceContext* context = m_graphics->GetContext();
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(nullptr);
}

} // namespace MuDX::Graphics
