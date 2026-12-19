#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "AssetImport.h"

namespace MuDX::Engine {

// テクスチャのインポート（デコード→縮小・ミップ生成・圧縮）を
// ワーカースレッドで行い、変換結果を .mudx/import へキャッシュする。
// GPUへのアップロードは呼び出し側がメインスレッドで行う。
// 同じキーへの重複依頼は1回にまとめ、失敗したキーは再試行しない
// （Forget で忘れさせるまで）。
class TextureImporter {
public:
    enum class State {
        Unknown, // 依頼されていない
        Pending, // 変換待ち・実行中
        Ready,   // 変換完了（Take で受け取れる）
        Failed,  // 変換失敗（再試行しない）
    };

    TextureImporter() = default;
    ~TextureImporter();

    TextureImporter(const TextureImporter&) = delete;
    TextureImporter& operator=(const TextureImporter&) = delete;

    // キャッシュへの書き込みを許可するか（Playerでは配布フォルダを
    // 汚さないよう無効化する。読み込みは常に行う）。
    void SetCacheWriteEnabled(bool enabled) { m_cacheWriteEnabled = enabled; }

    // 変換を依頼する。既に依頼済み・完了済み・失敗済みの場合は何もしない。
    // 呼び出しは即座に戻る（変換はワーカースレッドで行われる）。
    void Request(const std::string& key, const std::string& relativePath,
                 const std::wstring& sourcePath, const std::wstring& assetBaseDirectory,
                 const TextureProcessOptions& options);
    // キーの現在の状態を返す。
    State GetState(const std::string& key) const;
    // 完了した変換結果を受け取る。Ready でなければ false。
    // 受け取ったキーは Unknown に戻る（呼び出し側が結果を保持すること）。
    bool Take(const std::string& key, ProcessedTexture& out);
    // キーの状態を忘れる（失敗したキーを再試行させたい場合など）。
    void Forget(const std::string& key);
    // 変換が完了（成功・失敗とも）するたびに増える世代番号。
    std::uint64_t GetGeneration() const;

    // 同期変換（サムネイル生成とBuild Gameのクッキング用）。
    // キャッシュが有効ならそれを返し、無ければ変換してキャッシュへ書く。
    bool ImportSync(const std::string& relativePath, const std::wstring& sourcePath,
                    const std::wstring& assetBaseDirectory,
                    const TextureProcessOptions& options, ProcessedTexture& out);

private:
    struct Job {
        std::string key;
        std::string relativePath;
        std::wstring sourcePath;
        std::wstring assetBaseDirectory;
        TextureProcessOptions options;
        std::uint64_t id = 0; // 依頼の通し番号（Forget後の再依頼と区別する）
    };
    struct Entry {
        State state = State::Pending;
        ProcessedTexture texture; // Ready のときのみ有効
        std::uint64_t jobId = 0;
    };

    void EnsureWorkerStarted();
    void WorkerMain();
    // 変換の実処理（ワーカースレッドと同期呼び出しの両方から使う）。
    bool ImportInternal(const std::string& relativePath, const std::wstring& sourcePath,
                        const std::wstring& assetBaseDirectory,
                        const TextureProcessOptions& options, ProcessedTexture& out) const;

    mutable std::mutex m_mutex;
    std::condition_variable m_condition;
    std::deque<Job> m_jobs;
    std::map<std::string, Entry> m_entries;
    std::uint64_t m_generation = 0;
    std::uint64_t m_nextJobId = 1;
    bool m_stopRequested = false;
    bool m_workerStartFailed = false; // スレッド生成失敗時は依頼を即失敗させる
    bool m_cacheWriteEnabled = true;
    std::thread m_worker;
};

} // namespace MuDX::Engine
