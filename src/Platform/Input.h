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
    R,
    Space,
    Escape,
    Enter,
    Delete,
    Num1,
    Num2,
    Num3,
    F1,
    M,
    Z,
    Y,
    LeftShift,
    RightShift,
    LeftControl,
    RightControl,
    LeftAlt,
    RightAlt,
};

// マウスボタン。
enum class MouseButton {
    Left,
    Right,
    Middle,
};

// キーボードとマウスの入力状態を管理する。
//
// 以前は GetAsyncKeyState のポーリングだったため、フレームの合間の短い
// タップを取りこぼしたり、ウィンドウが非アクティブでも反応したりした。
// 現在はウィンドウメッセージ（イベント駆動）で状態を更新し、
// フレーム開始時に「今フレーム分」として確定する方式にしている。
//
// エッジ判定（押された瞬間・離された瞬間）は2種類ある。
// - IsKeyPressed / IsKeyReleased: 描画フレーム単位。フレーム単位の処理
//   （エディタのカメラやUIなど）で使う。ちょうど1フレームだけ true になる。
// - IsKeyPressedStep / IsKeyReleasedStep: 固定タイムステップ用。
//   ステップが1回も走らなかったフレームでは次フレームへ持ち越され、
//   最初のステップで消費される。ゲームロジック側で取りこぼしを防ぐ。
class Input {
public:
    void Initialize(HWND hwnd);

    // ウィンドウメッセージを入力状態へ反映する（Window から呼ばれる）。
    void HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // フレーム開始時に呼ぶ。蓄積したイベントを今フレーム分として確定する。
    void BeginFrame();
    // 固定タイムステップが1回終わるたびにエンジンが呼ぶ。
    // ステップ用エッジを消費し、2回目以降のステップでは見えなくする。
    void ConsumeStepEdges();
    // ステップ用エッジとステップ用マウス移動量を破棄する。
    // Play開始・シーン遷移の直前に呼び、開始前の入力（Playボタンを押すまでの
    // マウス移動や、前シーンで押されたキー）が新しいシーンへ混入しないようにする。
    // 押されている状態（IsKeyDown）は保持する。
    void ClearStepState();
    // エディタのUI操作（一時停止・コマ送り・再開ボタン等）の直後に呼ぶ。
    // そのクリックのマウス押下状態・ステップ用エッジ・ステップ用移動量が
    // スクリプトへ漏れないよう、物理的に離されるまでマウス入力を抑止する。
    // フレーム単位の判定（IsMouseButtonPressed 等、エディタ自身の操作用）は
    // 抑止しない。マウスが既に離れている場合は蓄積分の破棄だけを行う。
    void SuppressMouseUntilRelease();

    // 画面固定UIがマウス入力を消費しているかを設定する（Play / Player中）。
    // 消費中はステップ用マウス移動量と左ボタン押下がゲーム側へ
    // 渡らない（UIボタン上のクリックでカメラ等が反応しないように）。
    // 右・中ボタンの押下と、そのドラッグ中の移動量は渡る（UIは左クリック
    // だけを扱うため）。フレーム単位の判定（IsMouseButtonPressed 等、
    // エディタ自身の操作用）は消費しない。毎フレーム、ステップ実行前に
    // 設定すること。
    void SetUiMouseConsumed(bool consumed);
    bool IsUiMouseConsumed() const { return m_uiMouseConsumed; }

    // ゲーム入力の受け付け可否を設定する（エディタのGameビュー分離用）。
    // 無効の間、ステップ用エッジ・マウス移動量は蓄積されず、ゲーム向け
    // 判定（IsKeyDownForGame 等）はすべて無入力として返る。エディタ自身の
    // フレーム単位判定（IsKeyDown 等）は影響を受けない。
    // 無効化した時点で蓄積済みのステップ用状態は捨てる（有効化した瞬間に
    // 無効中の押下がまとめて届くのを防ぐ）。Playerでは常に有効のまま使う。
    void SetGameInputEnabled(bool enabled);
    bool IsGameInputEnabled() const { return m_gameInputEnabled; }
    // ゲーム（スクリプト）向けの押下判定。ゲーム入力が無効な間は false。
    bool IsKeyDownForGame(Key key) const;
    bool IsMouseButtonDownForGame(MouseButton button) const;

    bool IsKeyDown(Key key) const;
    bool IsKeyPressed(Key key) const;
    bool IsKeyReleased(Key key) const;
    bool IsKeyPressedStep(Key key) const;
    bool IsKeyReleasedStep(Key key) const;

    // マウス位置（ウィンドウのクライアント領域座標、ピクセル）。
    Core::Vec2 GetMousePosition() const;
    // このフレームのマウス移動量（ピクセル）。Raw Input が使える場合は
    // そちらを優先し、Windows のポインタ加速の影響を受けない。
    Core::Vec2 GetMouseDelta() const;
    // 固定タイムステップ用のマウス移動量。ステップが走るまで持ち越され、
    // 最初のステップで消費される（スクリプトのカメラ操作用）。
    Core::Vec2 GetMouseDeltaStep() const;
    // このフレームのホイール回転量（ノッチ単位。手前に回すと負）。
    float GetMouseWheelDelta() const;

    bool IsMouseButtonDown(MouseButton button) const;
    bool IsMouseButtonPressed(MouseButton button) const;
    bool IsMouseButtonReleased(MouseButton button) const;
    // 抑止・UI消費の影響を受けない物理的な押下状態（画面固定UIの判定用）。
    bool IsMouseButtonPhysicallyDown(MouseButton button) const;

    // 互換用。button: 0=左、1=右、2=中。
    bool IsMouseButtonDown(int button) const;
    bool IsMouseButtonPressed(int button) const;

    // 外部（エディタのマルチビューポート等）から入力状態を注入する。
    // メインウィンドウがフォーカスを失っている間、プラットフォーム
    // ウィンドウ側で受けたキー・マウスをゲーム入力として扱うために使う。
    // BeginFrame の後（フレーム処理中）に呼ぶ前提で、今フレーム分と
    // ステップ用の両方へ即座に反映する。マウス抑止中はステップ側へ渡さない。
    // 注入状態はメインウィンドウ側の物理状態とは別に保持し、どちらか一方が
    // 押されていれば押下として扱う（片方の離上で誤って離上にならない）。
    void InjectKeyState(Key key, bool down);
    void InjectMouseButtonState(MouseButton button, bool down);
    void InjectMouseDelta(Core::Vec2 delta);
    // 注入した押下状態をすべて解放する（転送先のフォーカス喪失時など）。
    // 物理的に押されているキーは押下のまま残る。解放で離上になるものは
    // 今フレーム分とステップ用の離上エッジを立てる（マウス抑止中は
    // ステップ側へ渡さない）。
    void ReleaseInjectedState();

private:
    static int KeyToVirtualKey(Key key);
    static int MouseButtonToVirtualKey(MouseButton button);
    static MouseButton IntToMouseButton(int button);
    // Shift/Ctrl/Alt は左右を区別できる仮想キーコードへ変換する。
    static int NormalizeVirtualKey(WPARAM wParam, LPARAM lParam);

    void SetKeyState(int vk, bool down);
    void SetMouseButtonState(MouseButton button, bool down);
    // 物理状態と注入状態から実効の押下状態（m_down）を更新し、
    // 左右共通の修飾キーコードも合わせる。
    void UpdateGenericModifiers();
    void UpdateCapture();
    void UpdateMousePosition(LPARAM lParam);
    void HandleRawInput(LPARAM lParam);
    void ClearAllState();
    void ResyncHeldState();

    HWND m_hwnd = nullptr;

    bool m_down[256] = {};            // 現在押されているか（物理と注入の実効状態）
    bool m_physicalDown[256] = {};    // メインウィンドウ側の物理的な押下状態
    bool m_injectedDown[256] = {};    // 外部から注入された押下状態
    bool m_pendingPressed[256] = {};  // 次の BeginFrame へ渡す押下エッジ
    bool m_pendingReleased[256] = {}; // 次の BeginFrame へ渡す離上エッジ
    bool m_framePressed[256] = {};    // 今フレームの押下エッジ
    bool m_frameReleased[256] = {};   // 今フレームの離上エッジ
    bool m_stepPressed[256] = {};     // 固定ステップ用の押下エッジ（持ち越しあり）
    bool m_stepReleased[256] = {};    // 固定ステップ用の離上エッジ（持ち越しあり）

    Core::Vec2 m_mousePosition{};
    Core::Vec2 m_lastMousePosition{};
    bool m_hasMousePosition = false;
    Core::Vec2 m_pendingMouseDelta{}; // WM_MOUSEMOVE から蓄積した移動量
    Core::Vec2 m_pendingRawDelta{};   // WM_INPUT（Raw Input）から蓄積した移動量
    bool m_rawSeen = false;           // 蓄積中に Raw Input の移動があったか
    Core::Vec2 m_frameMouseDelta{};
    Core::Vec2 m_stepMouseDelta{}; // ステップ用（持ち越しあり、消費でゼロになる）
    float m_pendingWheel = 0.0f;
    float m_frameWheel = 0.0f;
    // UI操作のクリックをスクリプトへ漏らさないためのマウス抑止中か。
    // 全マウスボタンが物理的に離された時点で解除される。
    bool m_mouseSuppressed = false;
    // 画面固定UIがマウス入力を消費中か（SetUiMouseConsumed で毎フレーム設定）。
    bool m_uiMouseConsumed = false;
    // ゲーム入力を受け付けているか（SetGameInputEnabled で設定）。
    // エディタではGameパネルへホバー/フォーカスがある間だけ有効にする。
    bool m_gameInputEnabled = true;
};

} // namespace MuDX::Platform
