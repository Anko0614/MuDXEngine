#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include "EditorTooltips.h"
#include "imgui.h"
#include "nlohmann/json.hpp"

namespace MuDX::Editor {

// ショートカット基盤。
//
// エディタのキー操作はコマンド定義表（ShortcutCommands）で一元管理し、
// 割り当て（キー＋Ctrl/Shift/Alt）はユーザー設定ファイルで差し替えられる。
// 判定は「押されたキー組み合わせに対して、文脈で絞ったうえで表の順に
// 最初に一致したコマンドが勝つ」という規則で行う（競合時の優先規則）。
// 修飾キーは完全一致で判定する（例: Ctrl+S は Shift 併用では発火しない。
// Ctrl+Shift+Z は Redo (alternate) として別コマンドに割り当てている）。
//
// 「押している間」系の操作（Ctrl押下中のギズモスナップ、右ボタン+WASDの
// カメラ飛行、Ctrl/Shift+クリックの複数選択）はコマンド化せず従来どおり
// 直接判定する。一覧ウィンドウの注記にその旨を書いている。

// コマンドが有効な文脈。
enum class ShortcutContext {
    EditOnly, // 編集中のみ（Play中は無効）
    PlayOnly, // Play中のみ
    Always,   // 常時
};

// 現在のエディタのモード（判定時に渡す）。
enum class ShortcutMode {
    Edit,
    Play,
};

// キー割り当て1件。key が ImGuiKey_None なら未割り当て。
struct ShortcutBinding {
    ImGuiKey key = ImGuiKey_None;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool IsAssigned() const { return key != ImGuiKey_None; }
    bool operator==(const ShortcutBinding& other) const {
        return key == other.key && ctrl == other.ctrl && shift == other.shift &&
               alt == other.alt;
    }
    bool operator!=(const ShortcutBinding& other) const { return !(*this == other); }
};

// コマンド定義1件（表の順序が競合時の優先順位になる）。
struct ShortcutCommand {
    const char* id;   // 設定ファイルに書く識別子
    const char* name; // 一覧・メニュー用の表示名
    ShortcutBinding defaultBinding;
    ShortcutContext context;
};

// コマンド定義表。既存ショートカットはすべてここに載せる。
inline const std::vector<ShortcutCommand>& ShortcutCommands() {
    static const std::vector<ShortcutCommand> commands = {
        {"save_scene", "Save Scene", {ImGuiKey_S, true, false, false},
         ShortcutContext::EditOnly},
        {"undo", "Undo", {ImGuiKey_Z, true, false, false}, ShortcutContext::EditOnly},
        {"redo", "Redo", {ImGuiKey_Y, true, false, false}, ShortcutContext::EditOnly},
        {"redo_alt", "Redo (alternate)", {ImGuiKey_Z, true, true, false},
         ShortcutContext::EditOnly},
        {"duplicate", "Duplicate", {ImGuiKey_D, true, false, false},
         ShortcutContext::EditOnly},
        {"delete_selection", "Delete", {ImGuiKey_Delete, false, false, false},
         ShortcutContext::EditOnly},
        {"frame_selected", "Frame Selected", {ImGuiKey_F, false, false, false},
         ShortcutContext::EditOnly},
        {"gizmo_move", "Gizmo: Move", {ImGuiKey_W, false, false, false},
         ShortcutContext::EditOnly},
        {"gizmo_rotate", "Gizmo: Rotate", {ImGuiKey_E, false, false, false},
         ShortcutContext::EditOnly},
        {"gizmo_scale", "Gizmo: Scale", {ImGuiKey_R, false, false, false},
         ShortcutContext::EditOnly},
        // カメラブックマークのスロット（既定: Ctrl+数字で保存、数字で呼び出し）。
        {"bookmark_save_1", "Camera Bookmark: Save Slot 1", {ImGuiKey_1, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_2", "Camera Bookmark: Save Slot 2", {ImGuiKey_2, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_3", "Camera Bookmark: Save Slot 3", {ImGuiKey_3, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_4", "Camera Bookmark: Save Slot 4", {ImGuiKey_4, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_5", "Camera Bookmark: Save Slot 5", {ImGuiKey_5, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_6", "Camera Bookmark: Save Slot 6", {ImGuiKey_6, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_7", "Camera Bookmark: Save Slot 7", {ImGuiKey_7, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_8", "Camera Bookmark: Save Slot 8", {ImGuiKey_8, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_save_9", "Camera Bookmark: Save Slot 9", {ImGuiKey_9, true, false, false},
         ShortcutContext::EditOnly},
        {"bookmark_recall_1", "Camera Bookmark: Recall Slot 1",
         {ImGuiKey_1, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_2", "Camera Bookmark: Recall Slot 2",
         {ImGuiKey_2, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_3", "Camera Bookmark: Recall Slot 3",
         {ImGuiKey_3, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_4", "Camera Bookmark: Recall Slot 4",
         {ImGuiKey_4, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_5", "Camera Bookmark: Recall Slot 5",
         {ImGuiKey_5, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_6", "Camera Bookmark: Recall Slot 6",
         {ImGuiKey_6, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_7", "Camera Bookmark: Recall Slot 7",
         {ImGuiKey_7, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_8", "Camera Bookmark: Recall Slot 8",
         {ImGuiKey_8, false, false, false}, ShortcutContext::EditOnly},
        {"bookmark_recall_9", "Camera Bookmark: Recall Slot 9",
         {ImGuiKey_9, false, false, false}, ShortcutContext::EditOnly},
        // 軸方向ビュー（既定はテンキー。Ctrl併用で反対方向）。
        {"view_front", "View: Front", {ImGuiKey_Keypad1, false, false, false},
         ShortcutContext::EditOnly},
        {"view_back", "View: Back", {ImGuiKey_Keypad1, true, false, false},
         ShortcutContext::EditOnly},
        {"view_right", "View: Right", {ImGuiKey_Keypad3, false, false, false},
         ShortcutContext::EditOnly},
        {"view_left", "View: Left", {ImGuiKey_Keypad3, true, false, false},
         ShortcutContext::EditOnly},
        {"view_top", "View: Top", {ImGuiKey_Keypad7, false, false, false},
         ShortcutContext::EditOnly},
        {"view_bottom", "View: Bottom", {ImGuiKey_Keypad7, true, false, false},
         ShortcutContext::EditOnly},
        {"view_toggle_projection", "View: Toggle Perspective/Orthographic",
         {ImGuiKey_Keypad5, false, false, false}, ShortcutContext::EditOnly},
        {"play_toggle", "Play / Stop", {ImGuiKey_P, true, false, false},
         ShortcutContext::Always},
        {"toggle_pause", "Pause / Resume", {ImGuiKey_P, true, true, false},
         ShortcutContext::PlayOnly},
        {"step_frame", "Step One Frame", {ImGuiKey_P, true, false, true},
         ShortcutContext::PlayOnly},
    };
    return commands;
}

// 修飾キー単体か（割り当て対象のキーとしては扱わない）。
inline bool IsModifierKey(ImGuiKey key) {
    return key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_RightSuper;
}

// ショートカットに割り当てられるキーか
// （名前付きキーのうち、修飾キー・ゲームパッド・マウスを除く）。
inline bool IsBindableKey(ImGuiKey key) {
    return key >= ImGuiKey_NamedKey_BEGIN && key < ImGuiKey_GamepadStart &&
           !IsModifierKey(key);
}

// 文脈が現在のモードで有効か。
inline bool ShortcutContextMatches(ShortcutContext context, ShortcutMode mode) {
    switch (context) {
    case ShortcutContext::EditOnly:
        return mode == ShortcutMode::Edit;
    case ShortcutContext::PlayOnly:
        return mode == ShortcutMode::Play;
    case ShortcutContext::Always:
        return true;
    }
    return false;
}

// 2つの文脈が同時に有効になり得るか（競合判定用）。
inline bool ShortcutContextsOverlap(ShortcutContext a, ShortcutContext b) {
    if (a == ShortcutContext::Always || b == ShortcutContext::Always) {
        return true;
    }
    return a == b;
}

// キー名から ImGuiKey を引く（設定ファイルの読み込み用）。
// ImGui::GetKeyName は保存用途を想定していない旨の注記があるため、
// 名前が将来変わったキーは解決できず既定値に戻る（全体は壊れない）。
inline ImGuiKey FindKeyByName(const std::string& name) {
    if (name.empty()) {
        return ImGuiKey_None;
    }
    for (int value = ImGuiKey_NamedKey_BEGIN; value < ImGuiKey_NamedKey_END; ++value) {
        const ImGuiKey key = static_cast<ImGuiKey>(value);
        if (!IsBindableKey(key)) {
            continue;
        }
        const char* keyName = ImGui::GetKeyName(key);
        if (keyName && name == keyName) {
            return key;
        }
    }
    return ImGuiKey_None;
}

// 割り当ての保持・判定・競合検出・設定JSON変換を担う。
class ShortcutManager {
public:
    ShortcutManager() { ResetAll(); }

    // コマンドIDから定義を引く（無ければ nullptr）。
    const ShortcutCommand* FindCommand(const char* id) const {
        for (const ShortcutCommand& command : ShortcutCommands()) {
            if (std::strcmp(command.id, id) == 0) {
                return &command;
            }
        }
        return nullptr;
    }

    // 現在の割り当て（未知のIDは未割り当てを返す）。
    const ShortcutBinding& GetBinding(const char* id) const {
        static const ShortcutBinding kUnassigned{};
        const int index = IndexOf(id);
        return index >= 0 ? m_bindings[static_cast<std::size_t>(index)] : kUnassigned;
    }

    void SetBinding(const char* id, const ShortcutBinding& binding) {
        const int index = IndexOf(id);
        if (index >= 0) {
            m_bindings[static_cast<std::size_t>(index)] = binding;
        }
    }

    void ResetBinding(const char* id) {
        const int index = IndexOf(id);
        if (index >= 0) {
            m_bindings[static_cast<std::size_t>(index)] =
                ShortcutCommands()[static_cast<std::size_t>(index)].defaultBinding;
        }
    }

    void ResetAll() {
        m_bindings.clear();
        for (const ShortcutCommand& command : ShortcutCommands()) {
            m_bindings.push_back(command.defaultBinding);
        }
    }

    bool IsDefault(const char* id) const {
        const ShortcutCommand* command = FindCommand(id);
        return command && GetBinding(id) == command->defaultBinding;
    }

    // 押されたキー組み合わせに対する勝者コマンドを返す。
    // 文脈で絞り、表の順に最初に一致したものが勝つ（競合時の優先規則）。
    // 修飾キーは完全一致で判定する。一致が無ければ nullptr。
    const ShortcutCommand* ResolveWinner(ImGuiKey key, bool ctrl, bool shift, bool alt,
                                         ShortcutMode mode) const {
        if (key == ImGuiKey_None) {
            return nullptr;
        }
        const std::vector<ShortcutCommand>& commands = ShortcutCommands();
        for (std::size_t i = 0; i < commands.size(); ++i) {
            const ShortcutBinding& binding = m_bindings[i];
            if (!binding.IsAssigned() || binding.key != key || binding.ctrl != ctrl ||
                binding.shift != shift || binding.alt != alt) {
                continue;
            }
            if (!ShortcutContextMatches(commands[i].context, mode)) {
                continue;
            }
            return &commands[i];
        }
        return nullptr;
    }

    // 競合1件（文脈が重なり、同じ割り当てを持つコマンド対）。
    struct Conflict {
        const ShortcutCommand* first = nullptr;
        const ShortcutCommand* second = nullptr;
    };

    std::vector<Conflict> FindConflicts() const {
        std::vector<Conflict> conflicts;
        const std::vector<ShortcutCommand>& commands = ShortcutCommands();
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (!m_bindings[i].IsAssigned()) {
                continue;
            }
            for (std::size_t j = i + 1; j < commands.size(); ++j) {
                if (m_bindings[i] != m_bindings[j]) {
                    continue;
                }
                if (!ShortcutContextsOverlap(commands[i].context, commands[j].context)) {
                    continue;
                }
                conflicts.push_back(Conflict{&commands[i], &commands[j]});
            }
        }
        return conflicts;
    }

    // 指定コマンドが競合している場合、その相手の名前を返す（無ければ空）。
    std::string ConflictPartnerName(const char* id) const {
        for (const Conflict& conflict : FindConflicts()) {
            if (std::strcmp(conflict.first->id, id) == 0) {
                return conflict.second->name;
            }
            if (std::strcmp(conflict.second->id, id) == 0) {
                return conflict.first->name;
            }
        }
        return {};
    }

    // 表示用ラベル（例: "Ctrl+Shift+P"）。未割り当ては "(none)"。
    std::string BindingLabel(const ShortcutBinding& binding) const {
        if (!binding.IsAssigned()) {
            return "(none)";
        }
        std::string label;
        if (binding.ctrl) {
            label += "Ctrl+";
        }
        if (binding.shift) {
            label += "Shift+";
        }
        if (binding.alt) {
            label += "Alt+";
        }
        const char* keyName = ImGui::GetKeyName(binding.key);
        label += keyName ? keyName : "?";
        return label;
    }

    // メニュー表記用のラベル。未割り当ては空文字（表記なし）。
    std::string ShortcutLabel(const char* id) const {
        const ShortcutBinding& binding = GetBinding(id);
        return binding.IsAssigned() ? BindingLabel(binding) : std::string{};
    }

    // 設定JSONへ変換する。既定と異なる割り当てだけを書き出す
    // （将来既定が変わっても、ユーザーが触っていない項目は新しい既定に従う）。
    std::string SerializeToJson() const {
        nlohmann::json root;
        root["version"] = 1;
        nlohmann::json bindings = nlohmann::json::object();
        const std::vector<ShortcutCommand>& commands = ShortcutCommands();
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (m_bindings[i] == commands[i].defaultBinding) {
                continue;
            }
            nlohmann::json entry;
            const char* keyName = m_bindings[i].IsAssigned()
                                      ? ImGui::GetKeyName(m_bindings[i].key)
                                      : "";
            entry["key"] = keyName ? keyName : "";
            entry["ctrl"] = m_bindings[i].ctrl;
            entry["shift"] = m_bindings[i].shift;
            entry["alt"] = m_bindings[i].alt;
            bindings[commands[i].id] = entry;
        }
        root["bindings"] = bindings;
        return root.dump(2);
    }

    // 設定JSONを読み込む。壊れたJSON・型違いは false を返し、割り当ては
    // 変更しない（呼び出し側は既定のまま起動できる）。未知のコマンドIDと
    // 解決できないキー名は、その項目だけ無視する。
    bool DeserializeFromJson(const std::string& text) {
        nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
        if (root.is_discarded() || !root.is_object()) {
            return false;
        }
        const auto bindingsIt = root.find("bindings");
        if (bindingsIt == root.end() || !bindingsIt->is_object()) {
            return false;
        }
        // まず既定へ戻してから、読めた項目だけ上書きする
        // （ファイルに無い項目は既定のまま）。
        std::vector<ShortcutBinding> loaded;
        for (const ShortcutCommand& command : ShortcutCommands()) {
            loaded.push_back(command.defaultBinding);
        }
        for (const auto& item : bindingsIt->items()) {
            const int index = IndexOf(item.key().c_str());
            if (index < 0 || !item.value().is_object()) {
                continue; // 未知のコマンドID・型違いは無視する
            }
            const nlohmann::json& entry = item.value();
            const auto keyIt = entry.find("key");
            if (keyIt == entry.end() || !keyIt->is_string()) {
                continue;
            }
            const std::string keyName = keyIt->get<std::string>();
            ShortcutBinding binding{};
            if (!keyName.empty()) {
                binding.key = FindKeyByName(keyName);
                if (binding.key == ImGuiKey_None) {
                    continue; // 解決できないキー名は既定のままにする
                }
            }
            binding.ctrl = ReadBool(entry, "ctrl");
            binding.shift = ReadBool(entry, "shift");
            binding.alt = ReadBool(entry, "alt");
            loaded[static_cast<std::size_t>(index)] = binding;
        }
        m_bindings = loaded;
        return true;
    }

private:
    static bool ReadBool(const nlohmann::json& entry, const char* name) {
        const auto it = entry.find(name);
        return it != entry.end() && it->is_boolean() && it->get<bool>();
    }

    int IndexOf(const char* id) const {
        const std::vector<ShortcutCommand>& commands = ShortcutCommands();
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (std::strcmp(commands[i].id, id) == 0) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    // ShortcutCommands() と同じ順序の現在の割り当て。
    std::vector<ShortcutBinding> m_bindings;
};

// キー入力待ち（割り当て変更）の状態。
struct ShortcutCaptureState {
    std::string commandId; // 空なら入力待ちでない

    bool IsActive() const { return !commandId.empty(); }
    void Cancel() { commandId.clear(); }
};

// 入力待ち中に押されたキーを処理する。割り当てが確定したら true を返す。
// Escape はキャンセル（false、入力待ち解除）。修飾キー単体や割り当て
// できないキーは無視して入力待ちを続ける（false、状態維持）。
inline bool ProcessCaptureKey(ShortcutManager& manager, ShortcutCaptureState& state,
                              ImGuiKey key, bool ctrl, bool shift, bool alt) {
    if (!state.IsActive()) {
        return false;
    }
    if (key == ImGuiKey_Escape) {
        state.Cancel();
        return false;
    }
    if (!IsBindableKey(key)) {
        return false;
    }
    ShortcutBinding binding{};
    binding.key = key;
    binding.ctrl = ctrl;
    binding.shift = shift;
    binding.alt = alt;
    manager.SetBinding(state.commandId.c_str(), binding);
    state.Cancel();
    return true;
}

// ショートカット一覧ウィンドウの表示状態。
struct ShortcutWindowState {
    char searchBuffer[128] = {};
    ShortcutCaptureState capture;
};

// 検索語（小文字化済み）に名前かIDが部分一致するか。
inline bool ShortcutMatchesSearch(const ShortcutCommand& command,
                                  const std::string& loweredSearch) {
    if (loweredSearch.empty()) {
        return true;
    }
    const auto contains = [&loweredSearch](const char* text) {
        std::string lowered;
        for (const char* p = text; *p; ++p) {
            lowered += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
        }
        return lowered.find(loweredSearch) != std::string::npos;
    };
    return contains(command.name) || contains(command.id);
}

// ショートカット一覧ウィンドウを描く。割り当てが変わったら true を返す
// （呼び出し側で設定ファイルを保存する）。open が false になったら閉じる。
inline bool DrawShortcutsWindow(ShortcutManager& manager, ShortcutWindowState& state,
                                bool& open) {
    bool changed = false;
    ImGui::SetNextWindowSize({640.0f, 480.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Shortcuts", &open)) {
        ImGui::End();
        // 閉じている・折りたたまれている間は入力待ちを受け付けられないため解除する
        // （入力待ちのまま通常ショートカットが止まり続けるのを防ぐ）。
        state.capture.Cancel();
        return changed;
    }

    // キー入力待ち中は、押されたキーを割り当てとして受け取る。
    // （通常ショートカットの発火は呼び出し側で止める。）
    if (state.capture.IsActive()) {
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            state.capture.Cancel();
        } else {
            for (int value = ImGuiKey_NamedKey_BEGIN; value < ImGuiKey_NamedKey_END;
                 ++value) {
                const ImGuiKey key = static_cast<ImGuiKey>(value);
                if (!IsBindableKey(key)) {
                    continue;
                }
                if (ImGui::IsKeyPressed(key, false)) {
                    if (ProcessCaptureKey(manager, state.capture, key, io.KeyCtrl,
                                          io.KeyShift, io.KeyAlt)) {
                        changed = true;
                    }
                    break;
                }
            }
        }
    }

    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##ShortcutSearch", "Search commands...", state.searchBuffer,
                             sizeof(state.searchBuffer));
    ItemTip(kTipShortcutSearch);
    ImGui::SameLine();
    if (ImGui::Button("Reset All")) {
        manager.ResetAll();
        state.capture.Cancel();
        changed = true;
    }
    ItemTip(kTipShortcutResetAll);
    ImGui::Separator();

    std::string loweredSearch;
    for (const char* p = state.searchBuffer; *p; ++p) {
        loweredSearch += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
    }

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                       ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("ShortcutTable", 5, tableFlags, {0.0f, -110.0f})) {
        ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Context", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Default", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 170.0f);
        ImGui::TableHeadersRow();

        for (const ShortcutCommand& command : ShortcutCommands()) {
            if (!ShortcutMatchesSearch(command, loweredSearch)) {
                continue;
            }
            ImGui::TableNextRow();
            ImGui::PushID(command.id);

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(command.name);

            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", command.context == ShortcutContext::EditOnly
                                          ? "Edit"
                                          : command.context == ShortcutContext::PlayOnly
                                                ? "Play"
                                                : "Always");

            ImGui::TableNextColumn();
            const bool capturing = state.capture.commandId == command.id;
            if (capturing) {
                ImGui::TextColored({1.0f, 0.85f, 0.4f, 1.0f},
                                   "Press a key... (Esc: cancel)");
            } else {
                const std::string label = manager.BindingLabel(manager.GetBinding(command.id));
                const std::string partner = manager.ConflictPartnerName(command.id);
                if (!partner.empty()) {
                    ImGui::TextColored({1.0f, 0.45f, 0.45f, 1.0f}, "%s", label.c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                        ImGui::SetTooltip("「%s」と競合しています。\n"
                                          "一覧で先にあるコマンドが優先されます。",
                                          partner.c_str());
                    }
                } else {
                    ImGui::TextUnformatted(label.c_str());
                }
            }

            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s",
                                manager.BindingLabel(command.defaultBinding).c_str());

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Change")) {
                state.capture.commandId = command.id;
            }
            ItemTip(kTipShortcutChange);
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear")) {
                manager.SetBinding(command.id, ShortcutBinding{});
                if (capturing) {
                    state.capture.Cancel();
                }
                changed = true;
            }
            ItemTip(kTipShortcutClear);
            ImGui::SameLine();
            ImGui::BeginDisabled(manager.IsDefault(command.id));
            if (ImGui::SmallButton("Reset")) {
                manager.ResetBinding(command.id);
                if (capturing) {
                    state.capture.Cancel();
                }
                changed = true;
            }
            ItemTipWithReason(manager.IsDefault(command.id), kTipShortcutReset,
                              kTipShortcutResetReason);
            ImGui::EndDisabled();

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::Separator();
    ImGui::TextWrapped(
        "Conflicts: when two commands share a binding, the one listed earlier wins. "
        "Bindings are matched with exact modifiers (Ctrl+S does not fire with Shift held).");
    ImGui::TextWrapped(
        "Not customizable (hold-style controls): hold Ctrl while dragging the gizmo for "
        "temporary snapping; right-hold + WASD/QE flies the camera (Shift = fast); "
        "Ctrl+click / Shift+click multi-selects; Esc cancels a Hierarchy drag.");

    ImGui::End();
    if (!open) {
        state.capture.Cancel();
    }
    return changed;
}

} // namespace MuDX::Editor
