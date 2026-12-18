#include "Input.h"

#include <cstring>
#include <vector>

namespace MuDX::Platform {

void Input::Initialize(HWND hwnd) {
    m_hwnd = hwnd;

    // Raw Input（マウス）を登録する。WM_MOUSEMOVE と違い、ポインタ加速の
    // 影響を受けない生の移動量が取れるため、カメラ回転が安定する。
    // 登録に失敗しても WM_MOUSEMOVE 側の移動量で代替できる。
    RAWINPUTDEVICE device{};
    device.usUsagePage = 0x01; // Generic Desktop
    device.usUsage = 0x02;     // Mouse
    device.dwFlags = 0;
    device.hwndTarget = hwnd;
    RegisterRawInputDevices(&device, 1, sizeof(device));

    ResyncHeldState();
}

void Input::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        // キーリピート（押しっぱなしの繰り返し）でも SetKeyState 側で
        // エッジは作られないため、そのまま渡してよい。
        SetKeyState(NormalizeVirtualKey(wParam, lParam), true);
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        SetKeyState(NormalizeVirtualKey(wParam, lParam), false);
        break;
    case WM_LBUTTONDOWN:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Left, true);
        break;
    case WM_LBUTTONUP:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Left, false);
        break;
    case WM_RBUTTONDOWN:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Right, true);
        break;
    case WM_RBUTTONUP:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Right, false);
        break;
    case WM_MBUTTONDOWN:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Middle, true);
        break;
    case WM_MBUTTONUP:
        UpdateMousePosition(lParam);
        SetMouseButtonState(MouseButton::Middle, false);
        break;
    case WM_MOUSEMOVE:
        UpdateMousePosition(lParam);
        break;
    case WM_MOUSEWHEEL:
        // 120 が1ノッチ。座標はスクリーン座標のため位置には使わない。
        m_pendingWheel += static_cast<float>(static_cast<short>(HIWORD(wParam))) / 120.0f;
        break;
    case WM_INPUT:
        HandleRawInput(lParam);
        break;
    case WM_KILLFOCUS:
        // フォーカスを失ったら押しっぱなし状態を解消する。
        // Alt+Tab 後に WASD が入りっぱなしになるのを防ぐ。
        ClearAllState();
        break;
    case WM_SETFOCUS:
        ResyncHeldState();
        break;
    case WM_ACTIVATEAPP:
        if (wParam == FALSE) {
            ClearAllState();
        }
        break;
    default:
        break;
    }
    (void)hwnd;
}

void Input::BeginFrame() {
    std::memcpy(m_framePressed, m_pendingPressed, sizeof(m_framePressed));
    std::memcpy(m_frameReleased, m_pendingReleased, sizeof(m_frameReleased));
    if (m_gameInputEnabled) {
        for (int vk = 0; vk < 256; ++vk) {
            // ステップ用エッジは、ステップが走るまで持ち越す。
            m_stepPressed[vk] = m_stepPressed[vk] || m_pendingPressed[vk];
            m_stepReleased[vk] = m_stepReleased[vk] || m_pendingReleased[vk];
        }
    } else {
        // ゲーム入力が無効な間はステップ用エッジを蓄積しない
        // （有効化した瞬間に無効中の押下が届くのを防ぐ）。
        std::memset(m_stepPressed, 0, sizeof(m_stepPressed));
        std::memset(m_stepReleased, 0, sizeof(m_stepReleased));
    }
    std::memset(m_pendingPressed, 0, sizeof(m_pendingPressed));
    std::memset(m_pendingReleased, 0, sizeof(m_pendingReleased));

    // Raw Input の移動量があればそちらを優先する（ポインタ加速なし）。
    m_frameMouseDelta = m_rawSeen ? m_pendingRawDelta : m_pendingMouseDelta;
    // ステップ用は、ステップが走るまで持ち越して蓄積する。
    // マウス抑止中（UI操作のクリック）とゲーム入力無効中は
    // ステップ側へ移動量もエッジも渡さない。
    if (m_mouseSuppressed || !m_gameInputEnabled) {
        const int mouseVks[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
        for (int vk : mouseVks) {
            m_stepPressed[vk] = false;
            m_stepReleased[vk] = false;
        }
        m_stepMouseDelta = {};
    } else {
        m_stepMouseDelta.x += m_frameMouseDelta.x;
        m_stepMouseDelta.y += m_frameMouseDelta.y;
    }
    m_pendingMouseDelta = {};
    m_pendingRawDelta = {};
    m_rawSeen = false;

    m_frameWheel = m_pendingWheel;
    m_pendingWheel = 0.0f;

    // 全マウスボタンが離された状態で1フレーム確定したら抑止を解除する
    // （離上エッジと離上までの移動量を捨て終えてから解除するため）。
    if (m_mouseSuppressed && !m_down[VK_LBUTTON] && !m_down[VK_RBUTTON] &&
        !m_down[VK_MBUTTON]) {
        m_mouseSuppressed = false;
    }
}

void Input::ConsumeStepEdges() {
    std::memset(m_stepPressed, 0, sizeof(m_stepPressed));
    std::memset(m_stepReleased, 0, sizeof(m_stepReleased));
    m_stepMouseDelta = {};
}

void Input::SetGameInputEnabled(bool enabled) {
    if (m_gameInputEnabled == enabled) {
        return;
    }
    m_gameInputEnabled = enabled;
    if (!enabled) {
        // 無効化した時点で蓄積済みのステップ用状態を捨てる。
        // 押下状態（m_down）はエディタ側の判定に使うため残す。
        std::memset(m_stepPressed, 0, sizeof(m_stepPressed));
        std::memset(m_stepReleased, 0, sizeof(m_stepReleased));
        m_stepMouseDelta = {};
    }
}

bool Input::IsKeyDownForGame(Key key) const {
    return m_gameInputEnabled && IsKeyDown(key);
}

bool Input::IsMouseButtonDownForGame(MouseButton button) const {
    return m_gameInputEnabled && IsMouseButtonDown(button);
}

void Input::SetUiMouseConsumed(bool consumed) {
    m_uiMouseConsumed = consumed;
    // 消費中は蓄積済みのステップ用移動量も捨てる
    // （消費解除後に、消費中の移動がまとめて届くのを防ぐ）。
    // ただし右・中ボタンのドラッグ中は移動量をゲーム側へ渡すため捨てない
    // （UIは左クリックだけを扱い、右ドラッグのカメラ操作を奪わない）。
    if (consumed && !m_down[VK_RBUTTON] && !m_down[VK_MBUTTON]) {
        m_stepMouseDelta = {};
    }
}

void Input::SuppressMouseUntilRelease() {
    // 蓄積済みのステップ用状態を捨て、押下中なら離上まで抑止を続ける。
    ClearStepState();
    m_mouseSuppressed = m_down[VK_LBUTTON] || m_down[VK_RBUTTON] || m_down[VK_MBUTTON];
}

void Input::ClearStepState() {
    // 確定済みのステップ用状態と、次フレームへ渡す前の蓄積をどちらも捨てる。
    // 押されている状態（m_down）は実際のキー状態なので残す。
    std::memset(m_stepPressed, 0, sizeof(m_stepPressed));
    std::memset(m_stepReleased, 0, sizeof(m_stepReleased));
    m_stepMouseDelta = {};
    std::memset(m_pendingPressed, 0, sizeof(m_pendingPressed));
    std::memset(m_pendingReleased, 0, sizeof(m_pendingReleased));
    m_pendingMouseDelta = {};
    m_pendingRawDelta = {};
    m_rawSeen = false;
}

int Input::KeyToVirtualKey(Key key) {
    switch (key) {
    case Key::Left: return VK_LEFT;
    case Key::Right: return VK_RIGHT;
    case Key::Up: return VK_UP;
    case Key::Down: return VK_DOWN;
    case Key::W: return 'W';
    case Key::A: return 'A';
    case Key::S: return 'S';
    case Key::D: return 'D';
    case Key::Q: return 'Q';
    case Key::E: return 'E';
    case Key::R: return 'R';
    case Key::Space: return VK_SPACE;
    case Key::Escape: return VK_ESCAPE;
    case Key::Enter: return VK_RETURN;
    case Key::Delete: return VK_DELETE;
    case Key::Num1: return '1';
    case Key::Num2: return '2';
    case Key::Num3: return '3';
    case Key::F1: return VK_F1;
    case Key::M: return 'M';
    case Key::Z: return 'Z';
    case Key::Y: return 'Y';
    case Key::LeftShift: return VK_LSHIFT;
    case Key::RightShift: return VK_RSHIFT;
    case Key::LeftControl: return VK_LCONTROL;
    case Key::RightControl: return VK_RCONTROL;
    case Key::LeftAlt: return VK_LMENU;
    case Key::RightAlt: return VK_RMENU;
    }
    return 0;
}

int Input::MouseButtonToVirtualKey(MouseButton button) {
    switch (button) {
    case MouseButton::Left: return VK_LBUTTON;
    case MouseButton::Right: return VK_RBUTTON;
    case MouseButton::Middle: return VK_MBUTTON;
    }
    return VK_LBUTTON;
}

MouseButton Input::IntToMouseButton(int button) {
    return button == 1 ? MouseButton::Right
                       : (button == 2 ? MouseButton::Middle : MouseButton::Left);
}

int Input::NormalizeVirtualKey(WPARAM wParam, LPARAM lParam) {
    const int vk = static_cast<int>(wParam);
    // Shift/Ctrl/Alt はメッセージ上は左右共通のコードで来るため、
    // スキャンコードから左右を区別できるコードへ変換する。
    if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) {
        const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
        const UINT mapped = MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX);
        if (mapped != 0) {
            return static_cast<int>(mapped);
        }
    }
    return vk;
}

void Input::UpdateGenericModifiers() {
    // 左右共通の修飾キーコード（VK_SHIFT など）は、左右いずれかの実効状態と
    // 共通コード自体の物理・注入状態のどちらかが押されていれば押下とする
    // （共通コードのまま届くメッセージの経路も落とさないため）。
    m_down[VK_SHIFT] = m_physicalDown[VK_SHIFT] || m_injectedDown[VK_SHIFT] ||
                       m_down[VK_LSHIFT] || m_down[VK_RSHIFT];
    m_down[VK_CONTROL] = m_physicalDown[VK_CONTROL] || m_injectedDown[VK_CONTROL] ||
                         m_down[VK_LCONTROL] || m_down[VK_RCONTROL];
    m_down[VK_MENU] = m_physicalDown[VK_MENU] || m_injectedDown[VK_MENU] ||
                      m_down[VK_LMENU] || m_down[VK_RMENU];
}

void Input::SetKeyState(int vk, bool down) {
    if (vk <= 0 || vk >= 256) {
        return;
    }
    if (m_physicalDown[vk] == down) {
        return;
    }
    const bool wasDown = m_down[vk];
    m_physicalDown[vk] = down;
    // 注入側で押されている間は物理側の離上でも離上にならない。
    m_down[vk] = m_physicalDown[vk] || m_injectedDown[vk];
    if (m_down[vk] && !wasDown) {
        m_pendingPressed[vk] = true;
    } else if (!m_down[vk] && wasDown) {
        m_pendingReleased[vk] = true;
    }
    UpdateGenericModifiers();
}

void Input::SetMouseButtonState(MouseButton button, bool down) {
    SetKeyState(MouseButtonToVirtualKey(button), down);
    UpdateCapture();
}

void Input::InjectKeyState(Key key, bool down) {
    const int vk = KeyToVirtualKey(key);
    if (vk <= 0 || vk >= 256 || m_injectedDown[vk] == down) {
        return;
    }
    const bool wasDown = m_down[vk];
    m_injectedDown[vk] = down;
    // 物理側で押されている間は注入側の離上でも離上にならない。
    m_down[vk] = m_physicalDown[vk] || m_injectedDown[vk];
    // BeginFrame の後から呼ばれるため、今フレーム分とステップ用の
    // 両方へ直接エッジを立てる（次フレームまで待たせない）。
    if (m_down[vk] && !wasDown) {
        m_framePressed[vk] = true;
        if (m_gameInputEnabled) {
            m_stepPressed[vk] = true;
        }
    } else if (!m_down[vk] && wasDown) {
        m_frameReleased[vk] = true;
        if (m_gameInputEnabled) {
            m_stepReleased[vk] = true;
        }
    }
    UpdateGenericModifiers();
}

void Input::InjectMouseButtonState(MouseButton button, bool down) {
    const int vk = MouseButtonToVirtualKey(button);
    if (m_injectedDown[vk] == down) {
        return;
    }
    const bool wasDown = m_down[vk];
    m_injectedDown[vk] = down;
    m_down[vk] = m_physicalDown[vk] || m_injectedDown[vk];
    if (m_down[vk] && !wasDown) {
        m_framePressed[vk] = true;
        // UI操作のクリック抑止中とゲーム入力無効中はスクリプト側へ押下を見せない。
        if (!m_mouseSuppressed && m_gameInputEnabled) {
            m_stepPressed[vk] = true;
        }
    } else if (!m_down[vk] && wasDown) {
        m_frameReleased[vk] = true;
        if (!m_mouseSuppressed && m_gameInputEnabled) {
            m_stepReleased[vk] = true;
        }
    }
    // マウスキャプチャはメインウィンドウのものなので触らない
    // （プラットフォームウィンドウ側のキャプチャはImGuiバックエンドが扱う）。
}

void Input::ReleaseInjectedState() {
    for (int vk = 1; vk < 256; ++vk) {
        if (!m_injectedDown[vk]) {
            continue;
        }
        const bool wasDown = m_down[vk];
        m_injectedDown[vk] = false;
        m_down[vk] = m_physicalDown[vk];
        if (wasDown && !m_down[vk]) {
            m_frameReleased[vk] = true;
            const bool isMouseButton =
                vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON;
            // マウス抑止中とゲーム入力無効中はステップ側へ離上を見せない
            // （注入の離上と同じ扱い）。
            if (m_gameInputEnabled && (!isMouseButton || !m_mouseSuppressed)) {
                m_stepReleased[vk] = true;
            }
        }
    }
    UpdateGenericModifiers();
    UpdateCapture();
}

void Input::InjectMouseDelta(Core::Vec2 delta) {
    m_frameMouseDelta = m_frameMouseDelta + delta;
    if (!m_mouseSuppressed && m_gameInputEnabled) {
        m_stepMouseDelta = m_stepMouseDelta + delta;
    }
}

void Input::UpdateCapture() {
    if (!m_hwnd) {
        return;
    }
    // ボタンを押している間はマウスキャプチャし、ウィンドウ外へ
    // ドラッグしても移動と離上が追跡できるようにする。
    const bool anyDown = m_down[VK_LBUTTON] || m_down[VK_RBUTTON] || m_down[VK_MBUTTON];
    if (anyDown && GetCapture() != m_hwnd) {
        SetCapture(m_hwnd);
    } else if (!anyDown && GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
}

void Input::UpdateMousePosition(LPARAM lParam) {
    // キャプチャ中はウィンドウ外の負座標も来るため short で取り出す。
    const Core::Vec2 position{static_cast<float>(static_cast<short>(LOWORD(lParam))),
                              static_cast<float>(static_cast<short>(HIWORD(lParam)))};
    if (m_hasMousePosition) {
        m_pendingMouseDelta = m_pendingMouseDelta + (position - m_lastMousePosition);
    }
    m_mousePosition = position;
    m_lastMousePosition = position;
    m_hasMousePosition = true;
}

void Input::HandleRawInput(LPARAM lParam) {
    UINT size = 0;
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size,
                        sizeof(RAWINPUTHEADER)) != 0 ||
        size == 0) {
        return;
    }
    std::vector<BYTE> buffer(size);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer.data(), &size,
                        sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
        return;
    }
    const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
    if (raw->header.dwType != RIM_TYPEMOUSE) {
        return;
    }
    // 絶対座標デバイス（リモートデスクトップなど）は移動量に使わず、
    // WM_MOUSEMOVE 側の移動量に任せる。
    if ((raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
        return;
    }
    m_pendingRawDelta.x += static_cast<float>(raw->data.mouse.lLastX);
    m_pendingRawDelta.y += static_cast<float>(raw->data.mouse.lLastY);
    m_rawSeen = true;
}

void Input::ClearAllState() {
    for (int vk = 0; vk < 256; ++vk) {
        if (m_down[vk]) {
            m_pendingReleased[vk] = true;
        }
        m_down[vk] = false;
        m_physicalDown[vk] = false;
        m_injectedDown[vk] = false;
    }
    // フォーカスを失う前に確定したステップ用エッジ・マウス移動量も捨てる。
    // 残すと、復帰後の最初のステップで古いフリックやキー押下が適用されてしまう。
    std::memset(m_stepPressed, 0, sizeof(m_stepPressed));
    std::memset(m_stepReleased, 0, sizeof(m_stepReleased));
    m_stepMouseDelta = {};
    m_pendingMouseDelta = {};
    m_pendingRawDelta = {};
    m_rawSeen = false;
    m_pendingWheel = 0.0f;
    m_mouseSuppressed = false;
    m_uiMouseConsumed = false;
    // フォーカス復帰時の位置ジャンプを防ぐため、位置の基準も捨てる。
    m_hasMousePosition = false;
    UpdateCapture();
}

void Input::ResyncHeldState() {
    // フォーカス取得時点の実際の押下状態に合わせる（エッジは作らない）。
    // 注入状態はメイン側へ戻った時点で役目を終えるため、ここで捨てる。
    for (int vk = 0; vk < 256; ++vk) {
        m_physicalDown[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
        m_injectedDown[vk] = false;
        m_down[vk] = m_physicalDown[vk];
    }
    UpdateGenericModifiers();
    if (m_hwnd) {
        POINT point{};
        if (GetCursorPos(&point) && ScreenToClient(m_hwnd, &point)) {
            m_mousePosition = {static_cast<float>(point.x), static_cast<float>(point.y)};
            m_lastMousePosition = m_mousePosition;
            m_hasMousePosition = true;
        }
    }
}

bool Input::IsKeyDown(Key key) const {
    return m_down[KeyToVirtualKey(key)];
}

bool Input::IsKeyPressed(Key key) const {
    return m_framePressed[KeyToVirtualKey(key)];
}

bool Input::IsKeyReleased(Key key) const {
    return m_frameReleased[KeyToVirtualKey(key)];
}

bool Input::IsKeyPressedStep(Key key) const {
    return m_gameInputEnabled && m_stepPressed[KeyToVirtualKey(key)];
}

bool Input::IsKeyReleasedStep(Key key) const {
    return m_gameInputEnabled && m_stepReleased[KeyToVirtualKey(key)];
}

Core::Vec2 Input::GetMousePosition() const {
    if (m_hasMousePosition) {
        return m_mousePosition;
    }
    POINT point{};
    GetCursorPos(&point);
    if (m_hwnd) {
        ScreenToClient(m_hwnd, &point);
    }
    return {static_cast<float>(point.x), static_cast<float>(point.y)};
}

Core::Vec2 Input::GetMouseDelta() const {
    return m_frameMouseDelta;
}

Core::Vec2 Input::GetMouseDeltaStep() const {
    // ゲーム入力が無効な間は移動量をゲーム側へ渡さない。
    if (!m_gameInputEnabled) {
        return {};
    }
    // 画面固定UIが消費中は移動量をゲーム側へ渡さない
    // （ボタン上でのマウス移動でカメラが回らないように）。
    // 右・中ボタンを押している間はドラッグ操作を優先して渡す。
    if (m_uiMouseConsumed && !m_down[VK_RBUTTON] && !m_down[VK_MBUTTON]) {
        return {};
    }
    return m_stepMouseDelta;
}

float Input::GetMouseWheelDelta() const {
    return m_frameWheel;
}

bool Input::IsMouseButtonDown(MouseButton button) const {
    // UI操作のクリック抑止中は、物理的に押されていても押下として見せない
    // （コマ送りボタンの押し続けがスクリプトのマウス押下にならないように）。
    if (m_mouseSuppressed) {
        return false;
    }
    // 画面固定UIの消費中は左ボタンだけを隠す。右・中ボタンはUIが扱わない
    // ため、ボタン上でもゲーム側のドラッグ操作を妨げない。
    if (m_uiMouseConsumed && button == MouseButton::Left) {
        return false;
    }
    return m_down[MouseButtonToVirtualKey(button)];
}

bool Input::IsMouseButtonPhysicallyDown(MouseButton button) const {
    return m_down[MouseButtonToVirtualKey(button)];
}

bool Input::IsMouseButtonPressed(MouseButton button) const {
    return m_framePressed[MouseButtonToVirtualKey(button)];
}

bool Input::IsMouseButtonReleased(MouseButton button) const {
    return m_frameReleased[MouseButtonToVirtualKey(button)];
}

bool Input::IsMouseButtonDown(int button) const {
    return IsMouseButtonDown(IntToMouseButton(button));
}

bool Input::IsMouseButtonPressed(int button) const {
    return IsMouseButtonPressed(IntToMouseButton(button));
}

} // namespace MuDX::Platform
