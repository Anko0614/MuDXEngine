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
class UndoHistory {
public:
    static constexpr std::size_t kMaxUndoEntries = 100;

    // 履歴を空にし、現在の状態を確定済みとして記録する（シーン切り替え時）。
    void Reset(std::string currentJson) {
        m_undoStack.clear();
        m_redoStack.clear();
        m_lastCommitted = std::move(currentJson);
    }

    // フレーム末尾に呼ぶ。変化があれば直前の確定状態をUndoへ1件積み、
    // 現在の状態を確定済みにする。確定したら true を返す。
    // Play中と操作中（ドラッグ・ギズモ・文字入力）は確定しない。
    // 変化のない操作（ドラッグして元の値に戻す等）では履歴に積まない。
    bool CommitIfChanged(bool playing, bool interactionActive,
                         const std::string& currentJson) {
        if (playing || interactionActive) {
            return false;
        }
        if (currentJson == m_lastCommitted) {
            return false;
        }
        PushUndoEntry(m_lastCommitted);
        m_redoStack.clear();
        m_lastCommitted = currentJson;
        return true;
    }

    // 明示的にスナップショットをUndoへ積む（Copy to Edit Sceneの書き戻し用）。
    // Redoは消去する。確定済み状態は呼び出し側で SetLastCommitted する。
    void PushSnapshot(std::string json) {
        PushUndoEntry(std::move(json));
        m_redoStack.clear();
    }

    void SetLastCommitted(std::string json) { m_lastCommitted = std::move(json); }
    const std::string& LastCommitted() const { return m_lastCommitted; }

    // 全スナップショットへ変換を適用する（アセット操作の参照追随用）。
    // ファイル操作自体は Undo 対象にせず、過去の状態へ戻っても
    // 新しいパスを指し続けるようにする。
    template <typename Transform>
    void TransformSnapshots(Transform&& transform) {
        for (std::string& json : m_undoStack) {
            transform(json);
        }
        for (std::string& json : m_redoStack) {
            transform(json);
        }
        transform(m_lastCommitted);
    }

    bool CanUndo() const { return !m_undoStack.empty(); }
    bool CanRedo() const { return !m_redoStack.empty(); }
    std::size_t UndoCount() const { return m_undoStack.size(); }
    std::size_t RedoCount() const { return m_redoStack.size(); }

    // Undoで戻る先のJSON（無ければ nullptr）。適用に成功したら
    // ConfirmUndo で履歴を進める（失敗時に履歴を壊さないため2段階にしている）。
    const std::string* UndoTarget() const {
        return m_undoStack.empty() ? nullptr : &m_undoStack.back();
    }
    void ConfirmUndo(const std::string& currentJson) {
        if (m_undoStack.empty()) {
            return;
        }
        m_redoStack.push_back(currentJson);
        m_lastCommitted = m_undoStack.back();
        m_undoStack.pop_back();
    }

    const std::string* RedoTarget() const {
        return m_redoStack.empty() ? nullptr : &m_redoStack.back();
    }
    void ConfirmRedo(const std::string& currentJson) {
        if (m_redoStack.empty()) {
            return;
        }
        PushUndoEntry(currentJson);
        m_lastCommitted = m_redoStack.back();
        m_redoStack.pop_back();
    }

private:
    void PushUndoEntry(std::string json) {
        m_undoStack.push_back(std::move(json));
        if (m_undoStack.size() > kMaxUndoEntries) {
            m_undoStack.erase(m_undoStack.begin());
        }
    }

    std::vector<std::string> m_undoStack;
    std::vector<std::string> m_redoStack;
    std::string m_lastCommitted; // 最後に確定した編集状態
};

} // namespace MuDX::Editor
