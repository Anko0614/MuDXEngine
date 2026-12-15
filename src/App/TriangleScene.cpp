#include "TriangleScene.h"

#include "../Core/Log.h"
#include "../Core/Math.h"

namespace MuDX::App {

namespace {

// 頂点の形式。位置と色を持つ。
struct Vertex {
    Core::Vec3 position;
    Core::Color color;
};

// 頂点シェーダへ渡す定数バッファ。モデル・ビュー・プロジェクション合成行列。
struct TransformConstants {
    Core::Mat4 mvp;
};

// HLSLシェーダ。M1段階では文字列として埋め込み、実行時にコンパイルする。
constexpr const char* kShaderSource = R"(
cbuffer Transform : register(b0)
{
    row_major float4x4 mvp;
};

struct VSInput
{
    float3 position : POSITION;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 1.0f), mvp);
    output.color = input.color;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    return input.color;
}
)";

} // namespace

bool TriangleScene::Initialize(Graphics::GraphicsDevice& graphics) {
    m_graphics = &graphics;
    ID3D11Device* device = graphics.GetDevice();

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    if (!m_vertexShader.Create(device, kShaderSource, "VSMain", layout,
                               static_cast<UINT>(std::size(layout)))) {
        return false;
    }
    if (!m_pixelShader.Create(device, kShaderSource, "PSMain")) {
        return false;
    }

    // 赤・緑・青の頂点を持つ三角形。
    const Vertex vertices[] = {
        {{-0.5f, -0.5f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        {{0.0f, 0.5f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
        {{0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}},
    };

    if (!m_vertexBuffer.Create(device, vertices, sizeof(Vertex),
                               static_cast<std::uint32_t>(std::size(vertices)))) {
        return false;
    }

    if (!m_constantBuffer.Create(device, sizeof(TransformConstants))) {
        return false;
    }

    // 学習段階では頂点の巻き方向を気にせず両面描画する。
    D3D11_RASTERIZER_DESC rasterizerDesc{};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = TRUE;

    HRESULT hr = device->CreateRasterizerState(&rasterizerDesc, &m_rasterizerState);
    if (FAILED(hr)) {
        Core::LogError("CreateRasterizerState failed");
        return false;
    }

    Core::LogInfo("TriangleScene initialized");
    return true;
}

void TriangleScene::Update(float deltaTime) {
    // Y軸まわりにゆっくり回転させる。
    m_angle += deltaTime * 1.2f;
}

void TriangleScene::Render() {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    const float aspect = static_cast<float>(m_graphics->GetWidth()) /
                         static_cast<float>(m_graphics->GetHeight());

    // モデル（回転して手前に配置）× ビュー（単位行列）× プロジェクション（透視投影）。
    const Core::Mat4 model = Core::Mat4Multiply(
        Core::Mat4RotationY(m_angle), Core::Mat4Translation(0.0f, 0.0f, 2.5f));
    const Core::Mat4 view = Core::Mat4Identity();
    const Core::Mat4 projection = Core::Mat4PerspectiveFovLH(1.0471975f, aspect, 0.1f, 100.0f);

    TransformConstants constants;
    constants.mvp = Core::Mat4Multiply(Core::Mat4Multiply(model, view), projection);
    m_constantBuffer.Update(context, &constants, sizeof(constants));

    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_vertexBuffer.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    context->RSSetState(m_rasterizerState.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    context->Draw(m_vertexBuffer.GetCount(), 0);
}

} // namespace MuDX::App
