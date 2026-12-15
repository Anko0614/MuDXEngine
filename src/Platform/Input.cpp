#include "Input.h"

#include <cstring>

namespace MuDX::Platform {

void Input::Initialize(HWND hwnd) {
    m_hwnd = hwnd;
}

void Input::Update() {
    std::memcpy(m_previous, m_current, sizeof(m_current));
    for (int vk = 0; vk < 256; ++vk) {
        m_current[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
    }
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
    case Key::Space: return VK_SPACE;
    case Key::Escape: return VK_ESCAPE;
    case Key::Enter: return VK_RETURN;
    case Key::Num1: return '1';
    case Key::Num2: return '2';
    case Key::Num3: return '3';
    case Key::F1: return VK_F1;
    case Key::M: return 'M';
    }
    return 0;
}

bool Input::IsKeyDown(Key key) const {
    return m_current[KeyToVirtualKey(key)];
}

bool Input::IsKeyPressed(Key key) const {
    const int vk = KeyToVirtualKey(key);
    return m_current[vk] && !m_previous[vk];
}

Core::Vec2 Input::GetMousePosition() const {
    POINT point{};
    GetCursorPos(&point);
    if (m_hwnd) {
        ScreenToClient(m_hwnd, &point);
    }
    return {static_cast<float>(point.x), static_cast<float>(point.y)};
}

bool Input::IsMouseButtonDown(int button) const {
    const int vk = (button == 0) ? VK_LBUTTON : (button == 1) ? VK_RBUTTON : VK_MBUTTON;
    return m_current[vk];
}

bool Input::IsMouseButtonPressed(int button) const {
    const int vk = (button == 0) ? VK_LBUTTON : (button == 1) ? VK_RBUTTON : VK_MBUTTON;
    return m_current[vk] && !m_previous[vk];
}

} // namespace MuDX::Platform
