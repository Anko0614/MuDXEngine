#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "EditorTooltips.h"
#include "imgui.h"
#include "nlohmann/json.hpp"

#include "../Core/Math.h"

namespace MuDX::Editor {

// カメラブックマーク基盤。
//
// エディタカメラの視点（3D: 位置・ヨー・ピッチ、2D: 中心・ズーム）を
// 名前付きブックマークと9個のスロットに保存し、補間アニメーションで
// 呼び出せるようにする。ブックマークはシーンごとに保持し、
// プロジェクトフォルダの .mudx/editor_views.json へ保存する
// （シーンファイル自体は汚さない）。
//
// このヘッダーは保存・読み込み・補間・一覧ポップアップ描画を担い、
// 実際のカメラへの適用とファイル入出力は EditorScene が行う。

// エディタカメラ視点1件分。3Dと2Dの両方の状態を持つため、
// 表示モードを切り替えて呼び出しても、もう一方の状態が失われない。
struct EditorViewState {
    bool is2D = false;                          // 2D表示の視点か
    Core::Vec3 position{0.0f, 1.2f, -4.5f};     // 3Dカメラ位置
    float yaw = 0.0f;                           // 3Dカメラのヨー（ラジアン）
    float pitch = -0.25f;                       // 3Dカメラのピッチ（ラジアン）
    Core::Vec2 center2D{0.0f, 0.0f};            // 2D表示の中心
    float orthoHalfHeight = 5.0f;               // 2D表示の平行投影の半分の高さ
    bool ortho3D = false;                       // 3D表示で平行投影か（軸方向ビュー用）
    float ortho3DHalfHeight = 5.0f;             // 3D平行投影の半分の高さ
    float viewDistance = 10.0f;                 // 注視点までの距離（軸方向ビューと換算用）
};

// 2つの視点が完全に一致するか（補間を省略できるかの判定用）。
inline bool EditorViewStatesEqual(const EditorViewState& a, const EditorViewState& b) {
    return a.is2D == b.is2D && a.position.x == b.position.x && a.position.y == b.position.y &&
           a.position.z == b.position.z && a.yaw == b.yaw && a.pitch == b.pitch &&
           a.center2D.x == b.center2D.x && a.center2D.y == b.center2D.y &&
           a.orthoHalfHeight == b.orthoHalfHeight && a.ortho3D == b.ortho3D &&
           a.ortho3DHalfHeight == b.ortho3DHalfHeight && a.viewDistance == b.viewDistance;
}

// 名前付きブックマーク1件。
struct CameraBookmark {
    std::string name;
    EditorViewState view;
};

// シーン1件分のブックマークとスロット。
struct SceneCameraBookmarks {
    std::vector<CameraBookmark> bookmarks;
    // スロット1〜9（添字0〜8）。未保存のスロットは nullopt。
    std::array<std::optional<EditorViewState>, 9> slots;
};

// スロットが1つでも保存されているか。
inline bool HasAnyBookmarkSlot(const SceneCameraBookmarks& scene) {
    for (const auto& slot : scene.slots) {
        if (slot.has_value()) {
            return true;
        }
    }
    return false;
}

// ブックマークもスロットも無いか（保存ファイルから省く判定用）。
inline bool IsSceneCameraBookmarksEmpty(const SceneCameraBookmarks& scene) {
    return scene.bookmarks.empty() && !HasAnyBookmarkSlot(scene);
}

// 名前の前後の空白を取り除く（半角スペースとタブ）。
inline std::string TrimBookmarkName(const std::string& name) {
    const std::size_t first = name.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return {};
    }
    const std::size_t last = name.find_last_not_of(" \t");
    return name.substr(first, last - first + 1);
}

// 指定した名前が（excludeIndex のブックマークを除いて）使われているか。
inline bool IsBookmarkNameTaken(const SceneCameraBookmarks& scene, const std::string& name,
                                int excludeIndex = -1) {
    for (std::size_t i = 0; i < scene.bookmarks.size(); ++i) {
        if (static_cast<int>(i) == excludeIndex) {
            continue;
        }
        if (scene.bookmarks[i].name == name) {
            return true;
        }
    }
    return false;
}

// 重複しないブックマーク名を作る。base が空なら "View 1", "View 2", … の
// 自動名、base が使われていれば "base 2", "base 3", … と番号を付ける。
inline std::string MakeUniqueBookmarkName(const SceneCameraBookmarks& scene,
                                          const std::string& base, int excludeIndex = -1) {
    const std::string trimmed = TrimBookmarkName(base);
    if (trimmed.empty()) {
        for (int number = 1;; ++number) {
            const std::string candidate = "View " + std::to_string(number);
            if (!IsBookmarkNameTaken(scene, candidate, excludeIndex)) {
                return candidate;
            }
        }
    }
    if (!IsBookmarkNameTaken(scene, trimmed, excludeIndex)) {
        return trimmed;
    }
    for (int number = 2;; ++number) {
        const std::string candidate = trimmed + " " + std::to_string(number);
        if (!IsBookmarkNameTaken(scene, candidate, excludeIndex)) {
            return candidate;
        }
    }
}

// ブックマークを追加し、実際に使われた名前を返す
// （desiredName が空なら自動名、重複すれば番号付け）。
inline std::string AddCameraBookmark(SceneCameraBookmarks& scene,
                                     const EditorViewState& view,
                                     const std::string& desiredName) {
    CameraBookmark bookmark;
    bookmark.name = MakeUniqueBookmarkName(scene, desiredName);
    bookmark.view = view;
    scene.bookmarks.push_back(bookmark);
    return bookmark.name;
}

// ブックマークの名前を変更し、実際に使われた名前を返す。
// 空の名前・範囲外の添字では変更せず空文字を返す。
inline std::string RenameCameraBookmark(SceneCameraBookmarks& scene, int index,
                                        const std::string& newName) {
    if (index < 0 || static_cast<std::size_t>(index) >= scene.bookmarks.size()) {
        return {};
    }
    if (TrimBookmarkName(newName).empty()) {
        return {};
    }
    const std::string unique = MakeUniqueBookmarkName(scene, newName, index);
    scene.bookmarks[static_cast<std::size_t>(index)].name = unique;
    return unique;
}

// ブックマークを削除する。削除できたら true。
inline bool RemoveCameraBookmark(SceneCameraBookmarks& scene, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= scene.bookmarks.size()) {
        return false;
    }
    scene.bookmarks.erase(scene.bookmarks.begin() + index);
    return true;
}

// スロット（1〜9）へ視点を保存する。範囲外は無視する。
inline void SetBookmarkSlot(SceneCameraBookmarks& scene, int slot,
                            const EditorViewState& view) {
    if (slot < 1 || slot > 9) {
        return;
    }
    scene.slots[static_cast<std::size_t>(slot - 1)] = view;
}

// スロット（1〜9）の視点を返す。未保存・範囲外は nullptr。
inline const EditorViewState* GetBookmarkSlot(const SceneCameraBookmarks& scene, int slot) {
    if (slot < 1 || slot > 9) {
        return nullptr;
    }
    const auto& value = scene.slots[static_cast<std::size_t>(slot - 1)];
    return value.has_value() ? &value.value() : nullptr;
}

// スロット（1〜9）を消す。消せたら true。
inline bool ClearBookmarkSlot(SceneCameraBookmarks& scene, int slot) {
    if (slot < 1 || slot > 9) {
        return false;
    }
    auto& value = scene.slots[static_cast<std::size_t>(slot - 1)];
    const bool had = value.has_value();
    value.reset();
    return had;
}

// 角度を -π〜π に丸める（ヨーの最短補間用）。
inline float WrapBookmarkAngle(float angle) {
    constexpr float kPi = 3.14159265f;
    constexpr float kTwoPi = 2.0f * kPi;
    float wrapped = std::fmod(angle + kPi, kTwoPi);
    if (wrapped < 0.0f) {
        wrapped += kTwoPi;
    }
    return wrapped - kPi;
}

// 視点の補間。t は 0〜1（範囲外は丸める）。
// 表示モードは開始時点で目標側へ切り替わり、3D・2D両方の数値が補間される
// （そのため t=0 でも is2D だけは目標側になる）。
// ヨーは最短回転で、2Dズームは対数補間（等比）で進める。
inline EditorViewState LerpEditorViewState(const EditorViewState& from,
                                           const EditorViewState& to, float t) {
    const float clamped = std::clamp(t, 0.0f, 1.0f);
    if (clamped >= 1.0f) {
        return to;
    }
    EditorViewState result;
    result.is2D = to.is2D;
    result.position = from.position + (to.position - from.position) * clamped;
    const float yawDelta = WrapBookmarkAngle(to.yaw - from.yaw);
    result.yaw = WrapBookmarkAngle(from.yaw + yawDelta * clamped);
    result.pitch = from.pitch + (to.pitch - from.pitch) * clamped;
    result.center2D = from.center2D + (to.center2D - from.center2D) * clamped;
    const float fromZoom = std::max(from.orthoHalfHeight, 0.01f);
    const float toZoom = std::max(to.orthoHalfHeight, 0.01f);
    result.orthoHalfHeight =
        std::exp(std::log(fromZoom) + (std::log(toZoom) - std::log(fromZoom)) * clamped);
    // 3D平行投影も表示モードと同様に開始時点で目標側へ切り替え、
    // 表示範囲は対数補間する（透視→平行でも見た目の大きさが跳ばないよう、
    // 呼び出し側で開始側の値を距離換算に合わせておく）。
    result.ortho3D = to.ortho3D;
    const float fromZoom3D = std::max(from.ortho3DHalfHeight, 0.01f);
    const float toZoom3D = std::max(to.ortho3DHalfHeight, 0.01f);
    result.ortho3DHalfHeight =
        std::exp(std::log(fromZoom3D) + (std::log(toZoom3D) - std::log(fromZoom3D)) * clamped);
    // 注視点距離も対数補間する（呼び出し後の軸方向ビューや投影換算の基準になる）。
    const float fromDistance = std::max(from.viewDistance, 0.01f);
    const float toDistance = std::max(to.viewDistance, 0.01f);
    result.viewDistance =
        std::exp(std::log(fromDistance) + (std::log(toDistance) - std::log(fromDistance)) * clamped);
    return result;
}

// 視点の補間アニメーション（0.25秒の滑らかな移動）。
// 中断（Cancel）すると、その時点で表示中の視点に留まる。
// 注視点モード（StartPivot）では、位置を直線補間せず注視点のまわりを
// 円弧で回る（軸方向ビュー切り替え用。途中で注視点までの距離が縮まない）。
struct ViewTransition {
    bool active = false;
    EditorViewState from{};
    EditorViewState to{};
    EditorViewState current{}; // 現在表示中の視点（中断時に留まる位置）
    float elapsed = 0.0f;
    float duration = 0.25f;
    bool usePivot = false;          // 注視点まわりの円弧移動か
    Core::Vec3 pivot{};             // 注視点
    float pivotDistanceFrom = 0.0f; // 開始時の注視点までの距離
    float pivotDistanceTo = 0.0f;   // 終了時の注視点までの距離

    void Start(const EditorViewState& fromState, const EditorViewState& toState,
               float durationSeconds = 0.25f) {
        from = fromState;
        to = toState;
        current = fromState;
        elapsed = 0.0f;
        duration = durationSeconds;
        usePivot = false;
        active = true;
    }

    // 注視点のまわりを回って目標の向きへ移る補間を開始する。
    // 位置は「注視点 - 前方×距離」で毎フレーム決まるため、
    // 注視点は画面中央に保たれる。距離は対数補間する。
    void StartPivot(const EditorViewState& fromState, const EditorViewState& toState,
                    Core::Vec3 pivotPoint, float durationSeconds = 0.25f) {
        Start(fromState, toState, durationSeconds);
        usePivot = true;
        pivot = pivotPoint;
        pivotDistanceFrom = (fromState.position - pivotPoint).Length();
        pivotDistanceTo = (toState.position - pivotPoint).Length();
    }

    void Cancel() { active = false; }

    // 時間を進めて現在の視点を返す。完了したら to を返し active=false になる。
    // 非アクティブ時は最後の視点をそのまま返す（中断位置に留まる）。
    EditorViewState Advance(float deltaTime) {
        if (!active) {
            return current;
        }
        elapsed += std::max(deltaTime, 0.0f);
        const float t = duration > 0.0f ? std::clamp(elapsed / duration, 0.0f, 1.0f) : 1.0f;
        const float eased = t * t * (3.0f - 2.0f * t); // 滑らかな加速・減速
        current = LerpEditorViewState(from, to, eased);
        if (usePivot && t < 1.0f) {
            const float fromDistance = std::max(pivotDistanceFrom, 0.01f);
            const float toDistance = std::max(pivotDistanceTo, 0.01f);
            const float distance = std::exp(
                std::log(fromDistance) + (std::log(toDistance) - std::log(fromDistance)) * eased);
            current.position =
                pivot - Core::ForwardFromYawPitch(current.yaw, current.pitch) * distance;
        }
        if (t >= 1.0f) {
            active = false;
            current = to;
        }
        return current;
    }
};

// 視点の要約文字列（ツールチップ表示用）。
inline std::string FormatEditorViewSummary(const EditorViewState& view) {
    char buffer[160];
    if (view.is2D) {
        std::snprintf(buffer, sizeof(buffer), "2D  center (%.1f, %.1f)  zoom %.1f",
                      view.center2D.x, view.center2D.y, view.orthoHalfHeight);
    } else {
        std::snprintf(buffer, sizeof(buffer), "3D%s  pos (%.1f, %.1f, %.1f)",
                      view.ortho3D ? " ortho" : "", view.position.x, view.position.y,
                      view.position.z);
    }
    return buffer;
}

namespace CameraBookmarkJsonDetail {

// 数値として読めるか（型確認付き。有限でない値も弾く）。
inline bool ReadFiniteNumber(const nlohmann::json& value, float& out) {
    if (!value.is_number()) {
        return false;
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        return false;
    }
    out = static_cast<float>(number);
    return true;
}

// 項目が数値なら読んで上書きする（無ければ既定のまま）。
inline void ReadNumberField(const nlohmann::json& entry, const char* name, float& out) {
    const auto it = entry.find(name);
    if (it != entry.end()) {
        float value = out;
        if (ReadFiniteNumber(*it, value)) {
            out = value;
        }
    }
}

// 数値配列 [x, y, ...] を読む。要素数が足りない・数値でない場合は false。
inline bool ReadNumberArray(const nlohmann::json& entry, const char* name, float* out,
                            std::size_t count) {
    const auto it = entry.find(name);
    if (it == entry.end() || !it->is_array() || it->size() < count) {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (!ReadFiniteNumber((*it)[i], out[i])) {
            return false;
        }
    }
    return true;
}

// 視点1件をJSONから読む。位置が読めない場合は false（その項目を捨てる）。
inline bool ReadEditorViewState(const nlohmann::json& entry, EditorViewState& out) {
    if (!entry.is_object()) {
        return false;
    }
    EditorViewState view;
    const auto modeIt = entry.find("mode");
    view.is2D = modeIt != entry.end() && modeIt->is_string() &&
                modeIt->get<std::string>() == "2d";
    float position[3] = {};
    if (!ReadNumberArray(entry, "position", position, 3)) {
        return false;
    }
    view.position = {position[0], position[1], position[2]};
    ReadNumberField(entry, "yaw", view.yaw);
    ReadNumberField(entry, "pitch", view.pitch);
    // カメラ側の制限（真上・真下まで）に合わせて丸める。
    view.pitch = std::clamp(view.pitch, -1.5707963f, 1.5707963f);
    float center[2] = {view.center2D.x, view.center2D.y};
    if (ReadNumberArray(entry, "center2d", center, 2)) {
        view.center2D = {center[0], center[1]};
    }
    ReadNumberField(entry, "orthoHalfHeight", view.orthoHalfHeight);
    view.orthoHalfHeight = std::clamp(view.orthoHalfHeight, 0.5f, 100.0f);
    // 3D平行投影（旧ファイルに無い項目は透視投影として読む）。
    const auto orthoIt = entry.find("ortho3d");
    view.ortho3D = orthoIt != entry.end() && orthoIt->is_boolean() && orthoIt->get<bool>();
    ReadNumberField(entry, "ortho3dHalfHeight", view.ortho3DHalfHeight);
    view.ortho3DHalfHeight = std::clamp(view.ortho3DHalfHeight, 0.1f, 500.0f);
    // 注視点距離（旧ファイルに無い項目は既定値のまま）。
    ReadNumberField(entry, "viewDistance", view.viewDistance);
    view.viewDistance = std::clamp(view.viewDistance, 0.1f, 1000.0f);
    out = view;
    return true;
}

// 視点1件をJSONへ変換する。
inline nlohmann::json WriteEditorViewState(const EditorViewState& view) {
    nlohmann::json entry;
    entry["mode"] = view.is2D ? "2d" : "3d";
    entry["position"] = {view.position.x, view.position.y, view.position.z};
    entry["yaw"] = view.yaw;
    entry["pitch"] = view.pitch;
    entry["center2d"] = {view.center2D.x, view.center2D.y};
    entry["orthoHalfHeight"] = view.orthoHalfHeight;
    entry["ortho3d"] = view.ortho3D;
    entry["ortho3dHalfHeight"] = view.ortho3DHalfHeight;
    entry["viewDistance"] = view.viewDistance;
    return entry;
}

} // namespace CameraBookmarkJsonDetail

// 全シーン分のブックマークをJSON文字列へ変換する。
// 空のキー（未保存シーン分）と空のシーンは書き出さない。
inline std::string SerializeCameraBookmarks(
    const std::map<std::string, SceneCameraBookmarks>& scenes) {
    nlohmann::json root;
    root["version"] = 1;
    nlohmann::json sceneMap = nlohmann::json::object();
    for (const auto& [key, scene] : scenes) {
        if (key.empty() || IsSceneCameraBookmarksEmpty(scene)) {
            continue;
        }
        nlohmann::json entry;
        nlohmann::json bookmarks = nlohmann::json::array();
        for (const CameraBookmark& bookmark : scene.bookmarks) {
            nlohmann::json item;
            item["name"] = bookmark.name;
            item["view"] = CameraBookmarkJsonDetail::WriteEditorViewState(bookmark.view);
            bookmarks.push_back(item);
        }
        entry["bookmarks"] = bookmarks;
        nlohmann::json slots = nlohmann::json::object();
        for (int slot = 1; slot <= 9; ++slot) {
            const EditorViewState* view = GetBookmarkSlot(scene, slot);
            if (view) {
                slots[std::to_string(slot)] =
                    CameraBookmarkJsonDetail::WriteEditorViewState(*view);
            }
        }
        entry["slots"] = slots;
        sceneMap[key] = entry;
    }
    root["scenes"] = sceneMap;
    return root.dump(2);
}

// JSON文字列を読み込む。壊れたJSON・型違いは false を返し、出力は変更しない
// （呼び出し側は空で起動できる）。項目単位の型違いはその項目だけ捨てる。
inline bool DeserializeCameraBookmarks(
    const std::string& text, std::map<std::string, SceneCameraBookmarks>& outScenes) {
    const nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    const auto scenesIt = root.find("scenes");
    if (scenesIt == root.end() || !scenesIt->is_object()) {
        return false;
    }
    std::map<std::string, SceneCameraBookmarks> loaded;
    for (const auto& sceneItem : scenesIt->items()) {
        if (!sceneItem.value().is_object()) {
            continue;
        }
        SceneCameraBookmarks scene;
        const nlohmann::json& entry = sceneItem.value();
        const auto bookmarksIt = entry.find("bookmarks");
        if (bookmarksIt != entry.end() && bookmarksIt->is_array()) {
            for (const nlohmann::json& item : *bookmarksIt) {
                if (!item.is_object()) {
                    continue;
                }
                const auto nameIt = item.find("name");
                const auto viewIt = item.find("view");
                if (nameIt == item.end() || !nameIt->is_string() || viewIt == item.end()) {
                    continue;
                }
                EditorViewState view;
                if (!CameraBookmarkJsonDetail::ReadEditorViewState(*viewIt, view)) {
                    continue;
                }
                // ファイル内の名前重複も番号付けで解消する。
                AddCameraBookmark(scene, view, nameIt->get<std::string>());
            }
        }
        const auto slotsIt = entry.find("slots");
        if (slotsIt != entry.end() && slotsIt->is_object()) {
            for (const auto& slotItem : slotsIt->items()) {
                int slot = 0;
                try {
                    slot = std::stoi(slotItem.key());
                } catch (...) {
                    continue; // 数値でないキーは捨てる
                }
                EditorViewState view;
                if (CameraBookmarkJsonDetail::ReadEditorViewState(slotItem.value(), view)) {
                    SetBookmarkSlot(scene, slot, view);
                }
            }
        }
        if (!IsSceneCameraBookmarksEmpty(scene)) {
            loaded[sceneItem.key()] = scene;
        }
    }
    outScenes = loaded;
    return true;
}

// UTF-8文字列をバッファへコピーする（文字の途中で切れないよう境界で止める）。
inline void CopyBookmarkTextToBuffer(char* destination, std::size_t destinationSize,
                                     const std::string& source) {
    if (destinationSize == 0) {
        return;
    }
    std::size_t length = std::min(source.size(), destinationSize - 1);
    while (length > 0 && length < source.size() &&
           (static_cast<unsigned char>(source[length]) & 0xC0) == 0x80) {
        --length; // 継続バイトの位置では切らない
    }
    std::memcpy(destination, source.data(), length);
    destination[length] = '\0';
}

// ブックマークポップアップの表示状態。
struct CameraBookmarkUiState {
    char newNameBuffer[128] = {}; // 新規ブックマーク名の入力
    int renameIndex = -1;         // 名前変更中のブックマーク（-1: なし）
    char renameBuffer[128] = {};  // 名前変更の入力
    bool renameFocusPending = false; // 名前変更欄へフォーカスを移す予約
};

// ポップアップ描画の結果（呼び出し側で保存と視点移動を行う）。
struct CameraBookmarkPopupResult {
    bool changed = false;         // ブックマーク/スロットが変わった（保存が必要）
    bool recallRequested = false; // 視点の呼び出しが選ばれた
    EditorViewState recallView{}; // 呼び出す視点
};

// テスト用に主要アイテムの矩形を返す（通常は nullptr を渡す）。
struct CameraBookmarkPopupLayout {
    ImVec2 saveButtonMin{};
    ImVec2 saveButtonMax{};
    std::vector<std::pair<ImVec2, ImVec2>> bookmarkRows;
    std::vector<std::pair<ImVec2, ImVec2>> renameButtons;
    std::vector<std::pair<ImVec2, ImVec2>> deleteButtons;
    ImVec2 renameOkMin{};
    ImVec2 renameOkMax{};
    std::array<std::pair<ImVec2, ImVec2>, 9> slotButtons{};
    ImVec2 slotMenuSaveMin{};
    ImVec2 slotMenuSaveMax{};
};

// ブックマーク一覧ポップアップを描く。呼び出し側が
// ImGui::OpenPopup("CameraBookmarksPopup") で開き、毎フレーム呼ぶ。
// currentView は「現在の視点の保存」に使う今のエディタカメラ状態。
inline CameraBookmarkPopupResult DrawCameraBookmarksPopup(
    SceneCameraBookmarks& scene, const EditorViewState& currentView,
    CameraBookmarkUiState& ui, CameraBookmarkPopupLayout* layout = nullptr) {
    CameraBookmarkPopupResult result;
    if (layout) {
        *layout = CameraBookmarkPopupLayout{};
    }
    if (!ImGui::BeginPopup("CameraBookmarksPopup")) {
        ui.renameIndex = -1;
        ui.renameFocusPending = false;
        return result;
    }

    ImGui::TextUnformatted("Camera Bookmarks");
    ImGui::Separator();

    // 現在の視点を保存する（名前は任意。空なら自動名）。
    ImGui::SetNextItemWidth(190.0f);
    ImGui::InputTextWithHint("##NewBookmarkName", "Name (optional)", ui.newNameBuffer,
                             sizeof(ui.newNameBuffer));
    ItemTip(kTipBookmarkName);
    ImGui::SameLine();
    if (ImGui::Button("Save Current View")) {
        AddCameraBookmark(scene, currentView, ui.newNameBuffer);
        ui.newNameBuffer[0] = '\0';
        result.changed = true;
    }
    if (layout) {
        layout->saveButtonMin = ImGui::GetItemRectMin();
        layout->saveButtonMax = ImGui::GetItemRectMax();
    }
    ItemTip(kTipBookmarkSaveCurrent);
    ImGui::Separator();

    // 名前付きブックマーク一覧。
    if (scene.bookmarks.empty()) {
        ImGui::TextDisabled("No bookmarks for this scene yet.");
    } else {
        const float rowHeight = ImGui::GetFrameHeightWithSpacing();
        const float listHeight =
            std::min(static_cast<float>(scene.bookmarks.size()), 8.0f) * rowHeight + 8.0f;
        if (ImGui::BeginChild("BookmarkList", {380.0f, listHeight},
                              ImGuiChildFlags_Borders)) {
            for (std::size_t i = 0; i < scene.bookmarks.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ui.renameIndex == static_cast<int>(i)) {
                    // 名前変更中: 入力欄と確定/取り消しを出す。
                    if (ui.renameFocusPending) {
                        ImGui::SetKeyboardFocusHere();
                        ui.renameFocusPending = false;
                    }
                    ImGui::SetNextItemWidth(170.0f);
                    const bool entered = ImGui::InputText(
                        "##RenameBookmark", ui.renameBuffer, sizeof(ui.renameBuffer),
                        ImGuiInputTextFlags_EnterReturnsTrue);
                    ItemTip(kTipBookmarkName);
                    ImGui::SameLine();
                    const bool okClicked = ImGui::SmallButton("OK");
                    if (layout) {
                        layout->renameOkMin = ImGui::GetItemRectMin();
                        layout->renameOkMax = ImGui::GetItemRectMax();
                    }
                    ItemTip(kTipConfirmButton);
                    ImGui::SameLine();
                    const bool cancelClicked = ImGui::SmallButton("Cancel");
                    ItemTip(kTipDialogCancel);
                    if (entered || okClicked) {
                        if (!RenameCameraBookmark(scene, static_cast<int>(i),
                                                  ui.renameBuffer)
                                 .empty()) {
                            result.changed = true;
                        }
                        ui.renameIndex = -1;
                    } else if (cancelClicked) {
                        ui.renameIndex = -1;
                    }
                } else {
                    const CameraBookmark& bookmark = scene.bookmarks[i];
                    if (ImGui::Selectable(bookmark.name.c_str(), false, 0, {190.0f, 0.0f})) {
                        result.recallRequested = true;
                        result.recallView = bookmark.view;
                        ImGui::CloseCurrentPopup();
                    }
                    if (layout) {
                        layout->bookmarkRows.push_back(
                            {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                        ImGui::SetTooltip("%s\nクリックするとカメラがここへ移動します。",
                                          FormatEditorViewSummary(bookmark.view).c_str());
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Rename")) {
                        ui.renameIndex = static_cast<int>(i);
                        CopyBookmarkTextToBuffer(ui.renameBuffer, sizeof(ui.renameBuffer),
                                                 bookmark.name);
                        ui.renameFocusPending = true;
                    }
                    if (layout) {
                        layout->renameButtons.push_back(
                            {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
                    }
                    ItemTip(kTipBookmarkRename);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Delete")) {
                        RemoveCameraBookmark(scene, static_cast<int>(i));
                        result.changed = true;
                        ImGui::PopID();
                        break; // 添字がずれるためこのフレームの描画を終える
                    }
                    if (layout) {
                        layout->deleteButtons.push_back(
                            {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()});
                    }
                    ItemTip(kTipBookmarkDelete);
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    ImGui::Separator();

    // スロット1〜9（クリックで呼び出し、右クリックで保存/消去）。
    ImGui::TextUnformatted("Slots");
    ImGui::SameLine();
    ImGui::TextDisabled("(click: recall, right-click: save / clear)");
    for (int slot = 1; slot <= 9; ++slot) {
        if (slot > 1) {
            ImGui::SameLine();
        }
        ImGui::PushID(slot);
        const EditorViewState* slotView = GetBookmarkSlot(scene, slot);
        char label[8];
        std::snprintf(label, sizeof(label), "%d", slot);
        const bool occupied = slotView != nullptr;
        if (occupied) {
            ImGui::PushStyleColor(ImGuiCol_Button, {0.30f, 0.45f, 0.70f, 1.0f});
        }
        if (ImGui::Button(label, {30.0f, 0.0f}) && occupied) {
            result.recallRequested = true;
            result.recallView = *slotView;
            ImGui::CloseCurrentPopup();
        }
        if (occupied) {
            ImGui::PopStyleColor();
        }
        if (layout) {
            layout->slotButtons[static_cast<std::size_t>(slot - 1)] = {
                ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            if (occupied) {
                ImGui::SetTooltip("スロット %d: %s\nクリックで呼び出し。右クリックで操作メニュー。",
                                  slot, FormatEditorViewSummary(*slotView).c_str());
            } else {
                ImGui::SetTooltip("スロット %d は空です。\n右クリックメニューから現在の視点を保存できます。",
                                  slot);
            }
        }
        if (ImGui::BeginPopupContextItem("SlotContext")) {
            if (ImGui::MenuItem("Save Current View")) {
                SetBookmarkSlot(scene, slot, currentView);
                result.changed = true;
            }
            if (layout) {
                layout->slotMenuSaveMin = ImGui::GetItemRectMin();
                layout->slotMenuSaveMax = ImGui::GetItemRectMax();
            }
            ItemTip(kTipBookmarkSlotSave);
            if (ImGui::MenuItem("Recall", nullptr, false, occupied)) {
                result.recallRequested = true;
                result.recallView = *slotView;
                ImGui::CloseCurrentPopup();
            }
            ItemTip(kTipBookmarkSlotRecall);
            if (ImGui::MenuItem("Clear", nullptr, false, occupied)) {
                ClearBookmarkSlot(scene, slot);
                result.changed = true;
            }
            ItemTip(kTipBookmarkSlotClear);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::TextDisabled("Shortcuts: Ctrl+1..9 save slot, 1..9 recall slot.\n"
                        "Bindings can be changed in Edit > Shortcuts...");

    ImGui::EndPopup();
    return result;
}

} // namespace MuDX::Editor
