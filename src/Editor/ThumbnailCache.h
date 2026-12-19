#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace MuDX::Editor {

// アセットファイルの更新情報。サムネイルキャッシュの鮮度判定に使う。
struct ThumbnailFileStamp {
    std::int64_t writeTimeTicks = 0; // 最終更新時刻（file_clock の tick 数）
    std::uint64_t fileSize = 0;      // ファイルサイズ（バイト）
    bool valid = false;              // 取得に成功したか

    bool operator==(const ThumbnailFileStamp& other) const {
        return valid == other.valid && writeTimeTicks == other.writeTimeTicks &&
               fileSize == other.fileSize;
    }
    bool operator!=(const ThumbnailFileStamp& other) const { return !(*this == other); }
};

enum class ThumbnailState {
    Missing,    // 未生成（生成待ちにも入っていない）
    Queued,     // 生成待ち
    Generating, // 生成中（生成処理へ渡し済み）
    Ready,      // 生成済み
    Failed,     // 生成失敗（同じ更新情報では再試行しない）
};

struct ThumbnailRequest {
    std::string path; // プロジェクト基準の相対パス
    ThumbnailFileStamp stamp;
};

// サムネイル生成の待ち行列と状態管理（描画API・GPUリソースには触れない）。
// 表示が必要になったアセットだけ Request され、呼び出し側がフレームごとに
// TakeNext で少しずつ取り出して生成する。ファイルが変わると再生成待ちになる。
class ThumbnailWorkQueue {
public:
    // 生成を依頼する。既に生成済み・生成待ち・生成失敗（同じ更新情報）の場合は
    // 何もせず false を返す。更新情報が変わっていれば再生成待ちにして true。
    bool Request(const std::string& path, const ThumbnailFileStamp& stamp) {
        const auto it = m_entries.find(path);
        if (it == m_entries.end()) {
            m_entries.emplace(path, Entry{stamp, ThumbnailState::Queued});
            Enqueue(path, stamp);
            return true;
        }
        Entry& entry = it->second;
        if (entry.stamp != stamp) {
            entry.stamp = stamp;
            entry.state = ThumbnailState::Queued;
            Enqueue(path, stamp);
            return true;
        }
        if (entry.state == ThumbnailState::Missing) {
            entry.state = ThumbnailState::Queued;
            Enqueue(path, stamp);
            return true;
        }
        return false;
    }

    // 生成待ちを1件取り出す（状態は Generating になる）。無ければ nullopt。
    std::optional<ThumbnailRequest> TakeNext() {
        while (!m_queue.empty()) {
            ThumbnailRequest request = m_queue.front();
            m_queue.pop_front();
            const auto it = m_entries.find(request.path);
            if (it == m_entries.end() || it->second.state != ThumbnailState::Queued ||
                it->second.stamp != request.stamp) {
                continue; // 古い依頼は読み飛ばす
            }
            it->second.state = ThumbnailState::Generating;
            return request;
        }
        return std::nullopt;
    }

    // 生成結果を確定する。生成中にファイルが変わっていた場合（currentStamp が
    // generatedStamp と違う場合）は結果を捨て、新しい更新情報で再生成待ちに
    // して false を返す。確定できたら true。
    bool Complete(const std::string& path, const ThumbnailFileStamp& generatedStamp,
                  bool success, const ThumbnailFileStamp& currentStamp) {
        const auto it = m_entries.find(path);
        if (it == m_entries.end()) {
            return false;
        }
        Entry& entry = it->second;
        if (entry.stamp != generatedStamp || currentStamp != generatedStamp) {
            entry.stamp = currentStamp;
            entry.state = ThumbnailState::Queued;
            Enqueue(path, currentStamp);
            return false;
        }
        entry.state = success ? ThumbnailState::Ready : ThumbnailState::Failed;
        return true;
    }

    // 記録を捨てて次回依頼で再生成させる（インポート設定変更時など、
    // ファイル自体の更新情報が変わらない場合に使う）。
    void Invalidate(const std::string& path) {
        m_entries.erase(path);
    }

    // 生成中（Generating）の依頼を生成待ちへ戻す。非同期デコードの完了待ちなど、
    // 生成を次フレーム以降へ持ち越したい場合に使う。状態が Generating で
    // なければ何もしない。
    void Requeue(const std::string& path) {
        const auto it = m_entries.find(path);
        if (it == m_entries.end() || it->second.state != ThumbnailState::Generating) {
            return;
        }
        it->second.state = ThumbnailState::Queued;
        Enqueue(path, it->second.stamp);
    }

    bool IsReady(const std::string& path, const ThumbnailFileStamp& stamp) const {
        const auto it = m_entries.find(path);
        return it != m_entries.end() && it->second.state == ThumbnailState::Ready &&
               it->second.stamp == stamp;
    }

    bool IsFailed(const std::string& path, const ThumbnailFileStamp& stamp) const {
        const auto it = m_entries.find(path);
        return it != m_entries.end() && it->second.state == ThumbnailState::Failed &&
               it->second.stamp == stamp;
    }

    bool IsPending(const std::string& path, const ThumbnailFileStamp& stamp) const {
        const auto it = m_entries.find(path);
        return it != m_entries.end() && it->second.stamp == stamp &&
               (it->second.state == ThumbnailState::Queued ||
                it->second.state == ThumbnailState::Generating);
    }

    // 指定アセットの状態と生成待ちを取り消す（次回 Request で再生成される）。
    void Invalidate(const std::string& path) {
        m_entries.erase(path);
        RemoveFromQueue(path);
    }

    // 現在存在するアセット一覧に合わせて整理する。
    // 消えたアセットは取り除き、更新情報が変わったものは未生成に戻す
    // （再生成待ちへの登録は次回 Request が行う）。
    void Prune(const std::map<std::string, ThumbnailFileStamp>& current) {
        for (auto it = m_entries.begin(); it != m_entries.end();) {
            const auto currentIt = current.find(it->first);
            if (currentIt == current.end()) {
                it = m_entries.erase(it);
                continue;
            }
            if (it->second.stamp != currentIt->second) {
                it->second.stamp = currentIt->second;
                it->second.state = ThumbnailState::Missing;
            }
            ++it;
        }
        std::deque<ThumbnailRequest> kept;
        for (const ThumbnailRequest& request : m_queue) {
            const auto it = m_entries.find(request.path);
            if (it != m_entries.end() && it->second.state == ThumbnailState::Queued &&
                it->second.stamp == request.stamp) {
                kept.push_back(request);
            }
        }
        m_queue = std::move(kept);
    }

    std::size_t PendingCount() const { return m_queue.size(); }
    std::size_t EntryCount() const { return m_entries.size(); }

private:
    struct Entry {
        ThumbnailFileStamp stamp;
        ThumbnailState state = ThumbnailState::Missing;
    };

    void Enqueue(const std::string& path, const ThumbnailFileStamp& stamp) {
        RemoveFromQueue(path);
        m_queue.push_back(ThumbnailRequest{path, stamp});
    }

    void RemoveFromQueue(const std::string& path) {
        std::deque<ThumbnailRequest> kept;
        for (const ThumbnailRequest& request : m_queue) {
            if (request.path != path) {
                kept.push_back(request);
            }
        }
        m_queue = std::move(kept);
    }

    std::map<std::string, Entry> m_entries;
    std::deque<ThumbnailRequest> m_queue;
};

} // namespace MuDX::Editor
