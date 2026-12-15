namespace MuDX.Scripting;

/// <summary>キーコード。数値はネイティブ側の対応表と一致させること。</summary>
public enum KeyCode
{
    Left = 0,
    Right = 1,
    Up = 2,
    Down = 3,
    W = 4,
    A = 5,
    S = 6,
    D = 7,
    Q = 8,
    E = 9,
    R = 10,
    Space = 11,
    Escape = 12,
    Enter = 13,
    Delete = 14,
    Num1 = 15,
    Num2 = 16,
    Num3 = 17,
    F1 = 18,
    M = 19,
    Shift = 20,
    Ctrl = 21,
    Alt = 22,
}

/// <summary>マウスボタン。</summary>
public enum MouseButton
{
    Left = 0,
    Right = 1,
    Middle = 2,
}

/// <summary>キーボードとマウスの入力状態。</summary>
public static class Input
{
    /// <summary>キーが押されている間 true。</summary>
    public static bool GetKey(KeyCode key) => Native.IsKeyDown((int)key);

    /// <summary>キーが押された瞬間のステップだけ true（取りこぼしなし）。</summary>
    public static bool GetKeyDown(KeyCode key) => Native.IsKeyPressed((int)key);

    /// <summary>マウスボタンが押されている間 true。</summary>
    public static bool GetMouseButton(MouseButton button) => Native.IsMouseDown((int)button);
}
