#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "EditorTooltips.h"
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

// シーンパスの同一判定。区切り文字の揺れと大文字小文字の違いを吸収する
// （Windowsのファイルシステムは大文字小文字を区別しないため、表記違いで
// 復旧候補と一致せず上書きしてしまう事故を防ぐ）。大文字小文字の吸収は
// ASCII範囲のみ（非ASCIIの大小対応は扱わない）。
inline std::string NormalizeScenePathForCompare(const std::string& path) {
    std::string normalized;
    normalized.reserve(path.size());
    for (const char c : path) {
        if (c == '\\') {
            normalized += '/';
        } else if (c >= 'A' && c <= 'Z') {
            normalized += static_cast<char>(c - 'A' + 'a');
        } else {
            normalized += c;
        }
    }
    while (normalized.rfind("./", 0) == 0) {
        normalized.erase(0, 2);
    }
    return normalized;
}

inline bool ScenePathEquals(const std::string& a, const std::string& b) {
    return NormalizeScenePathForCompare(a) == NormalizeScenePathForCompare(b);
}

// 復旧ファイルの保存先（プロジェクトフォルダ基準）。
// シーンの相対パスを .mudx/autosave/ 配下へ写し、ファイル名の末尾へ
// .autosave.json を付ける（拡張子を落とさないため、未保存シーン用の
// untitled.autosave.json とルートの untitled.json が衝突しない）。
// 未保存シーン（空パス）は untitled.autosave.json になる。
// ".." やルート指定を含む相対パスは要素単位で除去し、autosave フォルダの
// 外へ出ないようにする（呼び出し側の検証に加えた二重の防御）。
inline std::filesystem::path AutosaveFilePathFor(const std::filesystem::path& projectDir,
                                                 const std::string& sceneRelativePath) {
    namespace fs = std::filesystem;
    const fs::path base = projectDir / L".mudx" / L"autosave";
    if (sceneRelativePath.empty()) {
        return base / L"untitled.autosave.json";
    }
    const fs::path relative(std::u8string(sceneRelativePath.begin(), sceneRelativePath.end()));
    fs::path sanitized;
    for (const fs::path& part : relative) {
        if (part == L".." || part == L"." || part == relative.root_name() ||
            part == relative.root_directory()) {
            continue;
        }
        sanitized /= part;
    }
    if (sanitized.empty() || sanitized.filename().empty()) {
        return base / L"untitled.autosave.json";
    }
    fs::path fileName = sanitized.filename();
    fileName += L".autosave.json";
    return base / sanitized.parent_path() / fileName;
}

// 旧形式（拡張子を落として .autosave.json を付ける）の復旧ファイル保存先。
// 旧形式で残った復旧ファイルを通常保存時に片付けるために使う。
inline std::filesystem::path LegacyAutosaveFilePathFor(const std::filesystem::path& projectDir,
                                                       const std::string& sceneRelativePath) {
    namespace fs = std::filesystem;
    const fs::path base = projectDir / L".mudx" / L"autosave";
    if (sceneRelativePath.empty()) {
        return base / L"untitled.autosave.json";
    }
    const fs::path relative(std::u8string(sceneRelativePath.begin(), sceneRelativePath.end()));
    fs::path sanitized;
    for (const fs::path& part : relative) {
        if (part == L".." || part == L"." || part == relative.root_name() ||
            part == relative.root_directory()) {
            continue;
        }
        sanitized /= part;
    }
    if (sanitized.empty()) {
        return base / L"untitled.autosave.json";
    }
    fs::path fileName = sanitized.stem();
    fileName += L".autosave.json";
    return base / sanitized.parent_path() / fileName;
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

// JSONの数値をUnix秒として読む。範囲外の値は端へ寄せる
// （double から int64 への範囲外変換は未定義動作のため、変換前に制限する）。
inline std::int64_t ParseUnixSecondsValue(const nlohmann::json& value) {
    if (value.is_number_unsigned()) {
        const std::uint64_t raw = value.get<std::uint64_t>();
        return raw > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                   ? std::numeric_limits<std::int64_t>::max()
                   : static_cast<std::int64_t>(raw);
    }
    if (value.is_number_integer()) {
        return value.get<std::int64_t>();
    }
    if (value.is_number_float()) {
        const double raw = value.get<double>();
        if (!std::isfinite(raw)) {
            return 0;
        }
        constexpr double kSafeLimit = 9.0e18; // int64 の範囲内に収まる上限
        return static_cast<std::int64_t>(std::clamp(raw, -kSafeLimit, kSafeLimit));
    }
    return 0;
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
    // int への変換で大きな値が巻き戻って一致しないよう、64bitで比較する。
    if (versionIt == root.end() ||
        (!versionIt->is_number_integer() && !versionIt->is_number_unsigned()) ||
        ParseUnixSecondsValue(*versionIt) != kAutosaveFileVersion) {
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
        meta.savedAtUnix = ParseUnixSecondsValue(*savedIt);
    }
    const auto modifiedIt = root.find("sourceModified");
    if (modifiedIt != root.end() && modifiedIt->is_number()) {
        meta.sourceModifiedUnix = ParseUnixSecondsValue(*modifiedIt);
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

// 走査時に復旧ファイルを消してよいか。内容が元シーンと同じ場合だけ消す。
// 読めない・壊れているファイルは消さない（一時的な読み取り失敗や、
// 将来の形式バージョンのファイルを失わないため。次回の自動保存で
// 上書きされるか、ユーザーが破棄を選ぶまで残る）。
inline bool ShouldDeleteRecoveryFile(RecoveryDecision decision) {
    return decision == RecoveryDecision::SkipIdentical;
}

// 復旧ファイルへの書き出し結果。
enum class AutosaveWriteResult {
    Written,   // 書き出した
    Unchanged, // 前回と同じ内容のため書く必要がなかった
    Blocked,   // 対象外・復旧未決定などのため書かなかった（再試行しても変わらない）
    Failed,    // 書き込みに失敗した（間隔を待たずに再試行すべき）
};

// 書き出し後の自動保存タイマーの値。失敗時は全間隔を待たず、
// 約10秒後に再試行できる位置へタイマーを置く。
inline double AutosaveTimerAfterWrite(AutosaveWriteResult result, int intervalMinutes) {
    if (result != AutosaveWriteResult::Failed) {
        return 0.0;
    }
    const double intervalSeconds =
        static_cast<double>(std::clamp(intervalMinutes, 1, 60)) * 60.0;
    return std::max(0.0, intervalSeconds - 10.0);
}

// 通常保存時に消すべき復旧ファイルの計画。
struct AutosaveSaveDeletionPlan {
    bool deleteUntitled = false; // 未保存シーン分の復旧ファイルを消すか
    bool deleteOld = false;      // 旧保存先の復旧ファイルを消すか
    bool deleteNew = false;      // 新保存先の復旧ファイルを消すか
};

// 通常保存が成功したときに消す復旧ファイルを決める。
// 別名保存で別のシーンファイルへ上書きした場合、新保存先の復旧ファイルは
// そのシーンの未決定の復旧データなので消さない（保存先が同じシーンの
// 場合だけ消す）。
inline AutosaveSaveDeletionPlan PlanAutosaveDeletionOnSave(bool wasUntitled,
                                                           const std::string& oldRelative,
                                                           const std::string& newRelative) {
    AutosaveSaveDeletionPlan plan;
    plan.deleteUntitled = wasUntitled;
    plan.deleteOld = !wasUntitled && !oldRelative.empty();
    plan.deleteNew = !newRelative.empty() && ScenePathEquals(newRelative, oldRelative);
    return plan;
}

// テキストファイルを原子的（全か無か）に書き出す。
// 同じフォルダの一時ファイルへ書いてから置き換えるため、書き込み途中で
// 落ちても既存ファイルは壊れない。書き込み・同期・置き換えのいずれかが
// 失敗した場合は false を返し、既存ファイルには触れない。
inline bool WriteFileAtomically(const std::filesystem::path& path, const std::string& text) {
    namespace fs = std::filesystem;
    if (path.empty()) {
        return false;
    }
    fs::path tempPath = path;
    tempPath.concat(".mudx-tmp");
#ifdef _WIN32
    // SDLCheck 有効時は _wfopen が C4996 になるため _wfopen_s を使う。
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, tempPath.wstring().c_str(), L"wb") != 0) {
        return false;
    }
#else
    std::FILE* file = std::fopen(tempPath.string().c_str(), "wb");
#endif
    if (!file) {
        return false;
    }
    bool ok = text.empty() ||
              std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (ok && std::fflush(file) != 0) {
        ok = false;
    }
    if (ok) {
        // 置き換え前に内容をディスクへ確定させる（停電時も壊れた内容に
        // ならないよう、可能な範囲で同期する）。
#ifdef _WIN32
        ok = _commit(_fileno(file)) == 0;
#else
        ok = ::fsync(::fileno(file)) == 0;
#endif
    }
    if (std::fclose(file) != 0) {
        ok = false;
    }
    if (!ok) {
        std::error_code error;
        fs::remove(tempPath, error);
        return false;
    }
    std::error_code error;
    fs::rename(tempPath, path, error);
    if (error) {
        fs::remove(tempPath, error);
        return false;
    }
    return true;
}

// autosave フォルダ配下の復旧ファイル（*.autosave.json）を列挙する。
// 読み取れないフォルダがあっても例外にせず、その分を飛ばして続ける。
// 候補の並びが安定するようパス順に並べる。
inline std::vector<std::filesystem::path> ListAutosaveFiles(
    const std::filesystem::path& autosaveDir) {
    namespace fs = std::filesystem;
    std::vector<fs::path> files;
    std::error_code error;
    if (!fs::is_directory(autosaveDir, error)) {
        return files;
    }
    const std::string suffix = ".autosave.json";
    fs::recursive_directory_iterator it(autosaveDir, error);
    const fs::recursive_directory_iterator end;
    while (!error && it != end) {
        std::error_code entryError;
        if (it->is_regular_file(entryError)) {
            const std::string fileName = it->path().filename().generic_string();
            if (fileName.size() > suffix.size() &&
                fileName.compare(fileName.size() - suffix.size(), suffix.size(), suffix) == 0) {
                files.push_back(it->path());
            }
        }
        it.increment(error);
    }
    std::sort(files.begin(), files.end());
    return files;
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

// 指定シーンの復旧候補が未決定で残っているか（表記違いを吸収して判定する）。
inline bool HasRecoveryCandidateForScene(const std::vector<RecoveryCandidate>& candidates,
                                         const std::string& scenePath) {
    for (const RecoveryCandidate& candidate : candidates) {
        if (ScenePathEquals(candidate.meta.scenePath, scenePath)) {
            return true;
        }
    }
    return false;
}

// 指定シーンの復旧候補を取り除く（復旧ファイルを消したときに、
// 消えたファイルを指す候補が残って自動保存を塞ぎ続けないようにする）。
// 取り除いた件数を返す。
inline std::size_t RemoveRecoveryCandidatesForScene(
    std::vector<RecoveryCandidate>& candidates, const std::string& scenePath) {
    const std::size_t before = candidates.size();
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&scenePath](const RecoveryCandidate& candidate) {
                                        return ScenePathEquals(candidate.meta.scenePath,
                                                               scenePath);
                                    }),
                     candidates.end());
    return before - candidates.size();
}

// 同じシーンの復旧候補が複数ある場合（旧形式ファイルの残りなど）に、
// 最も新しいものだけを残す。外れた候補のファイルは removedFiles へ入れる
// （呼び出し側が消す）。残す候補の並びは元の順序を保つ。
inline std::vector<RecoveryCandidate> SelectNewestRecoveryCandidates(
    const std::vector<RecoveryCandidate>& candidates,
    std::vector<std::filesystem::path>& removedFiles) {
    std::vector<RecoveryCandidate> kept;
    for (const RecoveryCandidate& candidate : candidates) {
        bool merged = false;
        for (RecoveryCandidate& existing : kept) {
            if (!ScenePathEquals(existing.meta.scenePath, candidate.meta.scenePath)) {
                continue;
            }
            merged = true;
            if (candidate.meta.savedAtUnix > existing.meta.savedAtUnix) {
                removedFiles.push_back(existing.autosaveFile);
                existing = candidate;
            } else {
                removedFiles.push_back(candidate.autosaveFile);
            }
            break;
        }
        if (!merged) {
            kept.push_back(candidate);
        }
    }
    return kept;
}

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
        ItemTipWithReason(!canRecover, kTipRecoveryRecover, kTipRecoveryRecoverReason);
        ImGui::SameLine();
        if (ImGui::Button("Discard", {100.0f, 0.0f})) {
            result.action = RecoveryAction::Discard;
            result.index = static_cast<int>(i);
        }
        if (layout) {
            layout->discardButtons.emplace_back(ImGui::GetItemRectMin(),
                                                ImGui::GetItemRectMax());
        }
        ItemTip(kTipRecoveryDiscard);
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
    ItemTip(kTipRecoveryDiscardAll);
    ImGui::SameLine();
    if (ImGui::Button("Keep for Later", {140.0f, 0.0f})) {
        result.action = RecoveryAction::KeepLater;
    }
    if (layout) {
        layout->keepLaterMin = ImGui::GetItemRectMin();
        layout->keepLaterMax = ImGui::GetItemRectMax();
    }
    ItemTip(kTipRecoveryKeepLater);

    if (candidates.empty() || result.action == RecoveryAction::KeepLater) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return result;
}

} // namespace MuDX::Editor
