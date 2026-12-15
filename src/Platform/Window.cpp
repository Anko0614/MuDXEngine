#include "Window.h"

#include "../Core/Log.h"
#include "Input.h"

namespace MuDX::Platform {

namespace {
constexpr const wchar_t* kWindowClassName = L"MuDXEngineWindowClass";
} // namespace

Window::~Window() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_instance) {
        UnregisterClassW(kWindowClassName, m_instance);
        m_instance = nullptr;
    }
}

bool Window::Create(const WindowConfig& config) {
    m_instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Window::WindowProc;
    wc.hInstance = m_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&wc)) {
        Core::LogLastError("RegisterClassExW");
        return false;
    }

    // クライアント領域が希望サイズになるよう、外側のサイズを調整する。
    RECT rect{0, 0, static_cast<LONG>(config.width), static_cast<LONG>(config.height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    m_hwnd = CreateWindowExW(
        0,
        kWindowClassName,
        config.title.c_str(),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top,
        nullptr, nullptr, m_instance, this);

    if (!m_hwnd) {
        Core::LogLastError("CreateWindowExW");
        return false;
    }

    m_width = config.width;
    m_height = config.height;

    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    return true;
}

bool Window::ProcessMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

LRESULT CALLBACK Window::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Window* window = nullptr;
    if (msg == WM_NCCREATE) {
        // 生成の最初のメッセージ。この時点で HWND と Window オブジェクトを結び付ける。
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        window = static_cast<Window*>(createStruct->lpCreateParams);
        window->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    } else {
        window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (window) {
        return window->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT Window::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 入力状態はフックの処理結果にかかわらず必ず更新する。
    // WM_INPUT は後段の DefWindowProcW でも処理され、システム側の後始末が行われる。
    if (m_input) {
        m_input->HandleMessage(hwnd, msg, wParam, lParam);
    }

    // エディタ連携用フックが処理済みを返したら、通常処理を省略する。
    if (m_messageHook) {
        const LRESULT handled = m_messageHook(hwnd, msg, wParam, lParam);
        if (handled != 0) {
            return handled;
        }
    }

    switch (msg) {
    case WM_SIZE: {
        m_width = static_cast<std::uint32_t>(LOWORD(lParam));
        m_height = static_cast<std::uint32_t>(HIWORD(lParam));
        m_minimized = (wParam == SIZE_MINIMIZED);
        if (!m_minimized && m_resizeCallback) {
            m_resizeCallback(m_width, m_height);
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        // m_hwnd ではなく引数の hwnd を渡す。生成途中は m_hwnd が未設定のことがあるため。
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace MuDX::Platform
