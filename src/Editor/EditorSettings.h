#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

#include "RecentItems.h"

namespace MuDX::Editor {

// エディタ全体の設定（プロジェクトではなくユーザーごとの設定）。
// %LOCALAPPDATA%\MuDXEditor\editor_settings.json に保存する。
struct EditorSettings {
    // ImGuiマルチビューポート（パネルをメインウィンドウ外へ出せる）。
    // ImGuiの初期化時に決まるため、変更は次回起動から有効になる。
    bool multiViewport = true;
    // 最近使ったシーンとプロジェクト（先頭が最新）。
    RecentItems recentItems;
};

namespace editor_settings_detail {

// 最近使った一覧をJSON配列にする。
inline nlohmann::json SerializeRecentItemArray(const std::vector<RecentItem>& items) {
    nlohmann::json array = nlohmann::json::array();
    for (const RecentItem& item : items) {
        nlohmann::json entry;
        entry["path"] = item.path;
        entry["name"] = item.name;
        entry["openedAt"] = item.openedAtUnixSeconds;
        array.push_back(entry);
    }
    return array;
}

// JSON配列から最近使った一覧を読む。型の違う項目は読み飛ばし、
// 全体は失敗させない。パスだけの文字列項目（古い形式）も受け付ける。
// 壊れた設定で巨大な配列が来ても走査が際限なくならないよう、
// 取り込む項目数に上限を設ける（正規化で上限件数まで絞られる）。
inline void ParseRecentItemArray(const nlohmann::json& value, std::vector<RecentItem>& outItems,
                                 std::size_t maxCount) {
    outItems.clear();
    if (!value.is_array()) {
        return;
    }
    constexpr std::size_t kMaxScannedEntries = 1024;
    std::size_t scanned = 0;
    for (const nlohmann::json& entry : value) {
        if (++scanned > kMaxScannedEntries) {
            break;
        }
        RecentItem item;
        if (entry.is_string()) {
            item.path = entry.get<std::string>();
        } else if (entry.is_object()) {
            if (!entry.contains("path") || !entry["path"].is_string()) {
                continue;
            }
            item.path = entry["path"].get<std::string>();
            if (entry.contains("name") && entry["name"].is_string()) {
                item.name = entry["name"].get<std::string>();
            }
            if (entry.contains("openedAt")) {
                const nlohmann::json& openedAt = entry["openedAt"];
                if (openedAt.is_number_integer()) {
                    item.openedAtUnixSeconds = openedAt.get<std::int64_t>();
                } else if (openedAt.is_number_unsigned()) {
                    const std::uint64_t raw = openedAt.get<std::uint64_t>();
                    item.openedAtUnixSeconds =
                        raw <= static_cast<std::uint64_t>(INT64_MAX)
                            ? static_cast<std::int64_t>(raw)
                            : 0;
                }
            }
        } else {
            continue;
        }
        outItems.push_back(item);
    }
    SanitizeRecentItems(outItems, maxCount);
}

} // namespace editor_settings_detail

// 設定をJSON文字列にする。
inline std::string SerializeEditorSettings(const EditorSettings& settings) {
    nlohmann::json json;
    json["multiViewport"] = settings.multiViewport;
    json["recentScenes"] =
        editor_settings_detail::SerializeRecentItemArray(settings.recentItems.scenes);
    json["recentProjects"] =
        editor_settings_detail::SerializeRecentItemArray(settings.recentItems.projects);
    return json.dump(2);
}

// JSON文字列から設定を読む。壊れている場合は false を返し、
// settings は変更しない（呼び出し側は既定値のまま起動する）。
// 型の違う項目は既定値に倒し、全体は失敗させない。
inline bool ParseEditorSettings(const std::string& text, EditorSettings& settings) {
    // 深すぎるネストはパーサの再帰で落ちる恐れがあるため、シーン読み込みと
    // 同じ上限（256）で事前に弾く。設定ファイルの正規の深さは数段しかない。
    {
        bool inString = false;
        bool escaped = false;
        int depth = 0;
        for (char c : text) {
            if (inString) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    inString = false;
                }
                continue;
            }
            if (c == '"') {
                inString = true;
            } else if (c == '{' || c == '[') {
                if (++depth > 256) {
                    return false;
                }
            } else if (c == '}' || c == ']') {
                --depth;
            }
        }
    }
    const nlohmann::json json =
        nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (json.is_discarded() || !json.is_object()) {
        return false;
    }
    EditorSettings parsed;
    if (json.contains("multiViewport") && json["multiViewport"].is_boolean()) {
        parsed.multiViewport = json["multiViewport"].get<bool>();
    }
    if (json.contains("recentScenes")) {
        editor_settings_detail::ParseRecentItemArray(json["recentScenes"],
                                                     parsed.recentItems.scenes, kMaxRecentScenes);
    }
    if (json.contains("recentProjects")) {
        editor_settings_detail::ParseRecentItemArray(json["recentProjects"],
                                                     parsed.recentItems.projects,
                                                     kMaxRecentProjects);
    }
    settings = parsed;
    return true;
}

} // namespace MuDX::Editor
