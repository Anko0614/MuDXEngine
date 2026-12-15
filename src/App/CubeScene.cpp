#include "CubeScene.h"

#include <cmath>
#include <cstdint>

#include "../Core/Log.h"
#include "../Core/Math.h"

namespace MuDX::App {

namespace {

// 立方体の頂点。位置・法線・色を持つ。
struct Vertex {
    Core::Vec3 position;
    Core::Vec3 normal;
    Core::Color color;
};

// 頂点シェーダへ渡す定数バッファ。
struct TransformConstants {
    Core::Mat4 mvp;
    Core::Mat4 world;
};

constexpr const char* kShaderSource = R"(
cbuffer Transform : register(b0)
{
    row_major float4x4 mvp;
    row_major float4x4 world;
};

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 1.0f), mvp);
    output.normal = mul(input.normal, (float3x3)world);
    output.color = input.color;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    // 平行光源による簡易ライティング（ランバート反射 + 環境光）。
    float3 normal = normalize(input.normal);
    float3 lightDirection = normalize(float3(0.5f, 1.0f, -0.3f));
    float diffuse = max(dot(normal, lightDirection), 0.0f);
    float brightness = 0.25f + diffuse * 0.75f;
    return float4(input.color.rgb * brightness, input.color.a);
}
)";

// 面ごとに色を変えた立方体（24頂点）。
// 各面は外側から見て左上→右上→右下→左下の順（時計回り）で並べる。
const Vertex kCubeVertices[] = {
    // 前面（-Z、赤）
    {{-0.5f, 0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.3f, 0.3f, 1.0f}},
    {{0.5f, 0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.3f, 0.3f, 1.0f}},
    {{0.5f, -0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.3f, 0.3f, 1.0f}},
    {{-0.5f, -0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.3f, 0.3f, 1.0f}},
    // 背面（+Z、緑）
    {{0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.3f, 1.0f, 0.3f, 1.0f}},
    {{-0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.3f, 1.0f, 0.3f, 1.0f}},
    {{-0.5f, -0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.3f, 1.0f, 0.3f, 1.0f}},
    {{0.5f, -0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.3f, 1.0f, 0.3f, 1.0f}},
    // 右面（+X、青）
    {{0.5f, 0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, {0.3f, 0.5f, 1.0f, 1.0f}},
    {{0.5f, 0.5f, -0.5f}, {1.0f, 0.0f, 0.0f}, {0.3f, 0.5f, 1.0f, 1.0f}},
    {{0.5f, -0.5f, -0.5f}, {1.0f, 0.0f, 0.0f}, {0.3f, 0.5f, 1.0f, 1.0f}},
    {{0.5f, -0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, {0.3f, 0.5f, 1.0f, 1.0f}},
    // 左面（-X、黄）
    {{-0.5f, 0.5f, -0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.9f, 0.3f, 1.0f}},
    {{-0.5f, 0.5f, 0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.9f, 0.3f, 1.0f}},
    {{-0.5f, -0.5f, 0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.9f, 0.3f, 1.0f}},
    {{-0.5f, -0.5f, -0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.9f, 0.3f, 1.0f}},
    // 上面（+Y、シアン）
    {{-0.5f, 0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}, {0.3f, 1.0f, 1.0f, 1.0f}},
    {{0.5f, 0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}, {0.3f, 1.0f, 1.0f, 1.0f}},
    {{0.5f, 0.5f, 0.5f}, {0.0f, 1.0f, 0.0f}, {0.3f, 1.0f, 1.0f, 1.0f}},
    {{-0.5f, 0.5f, 0.5f}, {0.0f, 1.0f, 0.0f}, {0.3f, 1.0f, 1.0f, 1.0f}},
    // 下面（-Y、白）
    {{-0.5f, -0.5f, 0.5f}, {0.0f, -1.0f, 0.0f}, {0.9f, 0.9f, 0.9f, 1.0f}},
    {{0.5f, -0.5f, 0.5f}, {0.0f, -1.0f, 0.0f}, {0.9f, 0.9f, 0.9f, 1.0f}},
    {{0.5f, -0.5f, -0.5f}, {0.0f, -1.0f, 0.0f}, {0.9f, 0.9f, 0.9f, 1.0f}},
    {{-0.5f, -0.5f, -0.5f}, {0.0f, -1.0f, 0.0f}, {0.9f, 0.9f, 0.9f, 1.0f}},
};

const std::uint32_t kCubeIndices[] = {
    0, 1, 2, 0, 2, 3,       // 前面
    4, 5, 6, 4, 6, 7,       // 背面
    8, 9, 10, 8, 10, 11,    // 右面
    12, 13, 14, 12, 14, 15, // 左面
    16, 17, 18, 16, 18, 19, // 上面
    20, 21, 22, 20, 22, 23, // 下面
};

} // namespace

bool CubeScene::Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input) {
    m_graphics = &graphics;
    m_input = &input;

    ID3D11Device* device = graphics.GetDevice();

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    if (!m_vertexShader.Create(device, kShaderSource, "VSMain", layout,
                               static_cast<UINT>(std::size(layout)))) {
        return false;
    }
    if (!m_pixelShader.Create(device, kShaderSource, "PSMain")) {
        return false;
    }
    if (!m_vertexBuffer.Create(device, kCubeVertices, sizeof(Vertex),
                               static_cast<std::uint32_t>(std::size(kCubeVertices)))) {
        return false;
    }
    if (!m_indexBuffer.Create(device, kCubeIndices,
                              static_cast<std::uint32_t>(std::size(kCubeIndices)))) {
        return false;
    }
    if (!m_constantBuffer.Create(device, sizeof(TransformConstants))) {
        return false;
    }

    Core::LogInfo("CubeScene initialized");
    return true;
}

void CubeScene::Update(float deltaTime) {
    m_angle += deltaTime * 0.8f;

    constexpr float kMoveSpeed = 3.0f;     // ユニット/秒
    constexpr float kRotateSpeed = 1.8f;   // ラジアン/秒
    constexpr float kMouseSensitivity = 0.005f;

    // WASD: カメラの向きに沿って移動する。
    const Core::Vec3 forward = m_camera.GetForward();
    const Core::Vec3 right = m_camera.GetRight();
    Core::Vec3 move{};
    if (m_input->IsKeyDown(Platform::Key::W)) {
        move = move + forward;
    }
    if (m_input->IsKeyDown(Platform::Key::S)) {
        move = move - forward;
    }
    if (m_input->IsKeyDown(Platform::Key::D)) {
        move = move + right;
    }
    if (m_input->IsKeyDown(Platform::Key::A)) {
        move = move - right;
    }
    // Q/E: 上下移動。
    if (m_input->IsKeyDown(Platform::Key::E)) {
        move.y += 1.0f;
    }
    if (m_input->IsKeyDown(Platform::Key::Q)) {
        move.y -= 1.0f;
    }
    if (move.Length() > 0.0f) {
        m_camera.Move(move.Normalized() * (kMoveSpeed * deltaTime));
    }

    // 矢印キー: 視点回転。
    float deltaYaw = 0.0f;
    float deltaPitch = 0.0f;
    if (m_input->IsKeyDown(Platform::Key::Left)) {
        deltaYaw -= kRotateSpeed * deltaTime;
    }
    if (m_input->IsKeyDown(Platform::Key::Right)) {
        deltaYaw += kRotateSpeed * deltaTime;
    }
    if (m_input->IsKeyDown(Platform::Key::Up)) {
        deltaPitch += kRotateSpeed * deltaTime;
    }
    if (m_input->IsKeyDown(Platform::Key::Down)) {
        deltaPitch -= kRotateSpeed * deltaTime;
    }

    // マウス左ボタンでドラッグ: 視点回転。
    const Core::Vec2 mouse = m_input->GetMousePosition();
    if (m_input->IsMouseButtonDown(0) && m_hasPreviousMouse) {
        deltaYaw += (mouse.x - m_previousMouse.x) * kMouseSensitivity;
        deltaPitch -= (mouse.y - m_previousMouse.y) * kMouseSensitivity;
    }
    m_previousMouse = mouse;
    m_hasPreviousMouse = true;

    m_camera.Rotate(deltaYaw, deltaPitch);
}

void CubeScene::DrawCube(const Core::Mat4& world, const Core::Mat4& viewProjection) {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    TransformConstants constants;
    constants.world = world;
    constants.mvp = Core::Mat4Multiply(world, viewProjection);
    m_constantBuffer.Update(context, &constants, sizeof(constants));

    context->DrawIndexed(m_indexBuffer.GetCount(), 0, 0);
}

void CubeScene::Render() {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    const float aspect = static_cast<float>(m_graphics->GetWidth()) /
                         static_cast<float>(m_graphics->GetHeight());
    const Core::Mat4 view = m_camera.GetViewMatrix();
    const Core::Mat4 projection = Core::Mat4PerspectiveFovLH(1.0471975f, aspect, 0.1f, 100.0f);
    const Core::Mat4 viewProjection = Core::Mat4Multiply(view, projection);

    // 3D描画: 深度テスト有効（既定ステート）、裏面カリング有効（既定）。
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_vertexBuffer.Bind(context);
    m_indexBuffer.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 中央の大きな立方体: X軸とY軸で回転する。
    const Core::Mat4 mainWorld = Core::Mat4Multiply(
        Core::Mat4Multiply(Core::Mat4RotationX(m_angle * 0.6f), Core::Mat4RotationY(m_angle)),
        Core::Mat4Translation(0.0f, 0.0f, 0.0f));
    DrawCube(mainWorld, viewProjection);

    // 周囲を回る小さな立方体: 奥行きの確認用。
    const float orbitX = std::cos(m_angle * 1.3f) * 2.2f;
    const float orbitZ = std::sin(m_angle * 1.3f) * 2.2f;
    const Core::Mat4 smallWorld = Core::Mat4Multiply(
        Core::Mat4Multiply(Core::Mat4Scaling(0.4f, 0.4f, 0.4f), Core::Mat4RotationY(-m_angle * 2.0f)),
        Core::Mat4Translation(orbitX, 0.6f, orbitZ));
    DrawCube(smallWorld, viewProjection);
}

} // namespace MuDX::App
