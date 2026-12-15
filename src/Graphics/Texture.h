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

private:
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_view;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
};

} // namespace MuDX::Graphics
