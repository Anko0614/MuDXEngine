#include "Camera.h"

#include <algorithm>
#include <cmath>

namespace MuDX::Engine {

namespace {

// ピッチは真上・真下（±π/2）まで許す。上方向はヨー・ピッチから
// 連続に決まる（Core::UpFromYawPitch）ため、極でもビュー行列は安定する。
constexpr float kMaxPitch = 1.5707963f; // π/2

} // namespace

void Camera::SetYawPitch(float yaw, float pitch) {
    m_yaw = yaw;
    m_pitch = std::clamp(pitch, -kMaxPitch, kMaxPitch);
}

Core::Vec3 Camera::GetForward() const {
    return Core::ForwardFromYawPitch(m_yaw, m_pitch);
}

Core::Vec3 Camera::GetRight() const {
    return Core::RightFromYawPitch(m_yaw, m_pitch);
}

Core::Vec3 Camera::GetUpVector() const {
    return Core::UpFromYawPitch(m_yaw, m_pitch);
}

void Camera::Rotate(float deltaYaw, float deltaPitch) {
    SetYawPitch(m_yaw + deltaYaw, m_pitch + deltaPitch);
}

Core::Mat4 Camera::GetViewMatrix() const {
    // 上方向はヨー・ピッチ由来のものを使う（極以外の角度では
    // 世界Y軸を上方向にした場合と同じビュー行列になる）。
    return Core::Mat4LookAtLH(m_position, m_position + GetForward(), GetUpVector());
}

} // namespace MuDX::Engine
