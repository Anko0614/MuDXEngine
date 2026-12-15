#pragma once

#include <cstdint>
#include <string>

#include <d3d11.h>
#include <wrl/client.h>

namespace MuDX::Graphics {

// 2Dテクスチャ。ファイル読み込み（PNG/JPEGなど）とピクセル配列からの生成に対応する。
class Texture {
public:
    bool LoadFromFile(ID3D11Device* device, const std::wstring& path);
    // メモリ上の画像データ（PNG/JPEGなど）から読み込む。FBX埋め込みテクスチャ用。
    bool LoadFromMemory(ID3D11Device* device, const std::uint8_t* data, std::size_t size);
    bool CreateFromPixels(ID3D11Device* device, const std::uint8_t* rgbaPixels,
                          std::uint32_t width, std::uint32_t height);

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
