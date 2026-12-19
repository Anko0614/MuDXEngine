#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace MuDX::Editor {

// シーンJSONスナップショット方式のUndo/Redo履歴。
// 数値ドラッグのような連続操作を「1操作=1Undo」にまとめる集約規則を持つ:
// 操作中（interactionActive）は確定せず、操作が終わった時点で
// 最後に確定した状態と異なる場合だけ、直前の状態を1件積む。
// 描画やシーン本体には依存しない（確定判定を単体テストできるようにするため）。
//
// 各履歴エントリは「その状態から次の状態へ進んだ操作のラベル」を持つ。
// 履歴パネルでは、Undo側エントリのラベルを古い順に並べたものが
// 操作の時系列になり、現在位置はUndo件数と一致する。
// Redo側エントリのラベルは「その状態へ進む操作」を表す。
//
// エントリはシーンJSONに含まれない補助状態（auxiliary）も一緒に持てる。
// 共有マテリアルアセットの内容のように、シーンファイル外の状態を
// Undoで戻すために使う。補助状態は不透明な文字列として扱い、
// シーンJSONと補助状態のどちらかが変われば履歴へ積む。
class UndoHistory {
public:
    static constexpr std::size_t kMaxUndoEntries = 100;

    struct Entry {
        std::string json;
        // この状態から次の状態へ進んだ操作の表示名（履歴パネル用）。
        std::string label;
        // シーンJSON外の補助状態（共有マテリアルの内容など）。
        std::string auxiliary;
    };

    // 履歴を空にし、現在の状態を確定済みとして記録する（シーン切り替え時）。
    void Reset(std::string currentJson, std::string auxiliary = {}) {
        m_undoStack.clear();
        m_redoStack.clear();
        m_lastCommitted = std::move(currentJson);
        m_lastCommittedAuxiliary = std::move(auxiliary);
        m_droppedOldest = false;
    }

    // フレーム末尾に呼ぶ。変化があれば直前の確定状態をUndoへ1件積み、
    // 現在の状態を確定済みにする。確定したら true を返す。
    // Play中と操作中（ドラッグ・ギズモ・文字入力）は確定しない。
    // 変化のない操作（ドラッグして元の値に戻す等）では履歴に積まない。
    // label は「直前の状態から現在の状態へ進んだ操作」の表示名。
    bool CommitIfChanged(bool playing, bool interactionActive,
                         const std::string& currentJson,
                         const std::string& label = "編集",
                         const std::string& auxiliary = {}) {
        if (playing || interactionActive) {
            return false;
        }
        if (currentJson == m_lastCommitted && auxiliary == m_lastCommittedAuxiliary) {
            return false;
        }
        PushUndoEntry(Entry{m_lastCommitted, label, m_lastCommittedAuxiliary});
        m_redoStack.clear();
        m_lastCommitted = currentJson;
        m_lastCommittedAuxiliary = auxiliary;
        return true;
    }

    // 明示的にスナップショットをUndoへ積む（Copy to Edit Sceneの書き戻し用）。
    // Redoは消去する。確定済み状態は呼び出し側で SetLastCommitted する。
    void PushSnapshot(std::string json, const std::string& label = "編集",
                      std::string auxiliary = {}) {
        PushUndoEntry(Entry{std::move(json), label, std::move(auxiliary)});
        m_redoStack.clear();
    }

    void SetLastCommitted(std::string json, std::string auxiliary = {}) {
        m_lastCommitted = std::move(json);
        m_lastCommittedAuxiliary = std::move(auxiliary);
    }
    const std::string& LastCommitted() const { return m_lastCommitted; }
    const std::string& LastCommittedAuxiliary() const { return m_lastCommittedAuxiliary; }

    // 全スナップショットへ変換を適用する（アセット操作の参照追随用）。
    // ファイル操作自体は Undo 対象にせず、過去の状態へ戻っても
    // 新しいパスを指し続けるようにする。
    template <typename Transform>
    void TransformSnapshots(Transform&& transform) {
        for (Entry& entry : m_undoStack) {
            transform(entry.json);
        }
        for (Entry& entry : m_redoStack) {
            transform(entry.json);
        }
        transform(m_lastCommitted);
    }

    // 全スナップショットの補助状態へ変換を適用する（アセット操作の
    // 参照追随と、マテリアル編集開始時の基準状態の挿入に使う）。
    template <typename Transform>
    void TransformAuxiliary(Transform&& transform) {
        for (Entry& entry : m_undoStack) {
            transform(entry.auxiliary);
        }
        for (Entry& entry : m_redoStack) {
            transform(entry.auxiliary);
        }
        transform(m_lastCommittedAuxiliary);
    }

    bool CanUndo() const { return !m_undoStack.empty(); }
    bool CanRedo() const { return !m_redoStack.empty(); }
    std::size_t UndoCount() const { return m_undoStack.size(); }
    std::size_t RedoCount() const { return m_redoStack.size(); }

    // 上限で古い履歴を切り捨てたことがあるか（パネルの省略表示用）。
    bool DroppedOldest() const { return m_droppedOldest; }

    // 履歴パネル用の操作ラベル列。Undo側は古い順（時系列）、
    // Redo側は次に進む操作から順に返す。
    // 現在位置は UndoCount()（0 = 開始状態）になる。
    std::vector<std::string> UndoLabels() const {
        std::vector<std::string> labels;
        labels.reserve(m_undoStack.size());
        for (const Entry& entry : m_undoStack) {
            labels.push_back(entry.label);
        }
        return labels;
    }
    std::vector<std::string> RedoLabels() const {
        std::vector<std::string> labels;
        labels.reserve(m_redoStack.size());
        for (auto it = m_redoStack.rbegin(); it != m_redoStack.rend(); ++it) {
            labels.push_back(it->label);
        }
        return labels;
    }

    // Undoで戻る先のJSON（無ければ nullptr）。適用に成功したら
    // ConfirmUndo で履歴を進める（失敗時に履歴を壊さないため2段階にしている）。
    const std::string* UndoTarget() const {
        return m_undoStack.empty() ? nullptr : &m_undoStack.back().json;
    }
    // Undoで戻る先の補助状態（無ければ nullptr）。
    const std::string* UndoTargetAuxiliary() const {
        return m_undoStack.empty() ? nullptr : &m_undoStack.back().auxiliary;
    }
    void ConfirmUndo(const std::string& currentJson,
                     const std::string& currentAuxiliary = {}) {
        if (m_undoStack.empty()) {
            return;
        }
        // 進んだ操作のラベルはRedo側へ引き継ぐ（Redoで同じ操作名を出すため）。
        m_redoStack.push_back(Entry{currentJson, m_undoStack.back().label, currentAuxiliary});
        m_lastCommitted = m_undoStack.back().json;
        m_lastCommittedAuxiliary = m_undoStack.back().auxiliary;
        m_undoStack.pop_back();
    }

    const std::string* RedoTarget() const {
        return m_redoStack.empty() ? nullptr : &m_redoStack.back().json;
    }
    const std::string* RedoTargetAuxiliary() const {
        return m_redoStack.empty() ? nullptr : &m_redoStack.back().auxiliary;
    }
    void ConfirmRedo(const std::string& currentJson,
                     const std::string& currentAuxiliary = {}) {
        if (m_redoStack.empty()) {
            return;
        }
        PushUndoEntry(Entry{currentJson, m_redoStack.back().label, currentAuxiliary});
        m_lastCommitted = m_redoStack.back().json;
        m_lastCommittedAuxiliary = m_redoStack.back().auxiliary;
        m_redoStack.pop_back();
    }

    // 複数段の移動先JSON。delta は負でUndo方向、正でRedo方向の段数。
    // 移動できない場合（0段・範囲外）は nullptr を返す。
    const std::string* JumpTarget(int delta) const {
        const Entry* entry = JumpEntry(delta);
        return entry != nullptr ? &entry->json : nullptr;
    }
    // 複数段の移動先の補助状態。
    const std::string* JumpTargetAuxiliary(int delta) const {
        const Entry* entry = JumpEntry(delta);
        return entry != nullptr ? &entry->auxiliary : nullptr;
    }

    // JumpTarget の適用に成功したら呼ぶ。delta 段ぶん履歴を進める。
    // 途中の状態は確定済み状態として引き継ぐため、1段ずつ確定する。
    void ConfirmJump(int delta, const std::string& currentJson,
                     const std::string& currentAuxiliary = {}) {
        std::string current = currentJson;
        std::string currentAux = currentAuxiliary;
        if (delta < 0) {
            for (int i = 0; i < -delta; ++i) {
                ConfirmUndo(current, currentAux);
                current = m_lastCommitted;
                currentAux = m_lastCommittedAuxiliary;
            }
        } else if (delta > 0) {
            for (int i = 0; i < delta; ++i) {
                ConfirmRedo(current, currentAux);
                current = m_lastCommitted;
                currentAux = m_lastCommittedAuxiliary;
            }
        }
    }

private:
    const Entry* JumpEntry(int delta) const {
        if (delta < 0) {
            const std::size_t steps = static_cast<std::size_t>(-delta);
            if (steps > m_undoStack.size()) {
                return nullptr;
            }
            return &m_undoStack[m_undoStack.size() - steps];
        }
        if (delta > 0) {
            const std::size_t steps = static_cast<std::size_t>(delta);
            if (steps > m_redoStack.size()) {
                return nullptr;
            }
            return &m_redoStack[m_redoStack.size() - steps];
        }
        return nullptr;
    }

    void PushUndoEntry(Entry entry) {
        m_undoStack.push_back(std::move(entry));
        if (m_undoStack.size() > kMaxUndoEntries) {
            m_undoStack.erase(m_undoStack.begin());
            m_droppedOldest = true;
        }
    }

    std::vector<Entry> m_undoStack;
    std::vector<Entry> m_redoStack;
    std::string m_lastCommitted;          // 最後に確定した編集状態
    std::string m_lastCommittedAuxiliary; // 最後に確定した補助状態
    bool m_droppedOldest = false;
};

} // namespace MuDX::Editor
