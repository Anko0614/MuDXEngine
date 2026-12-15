#pragma once

#include <cmath>

namespace MuDX::Core {

// 2次元ベクトル。2D描画やUIの座標に使う。
struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    Vec2 operator+(Vec2 rhs) const { return {x + rhs.x, y + rhs.y}; }
    Vec2 operator-(Vec2 rhs) const { return {x - rhs.x, y - rhs.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
    float Length() const { return std::sqrt(x * x + y * y); }
};

// 3次元ベクトル。3Dの位置・方向に使う。
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(Vec3 rhs) const { return {x + rhs.x, y + rhs.y, z + rhs.z}; }
    Vec3 operator-(Vec3 rhs) const { return {x - rhs.x, y - rhs.y, z - rhs.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    float Length() const { return std::sqrt(x * x + y * y + z * z); }
};

// RGBAカラー。各成分は 0.0〜1.0。
struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

// 4x4行列（行優先、行ベクトル方式）。DirectXMath の慣習に合わせている。
// 変換は「ベクトル × 行列」で行い、合成は左から順に適用される。
struct Mat4 {
    float m[4][4] = {
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 0.0f, 1.0f},
    };
};

inline Mat4 Mat4Identity() {
    return Mat4{};
}

// 行列の積。a の変換のあとに b の変換が適用される。
inline Mat4 Mat4Multiply(const Mat4& a, const Mat4& b) {
    Mat4 result{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[i][k] * b.m[k][j];
            }
            result.m[i][j] = sum;
        }
    }
    return result;
}

// Y軸まわりの回転行列。角度はラジアン。
inline Mat4 Mat4RotationY(float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat4 result{};
    result.m[0][0] = c;
    result.m[0][2] = s;
    result.m[2][0] = -s;
    result.m[2][2] = c;
    return result;
}

// 平行移動行列。
inline Mat4 Mat4Translation(float x, float y, float z) {
    Mat4 result{};
    result.m[3][0] = x;
    result.m[3][1] = y;
    result.m[3][2] = z;
    return result;
}

// 透視投影行列（左手座標系）。3D描画で使う。
// fovYRadians は縦方向の視野角、aspect は画面の縦横比（幅÷高さ）。
inline Mat4 Mat4PerspectiveFovLH(float fovYRadians, float aspect, float nearZ, float farZ) {
    const float f = 1.0f / std::tan(fovYRadians * 0.5f);
    Mat4 result{};
    result.m[0][0] = f / aspect;
    result.m[1][1] = f;
    result.m[2][2] = farZ / (farZ - nearZ);
    result.m[2][3] = 1.0f;
    result.m[3][2] = -nearZ * farZ / (farZ - nearZ);
    result.m[3][3] = 0.0f;
    return result;
}

// 平行投影行列（左手座標系）。2D描画で使う（M2で使用予定）。
inline Mat4 Mat4OrthographicLH(float width, float height, float nearZ, float farZ) {
    Mat4 result{};
    result.m[0][0] = 2.0f / width;
    result.m[1][1] = 2.0f / height;
    result.m[2][2] = 1.0f / (farZ - nearZ);
    result.m[3][2] = -nearZ / (farZ - nearZ);
    return result;
}

// 任意範囲の平行投影行列（左手座標系）。
// 画面ピクセル座標（左上原点、y下向き）には left=0, right=幅, top=0, bottom=高さ を渡す。
inline Mat4 Mat4OrthographicOffCenterLH(float left, float right, float top, float bottom,
                                        float nearZ, float farZ) {
    Mat4 result{};
    result.m[0][0] = 2.0f / (right - left);
    result.m[1][1] = 2.0f / (top - bottom);
    result.m[2][2] = 1.0f / (farZ - nearZ);
    result.m[3][0] = -(right + left) / (right - left);
    result.m[3][1] = -(top + bottom) / (top - bottom);
    result.m[3][2] = -nearZ / (farZ - nearZ);
    return result;
}

} // namespace MuDX::Core
