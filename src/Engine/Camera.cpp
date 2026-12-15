#include "Camera.h"

#include <algorithm>
#include <cmath>

namespace MuDX::Engine {

namespace {

// 真上・真下を向くとビュー行列が不安定になるため、ピッチに制限をかける。
constexpr float kMaxPitch = 1.4f;

} // namespace

void Camera::SetYawPitch(float yaw, float pitch) {
    m_yaw = yaw;
    m_pitch = std::clamp(pitch, -kMaxPitch, kMaxPitch);
}

Core::Vec3 Camera::GetForward() const {
    const float cosPitch = std::cos(m_pitch);
    return {std::sin(m_yaw) * cosPitch, std::sin(m_pitch), std::cos(m_yaw) * cosPitch};
}

Core::Vec3 Camera::GetRight() const {
    return Core::Vec3Cross({0.0f, 1.0f, 0.0f}, GetForward()).Normalized();
}

void Camera::Rotate(float deltaYaw, float deltaPitch) {
    SetYawPitch(m_yaw + deltaYaw, m_pitch + deltaPitch);
}

Core::Mat4 Camera::GetViewMatrix() const {
    return Core::Mat4LookAtLH(m_position, m_position + GetForward(), {0.0f, 1.0f, 0.0f});
}

} // namespace MuDX::Engine
