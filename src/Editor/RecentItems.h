#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

#include "imgui.h"

namespace MuDX::Editor {

// 最近使ったシーンとプロジェクトの一覧（Fileメニューの Recent Scenes /
// Recent Projects）の基盤。一覧の保持・正規化・メニュー描画を行う。
// 永続化はエディタ設定（editor_settings.json）に寄せ、ここでは
// JSONの読み書き自体は行わない（EditorSettings.h が担当する）。
//
// パスはフルパス（UTF-8）を区切り '/' に統一した形で保持する。
// 比較は区切り・ASCIIの大文字小文字・'.'/'..' 要素の違いを吸収する
// （Windowsの実挙動と、既存のプレハブパス比較の意味論に合わせる）。
// 非ASCIIの大小対応は扱わない（既存のパス比較と同じ割り切り）。

// 一覧1件分（開いたファイルのパスと表示名、開いた時刻）。
struct RecentItem {
    std::string path;                    // フルパス（UTF-8、'/'区切り）
    std::string name;                    // 表示名（プロジェクト名など。空でもよい）
    std::int64_t openedAtUnixSeconds = 0; // 開いた時刻（Unix秒。0は不明）
};

// 最近使った一覧（先頭が最新）。
struct RecentItems {
    std::vector<RecentItem> scenes;
    std::vector<RecentItem> projects;
};

// 一覧の上限件数（超えた分は古いものから落とす）。
constexpr std::size_t kMaxRecentScenes = 10;
constexpr std::size_t kMaxRecentProjects = 10;

// 現在時刻（Unix秒）。
inline std::int64_t RecentNowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

namespace recent_detail {

// ASCIIの大文字を小文字にする（比較用）。
inline std::string RecentToLowerAscii(const std::string& text) {
    std::string lowered = text;
    for (char& c : lowered) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return lowered;
}

// '/' 区切りで要素へ分ける（空要素は残す。呼び出し側で扱う）。
inline std::vector<std::string> RecentSplitPath(const std::string& path) {
    std::vector<std::string> parts;
    std::string current;
    for (char c : path) {
        if (c == '/') {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    return parts;
}

} // namespace recent_detail

// 保持用の正規化。区切りを '/' に統一し、重複した区切りと '.' 要素を
// 除き、'..' 要素を字句的に畳む。ドライブ指定（C:）とUNC（//server/share）
// の先頭は畳み込みで消さない。相対パスの先頭に残る '..' は保持する。
// 正規化できない（空になる）場合は空文字列を返す。
inline std::string NormalizeRecentPathForStorage(const std::string& path) {
    if (path.empty()) {
        return {};
    }
    std::string converted = path;
    for (char& c : converted) {
        if (c == '\\') {
            c = '/';
        }
    }
    // 拡張パス接頭辞（//?/C:/...）は通常のドライブ表記へ寄せる
    // （同じファイルが別項目として重複しないようにする）。
    if (converted.size() > 4 && converted.compare(0, 4, "//?/") == 0 &&
        ((converted[4] >= 'A' && converted[4] <= 'Z') ||
         (converted[4] >= 'a' && converted[4] <= 'z')) &&
        converted.size() > 5 && converted[5] == ':') {
        converted = converted.substr(4);
    } else if (converted.size() > 8 && converted.compare(0, 8, "//?/UNC/") == 0) {
        converted = "//" + converted.substr(8);
    }
    // UNC（//server/share）は先頭の2つの区切りを保つ。区切りが3つ以上
    // 重なった表記（///server/share）もUNCとして扱う。
    std::size_t leadingSlashes = 0;
    while (leadingSlashes < converted.size() && converted[leadingSlashes] == '/') {
        ++leadingSlashes;
    }
    const bool unc = leadingSlashes >= 2 && leadingSlashes < converted.size();
    const bool absolute = converted[0] == '/';

    std::vector<std::string> rawParts = recent_detail::RecentSplitPath(converted);
    std::string drive;
    std::size_t startIndex = 0;
    if (!rawParts.empty() && rawParts[0].size() >= 2 && rawParts[0][1] == ':' &&
        ((rawParts[0][0] >= 'A' && rawParts[0][0] <= 'Z') ||
         (rawParts[0][0] >= 'a' && rawParts[0][0] <= 'z'))) {
        drive = rawParts[0].substr(0, 2);
        const std::string rest = rawParts[0].substr(2);
        startIndex = 1;
        if (!rest.empty()) {
            rawParts.insert(rawParts.begin() + 1, rest);
        }
    }
    const bool rooted = absolute || !drive.empty();
    // UNCではサーバー名と共有名を '..' で消さない。
    const std::size_t protectedParts = unc ? 2 : 0;

    std::vector<std::string> parts;
    for (std::size_t i = startIndex; i < rawParts.size(); ++i) {
        const std::string& part = rawParts[i];
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (parts.size() > protectedParts && parts.back() != "..") {
                parts.pop_back();
            } else if (!rooted && !unc) {
                parts.push_back(part);
            }
            continue;
        }
        parts.push_back(part);
    }

    std::string result;
    if (unc) {
        result = "//";
    } else if (!drive.empty()) {
        result = drive + "/";
    } else if (absolute) {
        result = "/";
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result += parts[i];
    }
    if (parts.empty()) {
        // ルートそのもの（"/" や "C:/"）は保持し、相対の空は無効とする。
        return rooted || unc ? result : std::string{};
    }
    return result;
}

// 比較用の正規化（保持用正規化＋ASCII小文字化）。
inline std::string NormalizeRecentPathForCompare(const std::string& path) {
    return recent_detail::RecentToLowerAscii(NormalizeRecentPathForStorage(path));
}

// 2つのパスが同じファイルを指すか（表記違いを吸収して比較する）。
inline bool IsSameRecentPath(const std::string& a, const std::string& b) {
    const std::string normalizedA = NormalizeRecentPathForCompare(a);
    const std::string normalizedB = NormalizeRecentPathForCompare(b);
    return !normalizedA.empty() && normalizedA == normalizedB;
}

// パスの要素一覧（保持用正規化したうえで '/' で分ける）。
// ドライブ指定は先頭要素に含めない（表示名の取り出し用）。
inline std::vector<std::string> RecentPathParts(const std::string& path) {
    const std::string normalized = NormalizeRecentPathForStorage(path);
    std::vector<std::string> parts;
    for (const std::string& part : recent_detail::RecentSplitPath(normalized)) {
        if (!part.empty() &&
            !(part.size() == 2 && part[1] == ':' &&
              ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= 'a' && part[0] <= 'z')))) {
            parts.push_back(part);
        }
    }
    return parts;
}

// パスのファイル名（末尾の要素）。取れなければ空。
inline std::string RecentPathFileName(const std::string& path) {
    const std::vector<std::string> parts = RecentPathParts(path);
    return parts.empty() ? std::string{} : parts.back();
}

// パスの親フォルダ名（末尾から2番目の要素）。取れなければ空。
inline std::string RecentPathParentName(const std::string& path) {
    const std::vector<std::string> parts = RecentPathParts(path);
    return parts.size() >= 2 ? parts[parts.size() - 2] : std::string{};
}

// パスの祖父フォルダ名（末尾から3番目の要素）。取れなければ空。
inline std::string RecentPathGrandparentName(const std::string& path) {
    const std::vector<std::string> parts = RecentPathParts(path);
    return parts.size() >= 3 ? parts[parts.size() - 3] : std::string{};
}

// メニュー表示名を作る。シーンはファイル名、プロジェクトはプロジェクト名
// （無ければプロジェクトフォルダ名）を使う。同名が複数ある場合は
// 親（プロジェクトは祖父）フォルダ名を添えて区別する。
inline std::string RecentItemLabel(const RecentItem& item,
                                   const std::vector<RecentItem>& items, bool projectMode) {
    std::string base;
    if (projectMode) {
        base = !item.name.empty() ? item.name : RecentPathParentName(item.path);
        if (base.empty()) {
            base = RecentPathFileName(item.path);
        }
    } else {
        base = RecentPathFileName(item.path);
    }
    if (base.empty()) {
        base = item.path;
    }
    const std::string loweredBase = recent_detail::RecentToLowerAscii(base);
    int duplicateCount = 0;
    for (const RecentItem& other : items) {
        std::string otherBase;
        if (projectMode) {
            otherBase = !other.name.empty() ? other.name : RecentPathParentName(other.path);
            if (otherBase.empty()) {
                otherBase = RecentPathFileName(other.path);
            }
        } else {
            otherBase = RecentPathFileName(other.path);
        }
        if (recent_detail::RecentToLowerAscii(otherBase) == loweredBase) {
            ++duplicateCount;
        }
    }
    if (duplicateCount > 1) {
        const std::string qualifier = projectMode ? RecentPathGrandparentName(item.path)
                                                  : RecentPathParentName(item.path);
        if (!qualifier.empty()) {
            base += " (" + qualifier + ")";
        }
    }
    return base;
}

// 開いた時刻の表示文字列（ローカル時刻）。不明（0以下）なら空。
inline std::string FormatRecentOpenedAt(std::int64_t unixSeconds) {
    if (unixSeconds <= 0) {
        return {};
    }
    const std::time_t timeValue = static_cast<std::time_t>(unixSeconds);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &timeValue) != 0) {
        return {};
    }
#else
    if (localtime_r(&timeValue, &local) == nullptr) {
        return {};
    }
#endif
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d", local.tm_year + 1900,
                  local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
    return buffer;
}

// 一覧へ記録する。同じパスがあれば先頭へ移動し、上限を超えた分は
// 古いものから落とす。記録できた場合に true を返す。
inline bool AddRecentItem(std::vector<RecentItem>& items, const std::string& path,
                          const std::string& name, std::int64_t openedAtUnixSeconds,
                          std::size_t maxCount) {
    if (maxCount == 0) {
        return false;
    }
    const std::string stored = NormalizeRecentPathForStorage(path);
    if (stored.empty() || stored == "/" ||
        (stored.size() == 3 && stored[1] == ':' && stored[2] == '/')) {
        return false; // ファイルを指していないパスは記録しない
    }
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&stored](const RecentItem& item) {
                                   return IsSameRecentPath(item.path, stored);
                               }),
                items.end());
    items.insert(items.begin(), RecentItem{stored, name, openedAtUnixSeconds});
    if (items.size() > maxCount) {
        items.resize(maxCount);
    }
    return true;
}

// 一覧から指定パスを取り除く。取り除いた場合に true を返す。
inline bool RemoveRecentItem(std::vector<RecentItem>& items, const std::string& path) {
    const std::size_t before = items.size();
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&path](const RecentItem& item) {
                                   return IsSameRecentPath(item.path, path);
                               }),
                items.end());
    return items.size() != before;
}

// 一覧の中の位置（見つからなければ -1）。
inline int FindRecentItemIndex(const std::vector<RecentItem>& items, const std::string& path) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (IsSameRecentPath(items[i].path, path)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// 存在しないファイルの項目があるか（exists はパスの存在判定）。
inline bool HasMissingRecentItems(
    const std::vector<RecentItem>& items,
    const std::function<bool(const std::string&)>& exists) {
    for (const RecentItem& item : items) {
        if (!exists(item.path)) {
            return true;
        }
    }
    return false;
}

// 存在しないファイルの項目を取り除き、取り除いた件数を返す。
inline std::size_t RemoveMissingRecentItems(
    std::vector<RecentItem>& items, const std::function<bool(const std::string&)>& exists) {
    const std::size_t before = items.size();
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&exists](const RecentItem& item) {
                                   return !exists(item.path);
                               }),
                items.end());
    return before - items.size();
}

// 読み込み直後の一覧を整える（パス正規化・空の除去・重複の除去・上限）。
// 重複は先に現れたもの（新しい側）を残す。
inline void SanitizeRecentItems(std::vector<RecentItem>& items, std::size_t maxCount) {
    if (maxCount == 0) {
        items.clear();
        return;
    }
    std::vector<RecentItem> cleaned;
    for (const RecentItem& item : items) {
        const std::string stored = NormalizeRecentPathForStorage(item.path);
        if (stored.empty() || stored == "/" ||
            (stored.size() == 3 && stored[1] == ':' && stored[2] == '/')) {
            continue;
        }
        if (FindRecentItemIndex(cleaned, stored) >= 0) {
            continue;
        }
        RecentItem copy = item;
        copy.path = stored;
        if (copy.openedAtUnixSeconds < 0) {
            copy.openedAtUnixSeconds = 0;
        }
        cleaned.push_back(copy);
        if (cleaned.size() >= maxCount) {
            break;
        }
    }
    items = cleaned;
}

// メニュー操作の結果（呼び出し側が開く・除去・クリアを実行する）。
struct RecentMenuRequest {
    enum class Kind {
        None,
        Open,          // index の項目を開く
        RemoveMissing, // 存在しない項目を取り除く
        Clear,         // 一覧を空にする
    };
    Kind kind = Kind::None;
    std::size_t index = 0;
};

// テスト用にメニュー項目の矩形を返す（本番では nullptr）。
struct RecentMenuLayout {
    struct ItemRect {
        float minX = 0.0f;
        float minY = 0.0f;
        float maxX = 0.0f;
        float maxY = 0.0f;
        int index = -1;
    };
    ItemRect submenuHeader;
    std::vector<ItemRect> items;
    ItemRect removeMissing;
    ItemRect clear;
};

namespace recent_detail {

inline void RecordRecentItemRect(RecentMenuLayout* layout, RecentMenuLayout::ItemRect& slot,
                                 int index) {
    if (!layout) {
        return;
    }
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    slot = RecentMenuLayout::ItemRect{min.x, min.y, max.x, max.y, index};
}

} // namespace recent_detail

// 「最近使った一覧」のサブメニューを描く（Fileメニューの中で呼ぶ）。
// currentPath は現在開いているファイルのパス（UTF-8。空なら無し）で、
// 一致する項目は無効化する。exists はパスの存在判定で、存在しない
// 項目は無効化して「(not found)」を添える。
inline RecentMenuRequest DrawRecentItemsMenu(
    const char* label, const std::vector<RecentItem>& items, bool projectMode,
    const std::string& currentPath, const std::function<bool(const std::string&)>& exists,
    RecentMenuLayout* layout = nullptr) {
    RecentMenuRequest request;
    if (layout) {
        layout->items.clear();
    }
    const bool menuOpen = ImGui::BeginMenu(label);
    if (layout) {
        recent_detail::RecordRecentItemRect(layout, layout->submenuHeader, -1);
    }
    if (!menuOpen) {
        return request;
    }

    if (items.empty()) {
        ImGui::MenuItem(projectMode ? "(No recent projects)" : "(No recent scenes)", nullptr,
                        false, false);
    } else {
        for (std::size_t i = 0; i < items.size(); ++i) {
            const RecentItem& item = items[i];
            const bool found = exists(item.path);
            const bool isCurrent = !currentPath.empty() && IsSameRecentPath(item.path, currentPath);
            std::string itemLabel = RecentItemLabel(item, items, projectMode);
            if (!found) {
                itemLabel += " (not found)";
            }
            // 同名でもIDが衝突しないよう添字を隠しIDに付ける。
            itemLabel += "##recent";
            itemLabel += std::to_string(i);
            const bool clicked = ImGui::MenuItem(itemLabel.c_str(), nullptr, isCurrent,
                                                 found && !isCurrent);
            if (layout) {
                RecentMenuLayout::ItemRect rect;
                recent_detail::RecordRecentItemRect(layout, rect, static_cast<int>(i));
                layout->items.push_back(rect);
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (!found) {
                    ImGui::SetTooltip("File not found:\n%s", item.path.c_str());
                } else if (isCurrent) {
                    ImGui::SetTooltip("%s\nCurrently open", item.path.c_str());
                } else {
                    const std::string openedAt = FormatRecentOpenedAt(item.openedAtUnixSeconds);
                    if (openedAt.empty()) {
                        ImGui::SetTooltip("%s", item.path.c_str());
                    } else {
                        ImGui::SetTooltip("%s\nLast opened: %s", item.path.c_str(),
                                          openedAt.c_str());
                    }
                }
            }
            if (clicked) {
                request.kind = RecentMenuRequest::Kind::Open;
                request.index = i;
            }
        }
    }

    ImGui::Separator();
    const bool anyMissing = HasMissingRecentItems(items, exists);
    if (ImGui::MenuItem("Remove Missing Items", nullptr, false, anyMissing)) {
        request.kind = RecentMenuRequest::Kind::RemoveMissing;
    }
    if (layout) {
        recent_detail::RecordRecentItemRect(layout, layout->removeMissing, -1);
    }
    if (ImGui::MenuItem(projectMode ? "Clear Recent Projects" : "Clear Recent Scenes", nullptr,
                        false, !items.empty())) {
        request.kind = RecentMenuRequest::Kind::Clear;
    }
    if (layout) {
        recent_detail::RecordRecentItemRect(layout, layout->clear, -1);
    }

    ImGui::EndMenu();
    return request;
}

} // namespace MuDX::Editor
