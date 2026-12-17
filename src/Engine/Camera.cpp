#include "Camera.h"

#include <algorithm>
#include <cmath>

namespace MuDX::Engine {

namespace {

// ピッチは真上・真下（±π/2）まで許す。上方向はヨー・ピッチから
// 連続に決まる（Core::UpFromYawPitch）ため、極でもビュー行列は安定する。
constexpr float kMaxPitch = 1.5707963f; // π/2
constexpr float kPi = 3.14159265f;

// 角度を -π〜π に丸める（ヨーの蓄積で精度が落ちないようにする）。
float WrapYaw(float yaw) {
    float wrapped = std::fmod(yaw + kPi, 2.0f * kPi);
    if (wrapped < 0.0f) {
        wrapped += 2.0f * kPi;
    }
    return wrapped - kPi;
}

} // namespace

void Camera::SetPosition(Core::Vec3 position) {
    // 非有限の位置は受け付けない（ビュー行列全体が壊れるため）。
    if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z)) {
        return;
    }
    m_position = position;
}

void Camera::SetYawPitch(float yaw, float pitch) {
    // 非有限の向きは受け付けない。std::clamp は NaN をそのまま通すため先に弾く。
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) {
        return;
    }
    m_yaw = WrapYaw(yaw);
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

void Camera::Move(Core::Vec3 delta) {
    SetPosition(m_position + delta);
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
