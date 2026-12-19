#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "../Engine/Material.h"
#include "nlohmann/json.hpp"

namespace MuDX::Editor {

// 共有マテリアルアセット（.material.json）の編集セッション。
//
// 編集の扱い:
// - 編集中（ドラッグ中など）はプレビューとして描画へ反映するだけで、
//   ファイルは書き換えない。
// - 確定時（ドラッグ終了など）にファイルを原子書き込みで保存し、
//   Undo履歴の補助状態にも記録する。マテリアルの編集はシーン保存を
//   待たずファイルへ即時保存される。
// - Undo/Redo時は補助状態の内容でファイルを書き戻す。書き込みに
//   失敗した場合は部分適用を避けるため、書き込み済みのファイルを
//   元の内容へ戻して失敗を返す（呼び出し側はUndo自体を中止する）。
// - 作成したマテリアルファイル自体はUndoで消えない（割り当ては戻る）。
//
// 補助状態の形式は {"materials": {パス: マテリアルJSON}}。
// マテリアルを初めて編集対象にした時点で「編集前の内容」を基準として
// 全履歴スナップショットへ挿入し、どの時点へ戻っても編集前の内容へ
// 復元できるようにする（InsertBaseline）。
//
// ファイル読み書きはコールバックで受ける（単体テストで差し替えられる
// ようにするため）。パスはアセット相対パス。
class MaterialEditSession {
public:
    // readFile: 内容を text へ入れて true。writeFile: 原子書き込みで true。
    std::function<bool(const std::string& path, std::string& text)> readFile;
    std::function<bool(const std::string& path, const std::string& text)> writeFile;

    void Reset() {
        m_tracked.clear();
        m_hasPreview = false;
        m_previewPath.clear();
    }

    // マテリアルを編集対象にする。ファイルから現在の内容を読み、
    // 追跡対象へ入れる。初めて追跡する場合は isNewTracking を true にし、
    // baseline へ「編集前の内容」を入れる（呼び出し側が全履歴
    // スナップショットの補助状態へ InsertBaseline で挿入すること）。
    // 既に追跡中の場合はプレビューがあればその値を返す。
    // 読み込めない場合は false。
    bool BeginTracking(const std::string& path, Engine::MaterialData& outCurrent,
                       Engine::MaterialData& baseline, bool& isNewTracking) {
        isNewTracking = false;
        const auto it = m_tracked.find(path);
        if (it != m_tracked.end()) {
            outCurrent = (m_hasPreview && m_previewPath == path) ? m_previewData : it->second;
            baseline = it->second;
            return true;
        }
        std::string text;
        Engine::MaterialData data;
        if (!readFile || !readFile(path, text) || !Engine::ParseMaterialJson(text, data)) {
            return false;
        }
        m_tracked[path] = data;
        outCurrent = data;
        baseline = data;
        isNewTracking = true;
        return true;
    }

    // マテリアルを作成・上書きする（Create Material 用）。ファイルへ書き、
    // 追跡対象へ入れる。既存ファイルがあり追跡対象でない場合は、
    // 上書き前の内容を baseline にする（Undoで戻せるようにするため）。
    // ファイルが無かった場合は作成した内容自体を baseline にする
    // （Undoでは割り当てだけが戻り、ファイルは残る）。
    bool CreateMaterial(const std::string& path, const Engine::MaterialData& data,
                        Engine::MaterialData& baseline, bool& isNewTracking) {
        isNewTracking = m_tracked.find(path) == m_tracked.end();
        baseline = data;
        if (isNewTracking && readFile) {
            std::string text;
            Engine::MaterialData existing;
            if (readFile(path, text) && Engine::ParseMaterialJson(text, existing)) {
                baseline = existing;
            }
        }
        if (!writeFile || !writeFile(path, Engine::SerializeMaterialJson(data))) {
            return false;
        }
        m_tracked[path] = data;
        if (m_hasPreview && m_previewPath == path) {
            m_hasPreview = false;
            m_previewPath.clear();
        }
        return true;
    }

    // 編集中のプレビュー値を設定する（ファイルへは書かない）。
    void SetPreview(const std::string& path, const Engine::MaterialData& data) {
        m_hasPreview = true;
        m_previewPath = path;
        m_previewData = data;
    }
    bool HasPreview() const { return m_hasPreview; }
    const std::string& PreviewPath() const { return m_previewPath; }
    const Engine::MaterialData& PreviewData() const { return m_previewData; }

    // プレビューを確定する。ファイルへ原子書き込みし、追跡状態を更新する。
    // 内容が確定済みと同じ場合は書き込みを省く。書き込みに失敗した場合は
    // false（プレビューは破棄する）。
    bool CommitPreview() {
        if (!m_hasPreview) {
            return true;
        }
        const std::string path = m_previewPath;
        const Engine::MaterialData data = m_previewData;
        m_hasPreview = false;
        m_previewPath.clear();
        const auto it = m_tracked.find(path);
        if (it != m_tracked.end() &&
            Engine::SerializeMaterialJson(it->second) == Engine::SerializeMaterialJson(data)) {
            return true;
        }
        if (!writeFile || !writeFile(path, Engine::SerializeMaterialJson(data))) {
            return false;
        }
        m_tracked[path] = data;
        return true;
    }

    // プレビューを破棄する（確定済みの内容へ戻す）。
    void DiscardPreview() {
        m_hasPreview = false;
        m_previewPath.clear();
    }

    // 追跡中のマテリアルの確定済み内容（無ければ nullptr）。
    const Engine::MaterialData* TrackedData(const std::string& path) const {
        const auto it = m_tracked.find(path);
        return it != m_tracked.end() ? &it->second : nullptr;
    }
    std::vector<std::string> TrackedPaths() const {
        std::vector<std::string> paths;
        paths.reserve(m_tracked.size());
        for (const auto& [path, data] : m_tracked) {
            (void)data;
            paths.push_back(path);
        }
        return paths;
    }

    // パスを追跡対象から外す（削除時など）。
    void ForgetPath(const std::string& path) {
        m_tracked.erase(path);
        if (m_hasPreview && m_previewPath == path) {
            DiscardPreview();
        }
    }

    // 追跡中の全マテリアルの確定済み内容を補助状態JSONへ変換する。
    std::string AuxiliaryJson() const {
        nlohmann::json materials = nlohmann::json::object();
        for (const auto& [path, data] : m_tracked) {
            materials[path] = Engine::MaterialToJson(data);
        }
        nlohmann::json root;
        root["materials"] = std::move(materials);
        return root.dump();
    }

    // 補助状態JSONを適用する（Undo/Redo時）。内容が異なるマテリアルだけ
    // ファイルへ書き戻す。途中で書き込みに失敗した場合は、書き込み済みの
    // ファイルを元の内容へ戻して false を返す（追跡状態は変更しない）。
    bool ApplyAuxiliaryJson(const std::string& auxiliary) {
        std::map<std::string, Engine::MaterialData> target;
        if (!ParseAuxiliary(auxiliary, target)) {
            return false;
        }
        struct PendingWrite {
            std::string path;
            Engine::MaterialData data;
            std::string previousText; // 失敗時の巻き戻し用（追跡外は空）
            bool hadPrevious = false;
        };
        std::vector<PendingWrite> writes;
        for (const auto& [path, data] : target) {
            const auto it = m_tracked.find(path);
            if (it != m_tracked.end() &&
                Engine::SerializeMaterialJson(it->second) ==
                    Engine::SerializeMaterialJson(data)) {
                continue;
            }
            PendingWrite write;
            write.path = path;
            write.data = data;
            if (it != m_tracked.end()) {
                write.previousText = Engine::SerializeMaterialJson(it->second);
                write.hadPrevious = true;
            }
            writes.push_back(std::move(write));
        }
        std::size_t done = 0;
        for (const PendingWrite& write : writes) {
            if (!writeFile || !writeFile(write.path, Engine::SerializeMaterialJson(write.data))) {
                // 書き込み済みを元の内容へ戻す（最善努力）。
                for (std::size_t i = 0; i < done; ++i) {
                    if (writes[i].hadPrevious) {
                        writeFile(writes[i].path, writes[i].previousText);
                    }
                }
                return false;
            }
            ++done;
        }
        for (const PendingWrite& write : writes) {
            m_tracked[write.path] = write.data;
        }
        DiscardPreview();
        return true;
    }

    // 補助状態JSONへ基準状態（path の編集前の内容）を挿入する。
    // 既にそのパスが含まれる場合は変えない。既存の項目は
    // マテリアルとして読み直して正規化する（文字列比較の安定のため）。
    static std::string InsertBaseline(const std::string& auxiliary, const std::string& path,
                                      const Engine::MaterialData& baseline) {
        std::map<std::string, Engine::MaterialData> materials;
        ParseAuxiliary(auxiliary, materials);
        if (materials.find(path) == materials.end()) {
            materials[path] = baseline;
        }
        nlohmann::json object = nlohmann::json::object();
        for (const auto& [materialPath, data] : materials) {
            object[materialPath] = Engine::MaterialToJson(data);
        }
        nlohmann::json root;
        root["materials"] = std::move(object);
        return root.dump();
    }

    // アセット操作（改名・移動）の参照追随。追跡中のキーと各マテリアルの
    // テクスチャパスを remap で書き換える。remap は「書き換えたら true」。
    void RemapPaths(const std::function<bool(std::string&)>& remap) {
        std::map<std::string, Engine::MaterialData> remapped;
        for (auto& [path, data] : m_tracked) {
            std::string newPath = path;
            remap(newPath);
            RemapMaterialTexturePaths(data, remap);
            remapped[newPath] = data;
        }
        m_tracked = std::move(remapped);
        if (m_hasPreview) {
            remap(m_previewPath);
            RemapMaterialTexturePaths(m_previewData, remap);
        }
    }

    // 補助状態JSONから指定パスの項目を取り除く（マテリアル削除時。
    // Undoで削除済みファイルが復活しないようにするため）。
    static std::string ErasePath(const std::string& auxiliary, const std::string& path) {
        std::map<std::string, Engine::MaterialData> materials;
        if (!ParseAuxiliary(auxiliary, materials)) {
            return auxiliary;
        }
        materials.erase(path);
        nlohmann::json object = nlohmann::json::object();
        for (const auto& [materialPath, data] : materials) {
            object[materialPath] = Engine::MaterialToJson(data);
        }
        nlohmann::json root;
        root["materials"] = std::move(object);
        return root.dump();
    }

    // 補助状態JSON内のパス（キーとテクスチャパス）を書き換える。
    static std::string RemapAuxiliaryPaths(
        const std::string& auxiliary,
        const std::function<bool(std::string&)>& remap) {
        std::map<std::string, Engine::MaterialData> materials;
        if (!ParseAuxiliary(auxiliary, materials)) {
            return auxiliary;
        }
        nlohmann::json object = nlohmann::json::object();
        for (auto& [path, data] : materials) {
            std::string newPath = path;
            remap(newPath);
            RemapMaterialTexturePaths(data, remap);
            object[newPath] = Engine::MaterialToJson(data);
        }
        nlohmann::json root;
        root["materials"] = std::move(object);
        return root.dump();
    }

private:
    static void RemapMaterialTexturePaths(Engine::MaterialData& data,
                                          const std::function<bool(std::string&)>& remap) {
        remap(data.baseColorTexturePath);
        remap(data.normalTexturePath);
        remap(data.roughnessTexturePath);
        remap(data.metallicTexturePath);
        remap(data.ambientOcclusionTexturePath);
        remap(data.emissiveTexturePath);
    }

    // 補助状態JSONを読む。空文字列は「追跡対象なし」として true。
    // 形式が壊れている場合は false（読めた項目は out へ入れる）。
    static bool ParseAuxiliary(const std::string& auxiliary,
                               std::map<std::string, Engine::MaterialData>& out) {
        out.clear();
        if (auxiliary.empty()) {
            return true;
        }
        const nlohmann::json json = nlohmann::json::parse(auxiliary, nullptr, false);
        if (json.is_discarded() || !json.is_object()) {
            return false;
        }
        const auto it = json.find("materials");
        if (it == json.end() || !it->is_object()) {
            return true; // materials が無ければ追跡対象なし
        }
        for (const auto& [path, value] : it->items()) {
            Engine::MaterialData data;
            if (Engine::MaterialFromJson(value, data)) {
                out[path] = data;
            }
        }
        return true;
    }

    std::map<std::string, Engine::MaterialData> m_tracked; // 確定済み内容
    bool m_hasPreview = false;
    std::string m_previewPath;
    Engine::MaterialData m_previewData;
};

} // namespace MuDX::Editor
