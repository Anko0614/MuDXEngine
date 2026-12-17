#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../Core/Log.h"

namespace MuDX::Editor {

// Consoleパネルの表示ロジック（フィルタ・重複折りたたみ・件数集計）。
// ImGui非依存で、単体テストできるよう描画から切り出している。

struct ConsoleFilter {
    bool showInfo = true;
    bool showWarning = true;
    bool showError = true;
    std::string search; // 部分一致（大文字小文字無視）。空なら全件
    bool collapseDuplicates = true;
};

struct ConsoleRow {
    const Core::LogEntry* entry = nullptr; // 代表エントリ（最初に現れたもの）
    int count = 1;                          // 折りたたみ時の重複件数
};

inline std::string ToLowerAscii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (char c : text) {
        result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return result;
}

inline bool ConsoleLevelVisible(const ConsoleFilter& filter, Core::LogLevel level) {
    switch (level) {
    case Core::LogLevel::Warning:
        return filter.showWarning;
    case Core::LogLevel::Error:
        return filter.showError;
    case Core::LogLevel::Info:
    default:
        return filter.showInfo;
    }
}

inline bool ConsoleSearchMatches(const ConsoleFilter& filter, const Core::LogEntry& entry) {
    if (filter.search.empty()) {
        return true;
    }
    const std::string needle = ToLowerAscii(filter.search);
    if (ToLowerAscii(entry.message).find(needle) != std::string::npos) {
        return true;
    }
    if (entry.HasSource() && ToLowerAscii(entry.sourcePath).find(needle) != std::string::npos) {
        return true;
    }
    return false;
}

inline bool ConsoleEntryVisible(const ConsoleFilter& filter, const Core::LogEntry& entry) {
    return ConsoleLevelVisible(filter, entry.level) && ConsoleSearchMatches(filter, entry);
}

// フィルタ適用後の表示行を作る。折りたたみ時は「レベル＋本文＋発生源」が同じ
// エントリを件数付きで1行にまとめ、初出の順序を保つ。
inline std::vector<ConsoleRow> BuildConsoleRows(const std::vector<Core::LogEntry>& entries,
                                                const ConsoleFilter& filter) {
    std::vector<ConsoleRow> rows;
    std::unordered_map<std::string, std::size_t> rowIndexByKey;
    for (const Core::LogEntry& entry : entries) {
        if (!ConsoleEntryVisible(filter, entry)) {
            continue;
        }
        if (!filter.collapseDuplicates) {
            rows.push_back(ConsoleRow{&entry, 1});
            continue;
        }
        std::string key;
        key.reserve(entry.message.size() + entry.sourcePath.size() + 16);
        key.push_back(static_cast<char>('0' + static_cast<int>(entry.level)));
        key.push_back('\n');
        key += entry.message;
        key.push_back('\n');
        key += entry.sourcePath;
        key.push_back(':');
        key += std::to_string(entry.sourceLine);
        const auto it = rowIndexByKey.find(key);
        if (it == rowIndexByKey.end()) {
            rowIndexByKey.emplace(std::move(key), rows.size());
            rows.push_back(ConsoleRow{&entry, 1});
        } else {
            rows[it->second].count++;
        }
    }
    return rows;
}

struct ConsoleLevelCounts {
    int info = 0;
    int warning = 0;
    int error = 0;
};

inline ConsoleLevelCounts CountConsoleLevels(const std::vector<Core::LogEntry>& entries) {
    ConsoleLevelCounts counts;
    for (const Core::LogEntry& entry : entries) {
        switch (entry.level) {
        case Core::LogLevel::Warning:
            counts.warning++;
            break;
        case Core::LogLevel::Error:
            counts.error++;
            break;
        case Core::LogLevel::Info:
        default:
            counts.info++;
            break;
        }
    }
    return counts;
}

// 発生源パスを表示用に短くする（ファイル名のみ）。区切りは / と \ の両方。
inline std::string ConsoleSourceFileName(const std::string& sourcePath) {
    const std::size_t slash = sourcePath.find_last_of("/\\");
    if (slash == std::string::npos) {
        return sourcePath;
    }
    return sourcePath.substr(slash + 1);
}

// 発生源の表示文字列（例: "Player.cs:12"）。行が不明ならファイル名のみ。
inline std::string ConsoleSourceLabel(const Core::LogEntry& entry) {
    if (!entry.HasSource()) {
        return {};
    }
    std::string label = ConsoleSourceFileName(entry.sourcePath);
    if (entry.sourceLine > 0) {
        label += ":" + std::to_string(entry.sourceLine);
    }
    return label;
}

// 発生源パスを開くための候補パス列。絶対パスはそのまま、相対パスは
// プロジェクトフォルダ基準とアセット基準の両方を候補にする（存在確認は呼び出し側）。
inline std::vector<std::string> ConsoleSourcePathCandidates(const std::string& sourcePath,
                                                            const std::string& projectDirectory,
                                                            const std::string& assetBaseDirectory) {
    std::vector<std::string> candidates;
    if (sourcePath.empty()) {
        return candidates;
    }
    const bool isAbsolute = sourcePath.size() >= 2 &&
                            ((sourcePath[1] == ':') || sourcePath[0] == '/' || sourcePath[0] == '\\');
    if (isAbsolute) {
        candidates.push_back(sourcePath);
        return candidates;
    }
    if (!projectDirectory.empty()) {
        candidates.push_back(projectDirectory + "/" + sourcePath);
    }
    if (!assetBaseDirectory.empty() && assetBaseDirectory != projectDirectory) {
        candidates.push_back(assetBaseDirectory + "/" + sourcePath);
    }
    candidates.push_back(sourcePath);
    return candidates;
}

} // namespace MuDX::Editor
