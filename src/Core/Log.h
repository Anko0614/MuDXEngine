#pragma once

#include <cstdint>
#include <cstdio>
#include <mutex>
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
// エディタのConsoleパネルで表示できるよう、直近のログも保持する。
// エントリはレベル（情報/警告/エラー）と任意の発生源（ファイル・行・列）を持つ。

enum class LogLevel {
    Info = 0,
    Warning = 1,
    Error = 2,
};

struct LogEntry {
    std::uint64_t sequence = 0; // 通し番号（上限破棄後も選択を追えるようにする）
    LogLevel level = LogLevel::Info;
    std::string message;
    std::string sourcePath; // 空なら発生源なし
    int sourceLine = 0;     // 1始まり。0なら不明
    int sourceColumn = 0;   // 1始まり。0なら不明

    bool HasSource() const { return !sourcePath.empty(); }
};

inline std::vector<LogEntry>& LogEntryStorage() {
    static std::vector<LogEntry> entries;
    return entries;
}

inline std::uint64_t& LogSequenceCounter() {
    static std::uint64_t counter = 0;
    return counter;
}

// ログ保持の上限。超えたら古いものからまとめて捨てる。
inline constexpr std::size_t kMaxLogEntries = 1000;

// 画像デコード等のワーカースレッドからもログが出るため、保持領域は
// ミューテックスで守る（読み取り側はスナップショットを使うこと）。
inline std::mutex& LogMutex() {
    static std::mutex mutex;
    return mutex;
}

inline void AppendLogEntry(LogLevel level, std::string message,
                           std::string sourcePath = {}, int sourceLine = 0,
                           int sourceColumn = 0) {
    LogEntry entry;
    entry.level = level;
    entry.message = std::move(message);
    entry.sourcePath = std::move(sourcePath);
    entry.sourceLine = sourceLine;
    entry.sourceColumn = sourceColumn;
    std::lock_guard<std::mutex> lock(LogMutex());
    entry.sequence = ++LogSequenceCounter();
    std::vector<LogEntry>& entries = LogEntryStorage();
    entries.push_back(std::move(entry));
    if (entries.size() > kMaxLogEntries) {
        entries.erase(entries.begin(),
                      entries.begin() + static_cast<std::ptrdiff_t>(entries.size() - kMaxLogEntries + 100));
    }
}

// ログ一覧のコピーを返す（表示側はこれを使い、参照の寿命に依存しない）。
inline std::vector<LogEntry> SnapshotLogEntries() {
    std::lock_guard<std::mutex> lock(LogMutex());
    return LogEntryStorage();
}

inline const std::vector<LogEntry>& GetLogEntries() {
    return LogEntryStorage();
}

inline void ClearLogEntries() {
    std::lock_guard<std::mutex> lock(LogMutex());
    LogEntryStorage().clear();
}

inline const char* LogLevelTag(LogLevel level) {
    switch (level) {
    case LogLevel::Warning:
        return "[MuDX][Warning] ";
    case LogLevel::Error:
        return "[MuDX][Error] ";
    case LogLevel::Info:
    default:
        return "[MuDX] ";
    }
}

inline void WriteLogToConsole(LogLevel level, std::string_view message) {
    const char* tag = LogLevelTag(level);
    std::FILE* out = level == LogLevel::Info ? stdout : stderr;
    std::fprintf(out, "%s%.*s\n", tag, static_cast<int>(message.size()), message.data());
    // OutputDebugStringA はNUL終端を前提とするため、string_view の中身を
    // std::string へコピーしてから渡す（終端されていないバッファでも安全）。
    std::string debugText(tag);
    debugText.append(message);
    debugText.push_back('\n');
    OutputDebugStringA(debugText.c_str());
}

inline void LogInfo(std::string_view message) {
    WriteLogToConsole(LogLevel::Info, message);
    AppendLogEntry(LogLevel::Info, std::string(message));
}

inline void LogWarning(std::string_view message) {
    WriteLogToConsole(LogLevel::Warning, message);
    AppendLogEntry(LogLevel::Warning, std::string(message));
}

inline void LogError(std::string_view message) {
    WriteLogToConsole(LogLevel::Error, message);
    AppendLogEntry(LogLevel::Error, std::string(message));
}

// 発生源付きログ。C#スクリプトのコンパイル診断や実行時例外から使う。
inline void LogWithSource(LogLevel level, std::string_view message, std::string_view sourcePath,
                          int sourceLine, int sourceColumn) {
    WriteLogToConsole(level, message);
    AppendLogEntry(level, std::string(message), std::string(sourcePath), sourceLine, sourceColumn);
}

// Win32 API が失敗した直後に呼ぶ。GetLastError のコードと説明文をログに残す。
inline void LogLastError(std::string_view context) {
    const DWORD errorCode = GetLastError();

    char* buffer = nullptr;
    const DWORD length = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, errorCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr);

    std::string message(context);
    message += " failed (error " + std::to_string(errorCode);
    if (length > 0 && buffer) {
        message += ": ";
        message += buffer;
        // FormatMessage の末尾改行を取り除く。
        while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
            message.pop_back();
        }
    }
    message += ")";

    if (buffer) {
        LocalFree(buffer);
    }

    LogError(message);
}

} // namespace MuDX::Core
