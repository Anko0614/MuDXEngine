#pragma once

namespace MuDX::Editor {

// Viewport画像の矩形（左上原点、ピクセル）。
// マルチビューポート有効時は画面座標、無効時はメインウィンドウの
// クライアント座標になるが、どちらも「マウス座標と同じ座標系」で
// 扱えば計算は変わらない（原点オフセット付きで正しくなる）。
struct ViewportRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

// 点が矩形内にあるか（右端・下端は含まない）。
inline bool IsPointInViewportRect(float pointX, float pointY, const ViewportRect& rect) {
    return rect.width > 0.0f && rect.height > 0.0f && pointX >= rect.x &&
           pointX < rect.x + rect.width && pointY >= rect.y &&
           pointY < rect.y + rect.height;
}

// マウス座標をViewport内のNDC（x,y: -1..1、yは上向き）へ変換する。
// 矩形の大きさが不正な場合は中心（0,0）を返す。
inline void ViewportNdcFromPoint(float pointX, float pointY, const ViewportRect& rect,
                                 float& outNdcX, float& outNdcY) {
    if (rect.width <= 0.0f || rect.height <= 0.0f) {
        outNdcX = 0.0f;
        outNdcY = 0.0f;
        return;
    }
    outNdcX = ((pointX - rect.x) / rect.width) * 2.0f - 1.0f;
    outNdcY = 1.0f - ((pointY - rect.y) / rect.height) * 2.0f;
}

} // namespace MuDX::Editor
