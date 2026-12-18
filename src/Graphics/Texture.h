#pragma once

#include <cstdint>
#include <string>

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

    ID3D11ShaderResourceView* GetView() const { return m_view.Get(); }
    std::uint32_t GetWidth() const { return m_width; }
    std::uint32_t GetHeight() const { return m_height; }
    // アルファ情報（読み込み時に集計）。半透明・切り抜き判定に使う。
    bool HasAlpha() const { return m_hasAlpha; }          // 透明・半透明ピクセルがある
    float MidAlphaRatio() const { return m_midAlphaRatio; } // 中間アルファ（0/255以外）の割合

private:
    void AnalyzeAlpha(const std::uint8_t* rgbaPixels, std::uint32_t width, std::uint32_t height);

private:
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_view;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    bool m_hasAlpha = false;
    float m_midAlphaRatio = 0.0f;
};

} // namespace MuDX::Graphics
