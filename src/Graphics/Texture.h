#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

namespace MuDX::Graphics {

// テクスチャ寸法が扱える範囲か（D3D11の上限16384と、総ピクセル数の
// 上限）。壊れた画像ヘッダの巨大寸法で巨大なメモリ確保を試みて落ちたり、
// 巨大画像の同期デコードで長時間固まったりするのを防ぐ。
// 総ピクセル数の上限は 8192x8192 相当（RGBAで256MB）。
inline bool IsSupportedTextureSize(std::uint32_t width, std::uint32_t height) {
    constexpr std::uint32_t kMaxDimension = 16384;
    constexpr std::uint64_t kMaxPixels = 64ull * 1024 * 1024;
    if (width == 0 || height == 0 || width > kMaxDimension || height > kMaxDimension) {
        return false;
    }
    return static_cast<std::uint64_t>(width) * height <= kMaxPixels;
}

// 2Dテクスチャ。ファイル読み込み（PNG/JPEGなど）とピクセル配列からの生成に対応する。
class Texture {
public:
    // srgb が true の場合はsRGBテクスチャとして作成し、サンプル時にリニアへ変換される
    // （拡散テクスチャ用）。法線・粗さ等のデータテクスチャは false（リニア）で読む。
    bool LoadFromFile(ID3D11Device* device, const std::wstring& path, bool srgb = false);
    // 長辺が maxDimension 以下になるよう縮小して読み込む（サムネイル用）。
    // 元画像が小さい場合はそのままの寸法で読み込む。
    bool LoadThumbnailFromFile(ID3D11Device* device, const std::wstring& path,
                               std::uint32_t maxDimension = 128, bool srgb = false);
    // メモリ上の画像データ（PNG/JPEGなど）から読み込む。FBX埋め込みテクスチャ用。
    bool LoadFromMemory(ID3D11Device* device, const std::uint8_t* data, std::size_t size,
                        bool srgb = false);
    bool CreateFromPixels(ID3D11Device* device, const std::uint8_t* rgbaPixels,
                          std::uint32_t width, std::uint32_t height, bool srgb = false);
    // 処理済みデータ（ミップチェーン付き、BC圧縮可）から作成する。
    // mipData はレベルごとのデータ（BC形式はブロック列、RGBA8はピクセル列）。
    // hasAlpha / midAlphaRatio はレベル0の元ピクセルから集計済みの値を渡す。
    bool CreateFromMipData(ID3D11Device* device, DXGI_FORMAT format, std::uint32_t width,
                           std::uint32_t height,
                           const std::vector<std::vector<std::uint8_t>>& mipData,
                           bool hasAlpha, float midAlphaRatio);

    ID3D11ShaderResourceView* GetView() const { return m_view.Get(); }
    std::uint32_t GetWidth() const { return m_width; }
    std::uint32_t GetHeight() const { return m_height; }
    DXGI_FORMAT GetDxgiFormat() const { return m_format; }
    std::uint32_t GetMipLevels() const { return m_mipLevels; }
    // GPU上のバイト数（アップロードした全ミップの合計）。
    std::uint64_t GetByteSize() const { return m_byteSize; }
    // アルファ情報（読み込み時に集計）。半透明・切り抜き判定に使う。
    bool HasAlpha() const { return m_hasAlpha; }          // 透明・半透明ピクセルがある
    float MidAlphaRatio() const { return m_midAlphaRatio; } // 中間アルファ（0/255以外）の割合

private:
    void AnalyzeAlpha(const std::uint8_t* rgbaPixels, std::uint32_t width, std::uint32_t height);

private:
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_view;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    DXGI_FORMAT m_format = DXGI_FORMAT_R8G8B8A8_UNORM;
    std::uint32_t m_mipLevels = 1;
    std::uint64_t m_byteSize = 0;
    bool m_hasAlpha = false;
    float m_midAlphaRatio = 0.0f;
};

// DXGI形式がテクスチャ作成とシェーダサンプルに対応しているか調べる。
// BC7等が使えない古い環境ではインポート側が下位形式へ落とすために使う。
bool IsDxgiTextureFormatSupported(ID3D11Device* device, DXGI_FORMAT format);

// デコード済みのRGBAピクセル（GPUへはまだ送っていない）。
// デコードはCPU処理のみで、ワーカースレッドで実行できる。
struct DecodedImage {
    std::vector<std::uint8_t> rgbaPixels;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 画像ファイルをRGBAピクセルへデコードする。maxDimension が0より大きい場合は
// 長辺がその値以下になるよう縮小してデコードする。D3Dデバイスには触れない。
bool DecodeImageFile(const std::wstring& path, std::uint32_t maxDimension, DecodedImage& out);
// メモリ上の画像データをRGBAピクセルへデコードする（FBX埋め込み用）。
bool DecodeImageMemory(const std::uint8_t* data, std::size_t size, DecodedImage& out);

// 画像デコードをワーカースレッドで非同期に行う。
// 大きな画像（8K級PNG等）の同期デコードはメインスレッドを数秒以上占有し、
// エディタがフリーズしたように見えるため、デコードだけを別スレッドへ逃がし、
// GPUへのアップロード（Texture::CreateFromPixels）は呼び出し側が
// メインスレッドで行う。同じキーへの重複依頼は1回にまとめ、
// 失敗したキーは再試行しない（Forget で忘れさせるまで）。
class AsyncImageDecoder {
public:
    using DecodeFunction =
        std::function<bool(const std::wstring& path, std::uint32_t maxDimension, DecodedImage& out)>;

    enum class State {
        Unknown, // 依頼されていない
        Pending, // デコード待ち・実行中
        Ready,   // デコード完了（Take で受け取れる）
        Failed,  // デコード失敗（再試行しない）
    };

    AsyncImageDecoder() = default;
    explicit AsyncImageDecoder(DecodeFunction decodeFunction)
        : m_decodeFunction(std::move(decodeFunction)) {}
    ~AsyncImageDecoder();

    AsyncImageDecoder(const AsyncImageDecoder&) = delete;
    AsyncImageDecoder& operator=(const AsyncImageDecoder&) = delete;

    // デコードを依頼する。既に依頼済み・完了済み・失敗済みの場合は何もしない。
    // 呼び出しは即座に戻る（デコードはワーカースレッドで行われる）。
    void Request(const std::string& key, const std::wstring& path, std::uint32_t maxDimension);
    // キーの現在の状態を返す。
    State GetState(const std::string& key) const;
    // 完了したデコード結果を受け取る。Ready でなければ false。
    // 受け取ったキーは Unknown に戻る（呼び出し側が結果を保持すること）。
    bool Take(const std::string& key, DecodedImage& out);
    // キーの状態を忘れる（失敗したキーを再試行させたい場合など）。
    void Forget(const std::string& key);
    // デコードが完了（成功・失敗とも）するたびに増える世代番号。
    // 統計などの再計算判定に使う。
    std::uint64_t GetGeneration() const;

private:
    struct Job {
        std::string key;
        std::wstring path;
        std::uint32_t maxDimension = 0;
        std::uint64_t id = 0; // 依頼の通し番号（Forget後の再依頼と区別する）
    };
    struct Entry {
        State state = State::Pending;
        DecodedImage image; // Ready のときのみ有効
        std::uint64_t jobId = 0;
    };

    void EnsureWorkerStarted();
    void WorkerMain();

    DecodeFunction m_decodeFunction = &DecodeImageFile;
    mutable std::mutex m_mutex;
    std::condition_variable m_condition;
    std::deque<Job> m_jobs;
    std::map<std::string, Entry> m_entries;
    std::uint64_t m_generation = 0;
    std::uint64_t m_nextJobId = 1;
    bool m_stopRequested = false;
    bool m_workerStartFailed = false; // スレッド生成失敗時は依頼を即失敗させる
    std::thread m_worker;
};

} // namespace MuDX::Graphics
