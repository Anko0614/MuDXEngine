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
    Vec3 Normalized() const {
        const float length = Length();
        return length > 0.0f ? (*this) * (1.0f / length) : Vec3{};
    }
};

// 内積。2つのベクトルの向きの近さを表す。
inline float Vec3Dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// 外積。2つのベクトルに直交するベクトルを返す。
inline Vec3 Vec3Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// ヨー（Y軸まわり）とピッチ（上下）から前方ベクトルを作る。
// ヨー0・ピッチ0で +Z を向く。エディタカメラと軸方向ビューで共有する。
inline Vec3 ForwardFromYawPitch(float yaw, float pitch) {
    const float cosPitch = std::cos(pitch);
    return {std::sin(yaw) * cosPitch, std::sin(pitch), std::cos(yaw) * cosPitch};
}

// ヨー・ピッチに対する右方向ベクトル（世界Y軸との外積）。
// 真上・真下（ピッチ±π/2）では外積が潰れるため、ヨーから右方向を決める
// （ピッチが極へ近づく場合の極限と一致し、連続に繋がる）。
inline Vec3 RightFromYawPitch(float yaw, float pitch) {
    const Vec3 forward = ForwardFromYawPitch(yaw, pitch);
    const Vec3 right = Vec3Cross({0.0f, 1.0f, 0.0f}, forward);
    if (right.Length() < 1e-4f) {
        return {std::cos(yaw), 0.0f, -std::sin(yaw)};
    }
    return right.Normalized();
}

// ヨー・ピッチに対する上方向ベクトル（前方×右）。
// 真上ビュー（ピッチ-π/2、ヨー0）では +Z、真下ビューでは -Z になる。
inline Vec3 UpFromYawPitch(float yaw, float pitch) {
    return Vec3Cross(ForwardFromYawPitch(yaw, pitch), RightFromYawPitch(yaw, pitch));
}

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

// X軸まわりの回転行列。角度はラジアン。
inline Mat4 Mat4RotationX(float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat4 result{};
    result.m[1][1] = c;
    result.m[1][2] = s;
    result.m[2][1] = -s;
    result.m[2][2] = c;
    return result;
}

// 拡大縮小行列。
inline Mat4 Mat4Scaling(float x, float y, float z) {
    Mat4 result{};
    result.m[0][0] = x;
    result.m[1][1] = y;
    result.m[2][2] = z;
    return result;
}

// カメラのビュー行列（左手座標系）。
// eye の位置から target を向き、up を上方向とする。
inline Mat4 Mat4LookAtLH(Vec3 eye, Vec3 target, Vec3 up) {
    const Vec3 zAxis = (target - eye).Normalized();
    const Vec3 xAxis = Vec3Cross(up, zAxis).Normalized();
    const Vec3 yAxis = Vec3Cross(zAxis, xAxis);

    Mat4 result{};
    result.m[0][0] = xAxis.x;
    result.m[0][1] = yAxis.x;
    result.m[0][2] = zAxis.x;
    result.m[1][0] = xAxis.y;
    result.m[1][1] = yAxis.y;
    result.m[1][2] = zAxis.y;
    result.m[2][0] = xAxis.z;
    result.m[2][1] = yAxis.z;
    result.m[2][2] = zAxis.z;
    result.m[3][0] = -Vec3Dot(xAxis, eye);
    result.m[3][1] = -Vec3Dot(yAxis, eye);
    result.m[3][2] = -Vec3Dot(zAxis, eye);
    return result;
}

// Z軸まわりの回転行列。角度はラジアン。
inline Mat4 Mat4RotationZ(float radians) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    Mat4 result{};
    result.m[0][0] = c;
    result.m[0][1] = s;
    result.m[1][0] = -s;
    result.m[1][1] = c;
    return result;
}

// 位置・回転（Euler角、ラジアン）・拡大からワールド行列を作る。
// 適用順は 拡大 → X回転 → Y回転 → Z回転 → 平行移動。
inline Mat4 Mat4ComposeTRS(Vec3 position, Vec3 rotationEuler, Vec3 scale) {
    Mat4 result = Mat4Scaling(scale.x, scale.y, scale.z);
    result = Mat4Multiply(result, Mat4RotationX(rotationEuler.x));
    result = Mat4Multiply(result, Mat4RotationY(rotationEuler.y));
    result = Mat4Multiply(result, Mat4RotationZ(rotationEuler.z));
    result = Mat4Multiply(result, Mat4Translation(position.x, position.y, position.z));
    return result;
}

// 点を行列で変換する（平行移動を含む）。
inline Vec3 Mat4TransformPoint(const Mat4& m, Vec3 v) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] + m.m[3][0],
            v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] + m.m[3][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] + m.m[3][2]};
}

// 方向ベクトルを行列で変換する（平行移動を含まない）。
inline Vec3 Mat4TransformDirection(const Mat4& m, Vec3 v) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0],
            v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2]};
}

// 逆行列。逆行列が存在しない場合は単位行列を返す。
inline Mat4 Mat4Inverse(const Mat4& m) {
    const float a00 = m.m[0][0], a01 = m.m[0][1], a02 = m.m[0][2], a03 = m.m[0][3];
    const float a10 = m.m[1][0], a11 = m.m[1][1], a12 = m.m[1][2], a13 = m.m[1][3];
    const float a20 = m.m[2][0], a21 = m.m[2][1], a22 = m.m[2][2], a23 = m.m[2][3];
    const float a30 = m.m[3][0], a31 = m.m[3][1], a32 = m.m[3][2], a33 = m.m[3][3];

    const float b00 = a00 * a11 - a01 * a10;
    const float b01 = a00 * a12 - a02 * a10;
    const float b02 = a00 * a13 - a03 * a10;
    const float b03 = a01 * a12 - a02 * a11;
    const float b04 = a01 * a13 - a03 * a11;
    const float b05 = a02 * a13 - a03 * a12;
    const float b06 = a20 * a31 - a21 * a30;
    const float b07 = a20 * a32 - a22 * a30;
    const float b08 = a20 * a33 - a23 * a30;
    const float b09 = a21 * a32 - a22 * a31;
    const float b10 = a21 * a33 - a23 * a31;
    const float b11 = a22 * a33 - a23 * a32;

    const float det = b00 * b11 - b01 * b10 + b02 * b09 + b03 * b08 - b04 * b07 + b05 * b06;
    // 非有限の行列では逆行列も非有限になり全体へ伝播するため、単位行列へ寄せる。
    if (det == 0.0f || !std::isfinite(det)) {
        return Mat4Identity();
    }
    const float invDet = 1.0f / det;

    Mat4 result{};
    result.m[0][0] = (a11 * b11 - a12 * b10 + a13 * b09) * invDet;
    result.m[0][1] = (a02 * b10 - a01 * b11 - a03 * b09) * invDet;
    result.m[0][2] = (a31 * b05 - a32 * b04 + a33 * b03) * invDet;
    result.m[0][3] = (a22 * b04 - a21 * b05 - a23 * b03) * invDet;
    result.m[1][0] = (a12 * b08 - a10 * b11 - a13 * b07) * invDet;
    result.m[1][1] = (a00 * b11 - a02 * b08 + a03 * b07) * invDet;
    result.m[1][2] = (a32 * b02 - a30 * b05 - a33 * b01) * invDet;
    result.m[1][3] = (a20 * b05 - a22 * b02 + a23 * b01) * invDet;
    result.m[2][0] = (a10 * b10 - a11 * b08 + a13 * b06) * invDet;
    result.m[2][1] = (a01 * b08 - a00 * b10 - a03 * b06) * invDet;
    result.m[2][2] = (a30 * b04 - a31 * b02 + a33 * b00) * invDet;
    result.m[2][3] = (a21 * b02 - a20 * b04 - a23 * b00) * invDet;
    result.m[3][0] = (a11 * b07 - a10 * b09 - a12 * b06) * invDet;
    result.m[3][1] = (a00 * b09 - a01 * b07 + a02 * b06) * invDet;
    result.m[3][2] = (a31 * b01 - a30 * b03 - a32 * b00) * invDet;
    result.m[3][3] = (a20 * b03 - a21 * b01 + a22 * b00) * invDet;
    return result;
}

// ワールド行列を位置・回転（Euler角）・拡大へ分解する。
// Mat4ComposeTRS の逆変換。せん断（shear）を含む行列は、行を直交化して
// 「位置と回転を優先し、拡縮は近似」の形に落とす。直交化した回転で再合成
// すると行が直交になるため、分解→再合成を繰り返しても誤差が発散しない。
inline void Mat4DecomposeTRS(const Mat4& m, Vec3& outPosition, Vec3& outRotationEuler,
                             Vec3& outScale) {
    outPosition = {m.m[3][0], m.m[3][1], m.m[3][2]};

    Vec3 rows[3] = {{m.m[0][0], m.m[0][1], m.m[0][2]},
                    {m.m[1][0], m.m[1][1], m.m[1][2]},
                    {m.m[2][0], m.m[2][1], m.m[2][2]}};
    // 長さは二乗和のあふれを避けるため double で求める。
    float lengths[3];
    for (int i = 0; i < 3; ++i) {
        const double x = rows[i].x, y = rows[i].y, z = rows[i].z;
        lengths[i] = static_cast<float>(std::sqrt(x * x + y * y + z * z));
    }
    const float det = Vec3Dot(rows[0], Vec3Cross(rows[1], rows[2]));

    // 潰れた行（長さ≈0）は方向が失われているため、他2行の外積で方向だけ
    // 復元する（拡縮0は保つ）。これにより scale(0,1,1) 等でも回転が残り、
    // 再合成誤差はほぼ0になる。2行以上潰れている場合は残った行に直交する
    // 任意の軸で補う（潰れた軸は再合成で0倍されるため誤差にならない）。
    constexpr float kCollapsedLength = 1e-8f;
    const bool collapsed[3] = {lengths[0] <= kCollapsedLength,
                               lengths[1] <= kCollapsedLength,
                               lengths[2] <= kCollapsedLength};
    const int collapsedCount = (collapsed[0] ? 1 : 0) + (collapsed[1] ? 1 : 0) +
                               (collapsed[2] ? 1 : 0);

    Vec3 row0{};
    Vec3 row1{};
    Vec3 row2{};
    if (collapsedCount >= 2) {
        // 残った行（あれば）の方向を保ち、他は直交する任意の軸で補う。
        outScale = {0.0f, 0.0f, 0.0f};
        if (collapsedCount == 3) {
            row0 = {1.0f, 0.0f, 0.0f};
            row1 = {0.0f, 1.0f, 0.0f};
            row2 = {0.0f, 0.0f, 1.0f};
        } else {
            const int alive = collapsed[0] ? (collapsed[1] ? 2 : 1) : 0;
            const Vec3 a = rows[alive] * (1.0f / lengths[alive]);
            const Vec3 seed =
                (std::abs(a.x) <= std::abs(a.y) && std::abs(a.x) <= std::abs(a.z))
                    ? Vec3{1.0f, 0.0f, 0.0f}
                    : (std::abs(a.y) <= std::abs(a.z) ? Vec3{0.0f, 1.0f, 0.0f}
                                                      : Vec3{0.0f, 0.0f, 1.0f});
            const Vec3 other = Vec3Cross(a, seed).Normalized();
            // 巡回順（row2 = row0 × row1 等）を保つよう残りの2軸を割り当てる。
            if (alive == 0) {
                row0 = a;
                row1 = other;
                row2 = Vec3Cross(row0, row1);
                outScale.x = lengths[0];
            } else if (alive == 1) {
                row1 = a;
                row2 = other;
                row0 = Vec3Cross(row1, row2);
                outScale.y = lengths[1];
            } else {
                row2 = a;
                row0 = other;
                row1 = Vec3Cross(row2, row0);
                outScale.z = lengths[2];
            }
        }
    } else {
        // Gram-Schmidt（QR分解）で直交化してから回転を取り出す。
        // 拡縮は行長そのものではなく直交化後の残差長にする。行長を使うと
        // せん断分まで拡縮に取り込まれ、再合成→再分解のたびに増幅して
        // 発散する。残差長では再合成した行列の分解が不動点になる。
        Vec3 r0 = rows[0];
        Vec3 r1 = rows[1];
        const Vec3 r2 = rows[2];
        if (collapsed[0]) {
            r0 = Vec3Cross(r1, r2);
        }
        if (collapsed[1]) {
            r1 = Vec3Cross(r2, r0);
        }
        float scaleX = collapsed[0] ? 0.0f : lengths[0];
        row0 = r0.Length() > 0.0f ? r0 * (1.0f / r0.Length()) : Vec3{1.0f, 0.0f, 0.0f};
        Vec3 residual1 = r1 - row0 * Vec3Dot(r1, row0);
        float scaleY = collapsed[1] ? 0.0f : residual1.Length();
        if (residual1.Length() <= 1e-8f) {
            // Y軸がX軸とほぼ平行（極端なせん断）な場合はZ軸側から復元する。
            residual1 = Vec3Cross(r2, row0);
        }
        if (residual1.Length() <= 1e-8f) {
            const Vec3 seed = std::abs(row0.x) <= std::abs(row0.y)
                                  ? Vec3{1.0f, 0.0f, 0.0f}
                                  : Vec3{0.0f, 1.0f, 0.0f};
            residual1 = Vec3Cross(row0, seed);
        }
        row1 = residual1.Normalized();
        row2 = Vec3Cross(row0, row1);
        float scaleZ = Vec3Dot(r2, row2);
        if (det < 0.0f) {
            // 鏡像はX軸の負スケールで表す（従来と同じ規約）。
            scaleX = -scaleX;
            row0 = row0 * -1.0f;
            row2 = Vec3Cross(row0, row1);
            scaleZ = Vec3Dot(r2, row2);
        }
        outScale = {scaleX, scaleY, scaleZ};
    }

    // R = Rx * Ry * Rz の形からEuler角を取り出す（Mat4ComposeTRS と同じ順序）。
    const float sinY = row0.z < -1.0f ? -1.0f : (row0.z > 1.0f ? 1.0f : row0.z);
    const float y = std::asin(sinY);
    float x = 0.0f;
    float z = 0.0f;
    if (std::abs(std::cos(y)) > 1e-4f) {
        x = std::atan2(row1.z, row2.z);
        z = std::atan2(row0.y, row0.x);
    } else {
        // ジンバルロック付近ではZ回転を0に固定する。
        x = std::atan2(-row2.y, row1.y);
    }
    outRotationEuler = {x, y, z};
}

// 法線変換用の行列。左上3x3の逆転置を返す（拡大縮小を含む変換でも法線が正しくなる）。
// 逆行列が存在しない場合は単位行列を返す。
inline Mat4 Mat4NormalMatrix(const Mat4& m) {
    const float a = m.m[0][0], b = m.m[0][1], c = m.m[0][2];
    const float d = m.m[1][0], e = m.m[1][1], f = m.m[1][2];
    const float g = m.m[2][0], h = m.m[2][1], i = m.m[2][2];

    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (det == 0.0f) {
        return Mat4Identity();
    }
    const float invDet = 1.0f / det;

    // 逆行列（余因子行列の転置 ÷ 行列式）を求め、さらに転置して法線用にする。
    Mat4 result{};
    result.m[0][0] = (e * i - f * h) * invDet;
    result.m[0][1] = (f * g - d * i) * invDet;
    result.m[0][2] = (d * h - e * g) * invDet;
    result.m[1][0] = (c * h - b * i) * invDet;
    result.m[1][1] = (a * i - c * g) * invDet;
    result.m[1][2] = (b * g - a * h) * invDet;
    result.m[2][0] = (b * f - c * e) * invDet;
    result.m[2][1] = (c * d - a * f) * invDet;
    result.m[2][2] = (a * e - b * d) * invDet;
    return result;
}

// クォータニオン（回転の表現）。行ベクトル方式の行列と整合するよう、
// QuatMultiply(a, b) は「a の回転のあとに b の回転」を表す
// （Mat4FromQuat(QuatMultiply(a, b)) == Mat4Multiply(Mat4FromQuat(a), Mat4FromQuat(b))）。
struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

inline Quat QuatNormalize(Quat q) {
    const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (length <= 0.0f) {
        return Quat{};
    }
    const float inv = 1.0f / length;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

// 回転の合成。a のあとに b を適用する回転を返す。
inline Quat QuatMultiply(Quat a, Quat b) {
    // Hamilton積 b⊗a（列ベクトル方式で a のあと b を適用する合成と等価）。
    return QuatNormalize({
        b.w * a.x + b.x * a.w + b.y * a.z - b.z * a.y,
        b.w * a.y - b.x * a.z + b.y * a.w + b.z * a.x,
        b.w * a.z + b.x * a.y - b.y * a.x + b.z * a.w,
        b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z,
    });
}

// 逆回転（単位クォータニオン前提の共役）。
inline Quat QuatInverse(Quat q) {
    return QuatNormalize({-q.x, -q.y, -q.z, q.w});
}

// 球面線形補間。t は 0〜1。
inline Quat QuatSlerp(Quat a, Quat b, float t) {
    a = QuatNormalize(a);
    b = QuatNormalize(b);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        // 短い方の弧で補間する。
        b = {-b.x, -b.y, -b.z, -b.w};
        dot = -dot;
    }
    if (dot > 0.9995f) {
        return QuatNormalize({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                              a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
    }
    const float theta = std::acos(dot > 1.0f ? 1.0f : dot);
    const float sinTheta = std::sin(theta);
    const float wa = std::sin((1.0f - t) * theta) / sinTheta;
    const float wb = std::sin(t * theta) / sinTheta;
    return {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb,
            a.w * wa + b.w * wb};
}

// クォータニオンから回転行列（行ベクトル方式）を作る。
inline Mat4 Mat4FromQuat(Quat q) {
    q = QuatNormalize(q);
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    Mat4 result{};
    // 列ベクトル方式の回転行列を転置したもの（行ベクトル方式）。
    result.m[0][0] = 1.0f - 2.0f * (y * y + z * z);
    result.m[0][1] = 2.0f * (x * y + z * w);
    result.m[0][2] = 2.0f * (x * z - y * w);
    result.m[1][0] = 2.0f * (x * y - z * w);
    result.m[1][1] = 1.0f - 2.0f * (x * x + z * z);
    result.m[1][2] = 2.0f * (y * z + x * w);
    result.m[2][0] = 2.0f * (x * z + y * w);
    result.m[2][1] = 2.0f * (y * z - x * w);
    result.m[2][2] = 1.0f - 2.0f * (x * x + y * y);
    return result;
}

// 回転行列（左上3x3、拡大を含まない前提）からクォータニオンを取り出す。
inline Quat QuatFromMat4(const Mat4& m) {
    // 行ベクトル方式の行列は列ベクトル方式の転置なので、転置してから変換する。
    const float m00 = m.m[0][0], m01 = m.m[1][0], m02 = m.m[2][0];
    const float m10 = m.m[0][1], m11 = m.m[1][1], m12 = m.m[2][1];
    const float m20 = m.m[0][2], m21 = m.m[1][2], m22 = m.m[2][2];
    const float trace = m00 + m11 + m22;
    Quat q{};
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    return QuatNormalize(q);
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
