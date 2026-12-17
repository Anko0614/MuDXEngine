#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "nlohmann/json.hpp"

namespace MuDX::Editor {

// シーンの自動保存と復旧の基盤。
// 未保存の変更があるシーンを一定間隔でプロジェクトフォルダの
// .mudx/autosave/ 配下へ書き出し、次回起動時に復旧を提案する。
// 復旧ファイルは「メタ情報＋シーンJSON」を1ファイルにまとめた形式で、
// シーンファイル自体は書き換えない。通常保存が成功すると復旧ファイルは消える。

// 復旧ファイルに記録するメタ情報。
struct AutosaveMeta {
    std::string scenePath;             // プロジェクト基準の相対パス（'/'区切り）。空なら未保存シーン
    std::string sceneName;             // シーン名（表示用）
    std::int64_t savedAtUnix = 0;      // 自動保存した時刻（Unix秒）
    std::int64_t sourceModifiedUnix = 0; // 元シーンファイルの更新時刻（Unix秒。無ければ0）
};

// 自動保存の発火判定に使う入力。
struct AutosaveGateInput {
    bool enabled = true;          // 自動保存が有効か
    bool hasProject = false;      // プロジェクトが開いているか
    bool playing = false;         // Play中か（Play中の変更は対象外）
    bool dirty = false;           // 未保存の変更があるか
    bool settled = false;         // 操作が落ち着いているか（ドラッグ中などは false）
    bool contentChanged = false;  // 前回の自動保存から内容が変わったか
    bool blockedByRecovery = false; // 復旧未決定のファイルがあり上書きを避けるか
    double timerSeconds = 0.0;    // 前回の判定からの経過秒
    int intervalMinutes = 2;      // 自動保存の間隔（分）
};

// 自動保存の判定結果。
enum class AutosaveDecision {
    Wait,        // まだ書かない（間隔未満、または操作が落ち着いていない）
    Write,       // 復旧ファイルへ書き出す
    SkipNoChange // 書く必要がない（未保存変更なし、または内容が前回と同じ）
};

// 自動保存すべきかを判定する。
// 間隔に達していない場合は Wait。間隔に達していて未保存変更が無い、
// または内容が前回の自動保存と同じ場合は SkipNoChange（タイマーは戻してよい）。
// 操作が落ち着いていない場合は Wait（タイマーを保持して次フレームで再判定する）。
inline AutosaveDecision DecideAutosave(const AutosaveGateInput& input) {
    if (!input.enabled || !input.hasProject || input.playing) {
        return AutosaveDecision::SkipNoChange;
    }
    const double intervalSeconds =
        static_cast<double>(std::clamp(input.intervalMinutes, 1, 60)) * 60.0;
    if (input.timerSeconds < intervalSeconds) {
        return AutosaveDecision::Wait;
    }
    if (!input.dirty) {
        return AutosaveDecision::SkipNoChange;
    }
    if (input.blockedByRecovery) {
        return AutosaveDecision::Wait;
    }
    if (!input.settled) {
        return AutosaveDecision::Wait;
    }
    if (!input.contentChanged) {
        return AutosaveDecision::SkipNoChange;
    }
    return AutosaveDecision::Write;
}

// 復旧ファイルの保存先（プロジェクトフォルダ基準）。
// シーンの相対パスを .mudx/autosave/ 配下へ写し、拡張子を .autosave.json にする。
// 未保存シーン（空パス）は untitled.autosave.json になる。
inline std::filesystem::path AutosaveFilePathFor(const std::filesystem::path& projectDir,
                                                 const std::string& sceneRelativePath) {
    namespace fs = std::filesystem;
    const fs::path base = projectDir / L".mudx" / L"autosave";
    if (sceneRelativePath.empty()) {
        return base / L"untitled.autosave.json";
    }
    fs::path relative(std::u8string(sceneRelativePath.begin(), sceneRelativePath.end()));
    std::wstring stem = relative.stem().wstring();
    return base / relative.parent_path() / (stem + L".autosave.json");
}

// 復旧ファイルの形式バージョン。
inline constexpr int kAutosaveFileVersion = 1;

// メタ情報とシーンJSONを復旧ファイルのテキストへまとめる。
// シーンJSONとして読めない場合は空を返す。
inline std::string SerializeAutosaveFile(const AutosaveMeta& meta,
                                         const std::string& sceneJson) {
    const nlohmann::json scene = nlohmann::json::parse(sceneJson, nullptr, false);
    if (scene.is_discarded() || !scene.is_object()) {
        return {};
    }
    nlohmann::json root;
    root["mudxAutosave"] = kAutosaveFileVersion;
    root["scenePath"] = meta.scenePath;
    root["sceneName"] = meta.sceneName;
    root["savedAt"] = meta.savedAtUnix;
    root["sourceModified"] = meta.sourceModifiedUnix;
    root["scene"] = scene;
    return root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

// 復旧ファイルのテキストを読む（型確認付き）。
// 壊れている場合や形式が違う場合は false を返し、出力は変えない。
inline bool ParseAutosaveFile(const std::string& text, AutosaveMeta& outMeta,
                              std::string& outSceneJson) {
    const nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    const auto versionIt = root.find("mudxAutosave");
    if (versionIt == root.end() || !versionIt->is_number_integer() ||
        versionIt->get<int>() != kAutosaveFileVersion) {
        return false;
    }
    const auto sceneIt = root.find("scene");
    if (sceneIt == root.end() || !sceneIt->is_object()) {
        return false;
    }
    AutosaveMeta meta;
    const auto pathIt = root.find("scenePath");
    if (pathIt != root.end() && pathIt->is_string()) {
        meta.scenePath = pathIt->get<std::string>();
    }
    const auto nameIt = root.find("sceneName");
    if (nameIt != root.end() && nameIt->is_string()) {
        meta.sceneName = nameIt->get<std::string>();
    }
    const auto savedIt = root.find("savedAt");
    if (savedIt != root.end() && savedIt->is_number()) {
        meta.savedAtUnix = static_cast<std::int64_t>(savedIt->get<double>());
    }
    const auto modifiedIt = root.find("sourceModified");
    if (modifiedIt != root.end() && modifiedIt->is_number()) {
        meta.sourceModifiedUnix = static_cast<std::int64_t>(modifiedIt->get<double>());
    }
    outMeta = meta;
    outSceneJson = sceneIt->dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    return true;
}

// 復旧の要否判定。
enum class RecoveryDecision {
    Offer,         // 復旧を提案する
    SkipIdentical, // 元シーンと内容が同じ（復旧不要。ファイルは消してよい）
    SkipInvalid,   // 復旧ファイルが壊れている（無視する）
};

// JSONテキストを正規化（パース→書き出し）する。読めない場合は空を返す。
inline std::string CanonicalizeJson(const std::string& text) {
    const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded()) {
        return {};
    }
    return parsed.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

// 復旧を提案すべきか判定する。
// 復旧ファイルが読めない、またはシーンとして読めない場合は SkipInvalid。
// 元シーンと内容が同じ場合は SkipIdentical。それ以外は Offer。
inline RecoveryDecision DecideRecovery(bool autosaveParseOk, bool sceneParseOk,
                                       bool sourceExists,
                                       const std::string& autosaveSceneJson,
                                       const std::string& sourceText) {
    if (!autosaveParseOk || !sceneParseOk) {
        return RecoveryDecision::SkipInvalid;
    }
    if (!sourceExists) {
        return RecoveryDecision::Offer;
    }
    const std::string sourceCanonical = CanonicalizeJson(sourceText);
    if (sourceCanonical.empty()) {
        // 元シーンが読めない場合は、復旧側を提案する（元は上書き前に確認できる）。
        return RecoveryDecision::Offer;
    }
    if (sourceCanonical == CanonicalizeJson(autosaveSceneJson)) {
        return RecoveryDecision::SkipIdentical;
    }
    return RecoveryDecision::Offer;
}

// 時刻表示（"18:20" 形式）。時・分から作る純粋な整形。
inline std::string FormatClockTime(int hour, int minute) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", hour, minute);
    return buffer;
}

// Unix秒をローカル時刻の "HH:MM" へ整形する。
inline std::string FormatUnixClockTime(std::int64_t unixSeconds) {
    const std::time_t time = static_cast<std::time_t>(unixSeconds);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    return FormatClockTime(local.tm_hour, local.tm_min);
}

// 現在のUnix秒。
inline std::int64_t NowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// ファイルの更新時刻をUnix秒へ変換する（取得できない場合は0）。
inline std::int64_t FileModifiedUnixSeconds(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::file_time_type fileTime = fs::last_write_time(path, error);
    if (error) {
        return 0;
    }
    // file_clock の原点は処理系依存のため、現在時刻との差で system_clock へ移す。
    const auto nowSystem = std::chrono::system_clock::now();
    const auto nowFile = fs::file_time_type::clock::now();
    const auto systemTime = nowSystem + (fileTime - nowFile);
    return std::chrono::duration_cast<std::chrono::seconds>(
               systemTime.time_since_epoch())
        .count();
}

// 復旧候補1件。
struct RecoveryCandidate {
    AutosaveMeta meta;
    std::filesystem::path autosaveFile; // 復旧ファイルの実パス
    std::string sceneJson;              // 復旧するシーンJSON
    bool sourceExists = false;          // 元シーンファイルがあるか
    bool sourceNewer = false;           // 元シーンの方が新しいか（外部編集の可能性）
};

// 復旧ダイアログの操作結果。
enum class RecoveryAction {
    None,
    Recover,    // index の候補を復旧する
    Discard,    // index の候補を破棄する
    DiscardAll, // 全候補を破棄する
    KeepLater,  // 今回は決めずに閉じる（ファイルは残す）
};

struct RecoveryActionResult {
    RecoveryAction action = RecoveryAction::None;
    int index = -1;
};

// テスト用に主要アイテムの矩形を返す（通常は nullptr を渡す）。
struct RecoveryPopupLayout {
    std::vector<std::pair<ImVec2, ImVec2>> recoverButtons;
    std::vector<std::pair<ImVec2, ImVec2>> discardButtons;
    ImVec2 discardAllMin{};
    ImVec2 discardAllMax{};
    ImVec2 keepLaterMin{};
    ImVec2 keepLaterMax{};
};

// 復旧ダイアログを描く。呼び出し側が ImGui::OpenPopup("SceneRecovery") で開く。
// canRecover が false の間（現在のシーンに未保存変更がある等）は復旧ボタンを無効化する。
// 候補が空になったらダイアログを閉じる。
inline RecoveryActionResult DrawSceneRecoveryPopup(const std::vector<RecoveryCandidate>& candidates,
                                              bool canRecover,
                                              RecoveryPopupLayout* layout = nullptr) {
    RecoveryActionResult result;
    if (layout) {
        *layout = RecoveryPopupLayout{};
    }
    if (!ImGui::BeginPopupModal("SceneRecovery", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        return result;
    }
    ImGui::TextUnformatted("Recovered scene data from the previous session was found.");
    ImGui::TextUnformatted("Choose which scenes to recover.");
    ImGui::Separator();

    if (!canRecover) {
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f},
                           "Save or discard the current scene changes first.");
    }

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const RecoveryCandidate& candidate = candidates[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string label = candidate.meta.scenePath.empty()
                                      ? (candidate.meta.sceneName + " (unsaved scene)")
                                      : candidate.meta.scenePath;
        ImGui::TextUnformatted(label.c_str());
        ImGui::TextDisabled("Autosaved at %s%s",
                            FormatUnixClockTime(candidate.meta.savedAtUnix).c_str(),
                            candidate.sourceNewer ? " (scene file is newer)" : "");
        ImGui::BeginDisabled(!canRecover);
        if (ImGui::Button("Recover", {100.0f, 0.0f})) {
            result.action = RecoveryAction::Recover;
            result.index = static_cast<int>(i);
        }
        ImGui::EndDisabled();
        if (layout) {
            layout->recoverButtons.emplace_back(ImGui::GetItemRectMin(),
                                                ImGui::GetItemRectMax());
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard", {100.0f, 0.0f})) {
            result.action = RecoveryAction::Discard;
            result.index = static_cast<int>(i);
        }
        if (layout) {
            layout->discardButtons.emplace_back(ImGui::GetItemRectMin(),
                                                ImGui::GetItemRectMax());
        }
        ImGui::Separator();
        ImGui::PopID();
    }

    if (ImGui::Button("Discard All", {120.0f, 0.0f})) {
        result.action = RecoveryAction::DiscardAll;
    }
    if (layout) {
        layout->discardAllMin = ImGui::GetItemRectMin();
        layout->discardAllMax = ImGui::GetItemRectMax();
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep for Later", {140.0f, 0.0f})) {
        result.action = RecoveryAction::KeepLater;
    }
    if (layout) {
        layout->keepLaterMin = ImGui::GetItemRectMin();
        layout->keepLaterMax = ImGui::GetItemRectMax();
    }

    if (candidates.empty() || result.action == RecoveryAction::KeepLater) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return result;
}

} // namespace MuDX::Editor
