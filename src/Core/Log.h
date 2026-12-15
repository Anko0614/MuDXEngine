#pragma once

#include <cstdio>
#include <string_view>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace MuDX::Core {

// Minimal logger: writes to the console and the debugger output.
// The console subsystem is kept for now so logs stay visible during development.
inline void LogInfo(std::string_view message) {
    std::printf("[MuDX] %.*s\n", static_cast<int>(message.size()), message.data());
    OutputDebugStringA("[MuDX] ");
    OutputDebugStringA(message.data());
    OutputDebugStringA("\n");
}

inline void LogError(std::string_view message) {
    std::fprintf(stderr, "[MuDX][Error] %.*s\n", static_cast<int>(message.size()), message.data());
    OutputDebugStringA("[MuDX][Error] ");
    OutputDebugStringA(message.data());
    OutputDebugStringA("\n");
}

} // namespace MuDX::Core
