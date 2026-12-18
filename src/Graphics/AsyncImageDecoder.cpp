#include "Texture.h"

#include <algorithm>
#include <utility>

namespace MuDX::Graphics {

// ---- AsyncImageDecoder ----

AsyncImageDecoder::~AsyncImageDecoder() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopRequested = true;
    }
    m_condition.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
}

void AsyncImageDecoder::EnsureWorkerStarted() {
    // m_mutex 保持中に呼ばれる前提。
    if (!m_worker.joinable()) {
        try {
            m_worker = std::thread(&AsyncImageDecoder::WorkerMain, this);
        } catch (...) {
            // スレッド生成失敗でプロセスを落とさない（依頼は失敗扱いになる）。
            m_workerStartFailed = true;
        }
    }
}

void AsyncImageDecoder::Request(const std::string& key, const std::wstring& path,
                                std::uint32_t maxDimension) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_entries.find(key) != m_entries.end()) {
            return; // 依頼済み・完了済み・失敗済みは再依頼しない
        }
        const std::uint64_t jobId = m_nextJobId++;
        Entry entry;
        entry.jobId = jobId;
        EnsureWorkerStarted();
        if (m_workerStartFailed) {
            entry.state = State::Failed;
            m_entries.emplace(key, std::move(entry));
            return;
        }
        m_entries.emplace(key, std::move(entry));
        m_jobs.push_back(Job{key, path, maxDimension, jobId});
    }
    m_condition.notify_all();
}

AsyncImageDecoder::State AsyncImageDecoder::GetState(const std::string& key) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    return it == m_entries.end() ? State::Unknown : it->second.state;
}

bool AsyncImageDecoder::Take(const std::string& key, DecodedImage& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_entries.find(key);
    if (it == m_entries.end() || it->second.state != State::Ready) {
        return false;
    }
    out = std::move(it->second.image);
    m_entries.erase(it);
    return true;
}

void AsyncImageDecoder::Forget(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.erase(key);
    // 未実行のジョブも取り除く（実行中の分は通し番号で弾く）。
    m_jobs.erase(std::remove_if(m_jobs.begin(), m_jobs.end(),
                                [&key](const Job& job) { return job.key == key; }),
                 m_jobs.end());
}

std::uint64_t AsyncImageDecoder::GetGeneration() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_generation;
}

void AsyncImageDecoder::WorkerMain() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_condition.wait(lock, [this] { return m_stopRequested || !m_jobs.empty(); });
            if (m_stopRequested) {
                return;
            }
            job = m_jobs.front();
            m_jobs.pop_front();
        }
        DecodedImage image;
        bool succeeded = false;
        try {
            succeeded = m_decodeFunction(job.path, job.maxDimension, image);
        } catch (...) {
            // ワーカースレッドから例外が漏れると terminate→abort になるため、
            // デコード失敗として扱う。
            succeeded = false;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_entries.find(job.key);
            // Forget 後に同じキーで再依頼された場合は、古いジョブの
            // 結果を新しい依頼へ適用しない（通し番号で区別する）。
            if (it != m_entries.end() && it->second.jobId == job.id) {
                if (succeeded) {
                    it->second.image = std::move(image);
                    it->second.state = State::Ready;
                } else {
                    it->second.state = State::Failed;
                }
                ++m_generation;
            }
        }
    }
}

} // namespace MuDX::Graphics
