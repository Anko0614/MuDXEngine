#pragma once

#include <cstdint>
#include <functional>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// Windows.h の min/max マクロが std::max などと衝突しないようにする。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace MuDX::Platform {

class Input;

struct WindowConfig {
    std::wstring title = L"MuDXEngine";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
};

// Win32ウィンドウのラッパー。HWNDを所有し、メッセージを処理する。
class Window {
public:
    using ResizeCallback = std::function<void(std::uint32_t width, std::uint32_t height)>;
    // メッセージを横取りするフック（エディタのImGui連携用）。
    // 0以外を返したら処理済みとして、その値をウィンドウプロシージャの戻り値にする。
    using MessageHook = std::function<LRESULT(HWND, UINT, WPARAM, LPARAM)>;

    Window() = default;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool Create(const WindowConfig& config);

    // 溜まっているメッセージを処理する。ウィンドウを閉じるべきときは false を返す。
    bool ProcessMessages();

    HWND GetHandle() const { return m_hwnd; }
    std::uint32_t GetWidth() const { return m_width; }
    std::uint32_t GetHeight() const { return m_height; }
    bool IsMinimized() const { return m_minimized; }

    void SetResizeCallback(ResizeCallback callback) { m_resizeCallback = std::move(callback); }
    void SetMessageHook(MessageHook hook) { m_messageHook = std::move(hook); }
    // 入力メッセージの受け取り先。フックの処理結果にかかわらず常に渡す。
    void SetInput(Input* input) { m_input = input; }
    void SetTitle(const std::wstring& title) {
        if (m_hwnd) {
            SetWindowTextW(m_hwnd, title.c_str());
        }
    }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    // hwnd は引数で受け取る。生成直後の WM_NCCREATE 時点では m_hwnd がまだ未設定のため。
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HINSTANCE m_instance = nullptr;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    bool m_minimized = false;
    ResizeCallback m_resizeCallback;
    MessageHook m_messageHook;
    Input* m_input = nullptr;
};

} // namespace MuDX::Platform
