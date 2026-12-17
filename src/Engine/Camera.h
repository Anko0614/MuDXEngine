#pragma once

#include "../Core/Math.h"

namespace MuDX::Engine {

// 3Dカメラ。位置と向き（ヨー・ピッチ）からビュー行列を作る。
// ヨーはY軸まわりの回転、ピッチは上下の首振りを表す（ラジアン）。
class Camera {
public:
    Core::Vec3 GetPosition() const { return m_position; }
    void SetPosition(Core::Vec3 position) { m_position = position; }

    float GetYaw() const { return m_yaw; }
    float GetPitch() const { return m_pitch; }
    void SetYawPitch(float yaw, float pitch);

    // カメラの前方ベクトル。
    Core::Vec3 GetForward() const;
    // カメラの右方向ベクトル（真上・真下を向いてもヨーから決まる）。
    Core::Vec3 GetRight() const;
    // カメラの上方向ベクトル（真上ビューでは +Z、真下ビューでは -Z）。
    Core::Vec3 GetUpVector() const;

    void Move(Core::Vec3 delta) { m_position = m_position + delta; }
    void Rotate(float deltaYaw, float deltaPitch);

    Core::Mat4 GetViewMatrix() const;

private:
    Core::Vec3 m_position{0.0f, 1.2f, -4.5f};
    float m_yaw = 0.0f;
    float m_pitch = -0.25f;
};

} // namespace MuDX::Engine
