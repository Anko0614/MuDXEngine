#pragma once

#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace MuDX::Core {

// 最小限のロガー。コンソールとデバッガ出力の両方に書く。
// 開発中はログが見えるよう、コンソールサブシステムを当面残している。
// ログ本文はコンソールの文字コードで文字化けしないよう英語のままにしている。
// エディタのConsoleパネルで表示できるよう、直近のログ行も保持する。

inline std::vector<std::string>& LogLineStorage() {
    static std::vector<std::string> lines;
    return lines;
}

inline void AppendLogLine(std::string line) {
    std::vector<std::string>& lines = LogLineStorage();
    lines.push_back(std::move(line));
    if (lines.size() > 500) {
        lines.erase(lines.begin(), lines.begin() + 100);
    }
}

inline const std::vector<std::string>& GetLogLines() {
    return LogLineStorage();
}

inline void LogInfo(std::string_view message) {
    std::printf("[MuDX] %.*s\n", static_cast<int>(message.size()), message.data());
    OutputDebugStringA("[MuDX] ");
    OutputDebugStringA(message.data());
    OutputDebugStringA("\n");
    AppendLogLine(std::string(message));
}

inline void LogError(std::string_view message) {
    std::fprintf(stderr, "[MuDX][Error] %.*s\n", static_cast<int>(message.size()), message.data());
    OutputDebugStringA("[MuDX][Error] ");
    OutputDebugStringA(message.data());
    OutputDebugStringA("\n");
    AppendLogLine("[Error] " + std::string(message));
}

// Win32 API が失敗した直後に呼ぶ。GetLastError のコードと説明文をログに残す。
inline void LogLastError(std::string_view context) {
    const DWORD errorCode = GetLastError();

    char* buffer = nullptr;
    const DWORD length = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, errorCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr);

    std::fprintf(stderr, "[MuDX][Error] %.*s failed (error %lu",
                 static_cast<int>(context.size()), context.data(),
                 static_cast<unsigned long>(errorCode));
    if (length > 0 && buffer) {
        std::fprintf(stderr, ": %s", buffer);
    }
    std::fprintf(stderr, ")\n");

    if (buffer) {
        LocalFree(buffer);
    }
}

} // namespace MuDX::Core
