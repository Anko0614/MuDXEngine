#include "CoinScene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "../Core/Log.h"
#include "../Core/Math.h"

namespace MuDX::App {

namespace {

struct Vertex {
    Core::Vec3 position;
    Core::Vec3 normal;
    Core::Vec2 uv;
    Core::Color color;
};

struct TransformConstants {
    Core::Mat4 mvp;
    Core::Mat4 world;
    Core::Color tint;
};

// 効果音（音符の並び）。コイン取得は定番の2音。
const Platform::Note kCoinPickupSound[] = {
    {Platform::MidiToFrequency(83), 0.07f}, {Platform::MidiToFrequency(88), 0.30f}};
const Platform::Note kGameStartSound[] = {
    {Platform::MidiToFrequency(72), 0.08f}, {Platform::MidiToFrequency(79), 0.08f},
    {Platform::MidiToFrequency(84), 0.16f}};
const Platform::Note kTimeUpSound[] = {
    {Platform::MidiToFrequency(79), 0.12f}, {Platform::MidiToFrequency(76), 0.12f},
    {Platform::MidiToFrequency(72), 0.12f}, {Platform::MidiToFrequency(67), 0.30f}};

constexpr float kArenaHalfSize = 20.0f;
constexpr float kPlayerRadius = 0.5f;
constexpr float kEyeHeight = 1.6f;
constexpr float kMoveSpeed = 6.0f;
constexpr float kTimeLimit = 60.0f;

constexpr const char* kShaderSource = R"(
cbuffer Transform : register(b0)
{
    row_major float4x4 mvp;
    row_major float4x4 world;
    float4 tint;
};

Texture2D meshTexture : register(t0);
SamplerState meshSampler : register(s0);

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.position = mul(float4(input.position, 1.0f), mvp);
    output.normal = mul(input.normal, (float3x3)world);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    float3 normal = normalize(input.normal);
    float3 lightDirection = normalize(float3(0.5f, 1.0f, -0.3f));
    float diffuse = max(dot(normal, lightDirection), 0.0f);
    float brightness = 0.35f + diffuse * 0.65f;
    float4 texColor = meshTexture.Sample(meshSampler, input.uv);
    return float4(texColor.rgb * input.color.rgb * tint.rgb * brightness,
                  texColor.a * input.color.a * tint.a);
}
)";

bool CreateMesh(Graphics::GraphicsDevice& graphics, const std::vector<Vertex>& vertices,
                const std::vector<std::uint32_t>& indices,
                Graphics::VertexBuffer& outVertexBuffer, Graphics::IndexBuffer& outIndexBuffer) {
    ID3D11Device* device = graphics.GetDevice();
    if (!outVertexBuffer.Create(device, vertices.data(), sizeof(Vertex),
                                static_cast<std::uint32_t>(vertices.size()))) {
        return false;
    }
    return outIndexBuffer.Create(device, indices.data(),
                                 static_cast<std::uint32_t>(indices.size()));
}

// 地面の四角形（市松模様を繰り返す）。
bool CreateGroundMesh(Graphics::GraphicsDevice& graphics,
                      Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    const float s = kArenaHalfSize;
    const Core::Color white{1.0f, 1.0f, 1.0f, 1.0f};
    const std::vector<Vertex> vertices = {
        {{-s, 0.0f, s}, {0.0f, 1.0f, 0.0f}, {0.0f, 20.0f}, white},
        {{s, 0.0f, s}, {0.0f, 1.0f, 0.0f}, {20.0f, 20.0f}, white},
        {{s, 0.0f, -s}, {0.0f, 1.0f, 0.0f}, {20.0f, 0.0f}, white},
        {{-s, 0.0f, -s}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}, white},
    };
    const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// 単位立方体（面ごとに法線とUVを持つ）。
bool CreateCubeMesh(Graphics::GraphicsDevice& graphics,
                    Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    struct Face {
        Core::Vec3 normal;
        Core::Vec3 corners[4];
    };
    const float h = 0.5f;
    const Face faces[] = {
        {{0.0f, 0.0f, -1.0f}, {{-h, h, -h}, {h, h, -h}, {h, -h, -h}, {-h, -h, -h}}},
        {{0.0f, 0.0f, 1.0f}, {{h, h, h}, {-h, h, h}, {-h, -h, h}, {h, -h, h}}},
        {{1.0f, 0.0f, 0.0f}, {{h, h, -h}, {h, h, h}, {h, -h, h}, {h, -h, -h}}},
        {{-1.0f, 0.0f, 0.0f}, {{-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-h, -h, h}}},
        {{0.0f, 1.0f, 0.0f}, {{-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}}},
        {{0.0f, -1.0f, 0.0f}, {{-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}}},
    };
    const Core::Vec2 uvs[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    const Core::Color white{1.0f, 1.0f, 1.0f, 1.0f};

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    for (const Face& face : faces) {
        const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
        for (int i = 0; i < 4; ++i) {
            vertices.push_back({face.corners[i], face.normal, uvs[i], white});
        }
        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

// コイン用の円柱。
bool CreateCoinMesh(Graphics::GraphicsDevice& graphics,
                    Graphics::VertexBuffer& vb, Graphics::IndexBuffer& ib) {
    constexpr int kSegments = 20;
    constexpr float kRadius = 0.45f;
    constexpr float kHalfHeight = 0.06f;
    const Core::Color gold{1.0f, 0.82f, 0.25f, 1.0f};

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    const auto point = [](float angle, float y) {
        return Core::Vec3{kRadius * std::cos(angle), y, kRadius * std::sin(angle)};
    };

    for (int i = 0; i < kSegments; ++i) {
        const float a0 = static_cast<float>(i) / kSegments * 6.2831853f;
        const float a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
        const Core::Vec3 n0{std::cos(a0), 0.0f, std::sin(a0)};
        const Core::Vec3 n1{std::cos(a1), 0.0f, std::sin(a1)};

        // 側面
        const std::uint32_t sideBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({point(a0, kHalfHeight), n0, {0.0f, 0.0f}, gold});
        vertices.push_back({point(a1, kHalfHeight), n1, {1.0f, 0.0f}, gold});
        vertices.push_back({point(a1, -kHalfHeight), n1, {1.0f, 1.0f}, gold});
        vertices.push_back({point(a0, -kHalfHeight), n0, {0.0f, 1.0f}, gold});
        indices.insert(indices.end(),
                       {sideBase, sideBase + 1, sideBase + 2, sideBase, sideBase + 2, sideBase + 3});

        // 上面（中心と縁の三角形）
        const std::uint32_t topBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({{0.0f, kHalfHeight, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.5f, 0.5f}, gold});
        vertices.push_back({point(a1, kHalfHeight), {0.0f, 1.0f, 0.0f}, {0.5f, 0.0f}, gold});
        vertices.push_back({point(a0, kHalfHeight), {0.0f, 1.0f, 0.0f}, {0.0f, 0.5f}, gold});
        indices.insert(indices.end(), {topBase, topBase + 1, topBase + 2});

        // 下面
        const std::uint32_t bottomBase = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({{0.0f, -kHalfHeight, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.5f, 0.5f}, gold});
        vertices.push_back({point(a0, -kHalfHeight), {0.0f, -1.0f, 0.0f}, {0.0f, 0.5f}, gold});
        vertices.push_back({point(a1, -kHalfHeight), {0.0f, -1.0f, 0.0f}, {0.5f, 0.0f}, gold});
        indices.insert(indices.end(), {bottomBase, bottomBase + 1, bottomBase + 2});
    }
    return CreateMesh(graphics, vertices, indices, vb, ib);
}

bool CreateGroundTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    constexpr std::uint32_t kSize = 128;
    constexpr std::uint32_t kCell = 64;
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);
    for (std::uint32_t y = 0; y < kSize; ++y) {
        for (std::uint32_t x = 0; x < kSize; ++x) {
            const bool isLight = ((x / kCell) + (y / kCell)) % 2 == 0;
            const std::uint8_t value = isLight ? 120 : 85;
            std::uint8_t* pixel = &pixels[(y * kSize + x) * 4];
            pixel[0] = value;
            pixel[1] = value + 15;
            pixel[2] = value + 35;
            pixel[3] = 255;
        }
    }
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixels.data(), kSize, kSize);
}

bool CreateWhiteTexture(Graphics::GraphicsDevice& graphics, Graphics::Texture& outTexture) {
    const std::uint8_t pixel[] = {255, 255, 255, 255};
    return outTexture.CreateFromPixels(graphics.GetDevice(), pixel, 1, 1);
}

} // namespace

bool CoinScene::Initialize(Graphics::GraphicsDevice& graphics, Platform::Input& input,
                           Platform::AudioPlayer& audio) {
    m_graphics = &graphics;
    m_input = &input;
    m_audio = &audio;
    m_random.seed(std::random_device{}());

    ID3D11Device* device = graphics.GetDevice();

    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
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
    if (!CreateGroundMesh(graphics, m_groundMesh.vertexBuffer, m_groundMesh.indexBuffer)) {
        return false;
    }
    if (!CreateCubeMesh(graphics, m_cubeMesh.vertexBuffer, m_cubeMesh.indexBuffer)) {
        return false;
    }
    if (!CreateCoinMesh(graphics, m_coinMesh.vertexBuffer, m_coinMesh.indexBuffer)) {
        return false;
    }
    if (!CreateGroundTexture(graphics, m_groundTexture)) {
        return false;
    }
    if (!CreateWhiteTexture(graphics, m_whiteTexture)) {
        return false;
    }
    if (!m_spriteBatch.Initialize(graphics)) {
        return false;
    }
    if (!m_textRenderer.Initialize(graphics)) {
        return false;
    }

    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;

    HRESULT hr = device->CreateSamplerState(&samplerDesc, &m_samplerState);
    if (FAILED(hr)) {
        Core::LogError("CreateSamplerState (coin) failed");
        return false;
    }

    // 障害物の立方体（位置・大きさ・色）。
    m_obstacles = {
        {{-8.0f, 1.0f, -6.0f}, {3.0f, 2.0f, 3.0f}, {0.55f, 0.45f, 0.85f, 1.0f}},
        {{6.0f, 1.5f, -10.0f}, {2.0f, 3.0f, 2.0f}, {0.40f, 0.70f, 0.90f, 1.0f}},
        {{10.0f, 0.75f, 4.0f}, {4.0f, 1.5f, 2.0f}, {0.85f, 0.50f, 0.45f, 1.0f}},
        {{-12.0f, 1.25f, 8.0f}, {2.5f, 2.5f, 2.5f}, {0.45f, 0.85f, 0.55f, 1.0f}},
        {{0.0f, 1.0f, 2.0f}, {2.0f, 2.0f, 2.0f}, {0.90f, 0.75f, 0.40f, 1.0f}},
        {{-4.0f, 0.5f, 14.0f}, {5.0f, 1.0f, 2.0f}, {0.60f, 0.60f, 0.70f, 1.0f}},
        {{14.0f, 2.0f, -2.0f}, {2.0f, 4.0f, 2.0f}, {0.50f, 0.55f, 0.90f, 1.0f}},
        {{-15.0f, 0.75f, -12.0f}, {2.0f, 1.5f, 4.0f}, {0.80f, 0.60f, 0.50f, 1.0f}},
    };

    Reset();
    Core::LogInfo("CoinScene initialized");
    return true;
}

void CoinScene::Reset() {
    m_state = State::Ready;
    m_playerPosition = {0.0f, 0.0f, -14.0f};
    m_camera.SetPosition({m_playerPosition.x, kEyeHeight, m_playerPosition.z});
    m_camera.SetYawPitch(0.0f, -0.05f);
    m_timeRemaining = kTimeLimit;
    m_lastSecond = static_cast<int>(kTimeLimit);
    m_coinsCollected = 0;
    m_elapsed = 0.0f;
    for (int i = 0; i < kCoinCount; ++i) {
        SpawnCoin(i);
    }
}

void CoinScene::SpawnCoin(int index) {
    std::uniform_real_distribution<float> dist(-kArenaHalfSize + 2.0f, kArenaHalfSize - 2.0f);
    for (int attempt = 0; attempt < 32; ++attempt) {
        const float x = dist(m_random);
        const float z = dist(m_random);

        bool insideObstacle = false;
        for (const Obstacle& obstacle : m_obstacles) {
            if (std::abs(x - obstacle.center.x) < obstacle.size.x * 0.5f + 1.0f &&
                std::abs(z - obstacle.center.z) < obstacle.size.z * 0.5f + 1.0f) {
                insideObstacle = true;
                break;
            }
        }
        const float dx = x - m_playerPosition.x;
        const float dz = z - m_playerPosition.z;
        if (!insideObstacle && dx * dx + dz * dz > 9.0f) {
            m_coinPositions[index] = {x, 0.9f, z};
            return;
        }
    }
    m_coinPositions[index] = {0.0f, 0.9f, 8.0f};
}

void CoinScene::UpdatePlayer(float deltaTime) {
    constexpr float kRotateSpeed = 1.8f;
    constexpr float kMouseSensitivity = 0.005f;

    // 視点回転（矢印キーとマウスドラッグ）。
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
    const Core::Vec2 mouse = m_input->GetMousePosition();
    if (m_input->IsMouseButtonDown(0) && m_hasPreviousMouse) {
        deltaYaw += (mouse.x - m_previousMouse.x) * kMouseSensitivity;
        deltaPitch -= (mouse.y - m_previousMouse.y) * kMouseSensitivity;
    }
    m_previousMouse = mouse;
    m_hasPreviousMouse = true;
    m_camera.Rotate(deltaYaw, deltaPitch);

    if (m_state != State::Playing) {
        return;
    }

    // 地面に沿った移動（視点の上下には影響されない）。
    const Core::Vec3 forward3 = m_camera.GetForward();
    const Core::Vec3 forward = Core::Vec3{forward3.x, 0.0f, forward3.z}.Normalized();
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
    if (move.Length() > 0.0f) {
        m_playerPosition = m_playerPosition + move.Normalized() * (kMoveSpeed * deltaTime);
    }

    // アリーナの外へ出ないようにする。
    const float limit = kArenaHalfSize - kPlayerRadius;
    m_playerPosition.x = std::clamp(m_playerPosition.x, -limit, limit);
    m_playerPosition.z = std::clamp(m_playerPosition.z, -limit, limit);

    // 障害物との衝突（XZ平面で円と矩形の押し戻し）。
    for (const Obstacle& obstacle : m_obstacles) {
        const float halfX = obstacle.size.x * 0.5f;
        const float halfZ = obstacle.size.z * 0.5f;
        const float closestX = std::clamp(m_playerPosition.x,
                                          obstacle.center.x - halfX, obstacle.center.x + halfX);
        const float closestZ = std::clamp(m_playerPosition.z,
                                          obstacle.center.z - halfZ, obstacle.center.z + halfZ);
        const float dx = m_playerPosition.x - closestX;
        const float dz = m_playerPosition.z - closestZ;
        const float distanceSq = dx * dx + dz * dz;
        if (distanceSq >= kPlayerRadius * kPlayerRadius) {
            continue;
        }
        if (distanceSq > 0.0001f) {
            const float distance = std::sqrt(distanceSq);
            m_playerPosition.x = closestX + dx / distance * kPlayerRadius;
            m_playerPosition.z = closestZ + dz / distance * kPlayerRadius;
        } else {
            // 中心が矩形の内側にある場合は近い辺へ押し出す。
            const float pushX = halfX + kPlayerRadius - std::abs(m_playerPosition.x - obstacle.center.x);
            const float pushZ = halfZ + kPlayerRadius - std::abs(m_playerPosition.z - obstacle.center.z);
            if (pushX < pushZ) {
                m_playerPosition.x = obstacle.center.x +
                    (m_playerPosition.x < obstacle.center.x ? -halfX - kPlayerRadius : halfX + kPlayerRadius);
            } else {
                m_playerPosition.z = obstacle.center.z +
                    (m_playerPosition.z < obstacle.center.z ? -halfZ - kPlayerRadius : halfZ + kPlayerRadius);
            }
        }
    }

    m_camera.SetPosition({m_playerPosition.x, kEyeHeight, m_playerPosition.z});

    // コイン取得判定。
    for (int i = 0; i < kCoinCount; ++i) {
        const float dx = m_playerPosition.x - m_coinPositions[i].x;
        const float dz = m_playerPosition.z - m_coinPositions[i].z;
        if (dx * dx + dz * dz < 1.2f * 1.2f) {
            ++m_coinsCollected;
            SpawnCoin(i);
            m_audio->PlayNotes(kCoinPickupSound, std::size(kCoinPickupSound),
                               Platform::Waveform::Square, 0.30f);
        }
    }
}

void CoinScene::Update(float deltaTime) {
    m_elapsed += deltaTime;
    UpdatePlayer(deltaTime);

    switch (m_state) {
    case State::Ready:
        if (m_input->IsKeyPressed(Platform::Key::Space)) {
            m_state = State::Playing;
            m_audio->PlayNotes(kGameStartSound, std::size(kGameStartSound),
                               Platform::Waveform::Square, 0.35f);
        }
        break;
    case State::Playing:
        m_timeRemaining -= deltaTime;
        // 残り5秒から1秒ごとにカウント音を鳴らす。
        if (const int second = static_cast<int>(std::ceil(m_timeRemaining));
            second != m_lastSecond) {
            m_lastSecond = second;
            if (second <= 5 && second > 0) {
                m_audio->PlayTone(1200.0f, 0.03f, Platform::Waveform::Square, 0.20f);
            }
        }
        if (m_timeRemaining <= 0.0f) {
            m_timeRemaining = 0.0f;
            m_state = State::Finished;
            m_audio->PlayNotes(kTimeUpSound, std::size(kTimeUpSound),
                               Platform::Waveform::Triangle, 0.40f);
        }
        break;
    case State::Finished:
        if (m_input->IsKeyPressed(Platform::Key::Space)) {
            Reset();
        }
        break;
    }
}

void CoinScene::DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                         Graphics::Texture& texture, const Core::Color& tint) {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    TransformConstants constants;
    constants.world = world;
    constants.mvp = Core::Mat4Multiply(world, viewProjection);
    constants.tint = tint;
    m_constantBuffer.Update(context, &constants, sizeof(constants));

    mesh.vertexBuffer.Bind(context);
    mesh.indexBuffer.Bind(context);
    ID3D11ShaderResourceView* view = texture.GetView();
    context->PSSetShaderResources(0, 1, &view);
    context->DrawIndexed(mesh.indexBuffer.GetCount(), 0, 0);
}

void CoinScene::Render() {
    ID3D11DeviceContext* context = m_graphics->GetContext();

    const float aspect = static_cast<float>(m_graphics->GetWidth()) /
                         static_cast<float>(m_graphics->GetHeight());
    const Core::Mat4 view = m_camera.GetViewMatrix();
    const Core::Mat4 projection = Core::Mat4PerspectiveFovLH(1.0471975f, aspect, 0.1f, 100.0f);
    const Core::Mat4 viewProjection = Core::Mat4Multiply(view, projection);

    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    m_vertexShader.Bind(context);
    m_pixelShader.Bind(context);
    m_constantBuffer.BindVertexShader(context, 0);
    // ピクセルシェーダも tint を使うため、定数バッファをピクセルシェーダ側にも
    // バインドする（未バインドだと tint がゼロになり画面が真っ黒になる）。
    m_constantBuffer.BindPixelShader(context, 0);
    context->PSSetSamplers(0, 1, m_samplerState.GetAddressOf());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 地面。
    DrawMesh(m_groundMesh, Core::Mat4Identity(), viewProjection, m_groundTexture);

    // 障害物（色は定数バッファの tint で付ける）。
    for (const Obstacle& obstacle : m_obstacles) {
        const Core::Mat4 world = Core::Mat4Multiply(
            Core::Mat4Scaling(obstacle.size.x, obstacle.size.y, obstacle.size.z),
            Core::Mat4Translation(obstacle.center.x, obstacle.center.y, obstacle.center.z));
        DrawMesh(m_cubeMesh, world, viewProjection, m_whiteTexture, obstacle.color);
    }

    // コイン（回転しながら上下に揺れる）。
    for (int i = 0; i < kCoinCount; ++i) {
        const float bob = std::sin(m_elapsed * 2.0f + static_cast<float>(i) * 1.3f) * 0.15f;
        const Core::Mat4 world = Core::Mat4Multiply(
            Core::Mat4Multiply(Core::Mat4RotationX(0.3f), Core::Mat4RotationY(m_elapsed * 2.5f + i)),
            Core::Mat4Translation(m_coinPositions[i].x, m_coinPositions[i].y + bob, m_coinPositions[i].z));
        DrawMesh(m_coinMesh, world, viewProjection, m_whiteTexture);
    }

    // 2Dオーバーレイ（HUD）。3D描画の上に重ねる。
    const float width = static_cast<float>(m_graphics->GetWidth());
    const float height = static_cast<float>(m_graphics->GetHeight());
    const Core::Color textColor{0.90f, 0.95f, 1.0f, 1.0f};

    m_spriteBatch.Begin();
    const int seconds = static_cast<int>(std::ceil(m_timeRemaining));
    m_textRenderer.DrawText(m_spriteBatch, "TIME " + std::to_string(seconds), {24.0f, 16.0f}, 3.0f, textColor);
    const std::string coinsText = "COINS " + std::to_string(m_coinsCollected);
    m_textRenderer.DrawText(m_spriteBatch, coinsText,
                            {width - 24.0f - m_textRenderer.MeasureText(coinsText, 3.0f), 16.0f}, 3.0f, textColor);

    const auto drawCentered = [&](const std::string& text, float y, float scale, const Core::Color& color) {
        m_textRenderer.DrawText(m_spriteBatch, text,
                                {(width - m_textRenderer.MeasureText(text, scale)) * 0.5f, y}, scale, color);
    };
    switch (m_state) {
    case State::Ready:
        drawCentered("COIN COLLECT", height * 0.5f - 60.0f, 4.0f, {1.0f, 0.85f, 0.35f, 1.0f});
        drawCentered("PRESS SPACE", height * 0.5f, 3.0f, textColor);
        break;
    case State::Finished:
        drawCentered("TIME UP!", height * 0.5f - 60.0f, 4.0f, {1.0f, 0.85f, 0.35f, 1.0f});
        drawCentered("COINS " + std::to_string(m_coinsCollected), height * 0.5f - 10.0f, 3.0f, textColor);
        drawCentered("PRESS SPACE", height * 0.5f + 30.0f, 3.0f, textColor);
        break;
    case State::Playing:
        break;
    }
    m_spriteBatch.End();
}

} // namespace MuDX::App
