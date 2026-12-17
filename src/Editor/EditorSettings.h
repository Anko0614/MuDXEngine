#pragma once

#include <string>

#include "nlohmann/json.hpp"

namespace MuDX::Editor {

// エディタ全体の設定（プロジェクトではなくユーザーごとの設定）。
// %LOCALAPPDATA%\MuDXEditor\editor_settings.json に保存する。
struct EditorSettings {
    // ImGuiマルチビューポート（パネルをメインウィンドウ外へ出せる）。
    // ImGuiの初期化時に決まるため、変更は次回起動から有効になる。
    bool multiViewport = true;
};

// 設定をJSON文字列にする。
inline std::string SerializeEditorSettings(const EditorSettings& settings) {
    nlohmann::json json;
    json["multiViewport"] = settings.multiViewport;
    return json.dump(2);
}

// JSON文字列から設定を読む。壊れている場合は false を返し、
// settings は変更しない（呼び出し側は既定値のまま起動する）。
// 型の違う項目は既定値に倒し、全体は失敗させない。
inline bool ParseEditorSettings(const std::string& text, EditorSettings& settings) {
    const nlohmann::json json =
        nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (json.is_discarded() || !json.is_object()) {
        return false;
    }
    EditorSettings parsed;
    if (json.contains("multiViewport") && json["multiViewport"].is_boolean()) {
        parsed.multiViewport = json["multiViewport"].get<bool>();
    }
    settings = parsed;
    return true;
}

} // namespace MuDX::Editor
