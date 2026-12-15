#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// Windows.h の min/max マクロが std::max などと衝突しないようにする。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "../Core/Math.h"

namespace MuDX::Platform {

// ゲームで使うキー。内部では仮想キーコードに対応付ける。
enum class Key {
    Left,
    Right,
    Up,
    Down,
    W,
    A,
    S,
    D,
    Q,
    E,
    Space,
    Escape,
    Enter,
    Num1,
    Num2,
    Num3,
    F1,
    M,
};

// キーボードとマウスの入力状態を毎フレーム取り込む。
// 「押されているか」と「今フレームで押されたか」の両方を判定できる。
class Input {
public:
    void Initialize(HWND hwnd);
    void Update();

    bool IsKeyDown(Key key) const;
    bool IsKeyPressed(Key key) const;

    // マウス位置（ウィンドウのクライアント領域座標、ピクセル）。
    Core::Vec2 GetMousePosition() const;
    // button: 0=左、1=右、2=中。
    bool IsMouseButtonDown(int button) const;
    bool IsMouseButtonPressed(int button) const;

private:
    static int KeyToVirtualKey(Key key);

    HWND m_hwnd = nullptr;
    bool m_current[256] = {};
    bool m_previous[256] = {};
};

} // namespace MuDX::Platform
