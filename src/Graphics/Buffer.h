#pragma once

#include <cstdint>

#include <d3d11.h>
#include <wrl/client.h>

namespace MuDX::Graphics {

// 頂点バッファ。作成後は内容を変更しない静的バッファとして扱う。
class VertexBuffer {
public:
    bool Create(ID3D11Device* device, const void* data, std::uint32_t stride, std::uint32_t count);
    // 毎フレーム書き換える動的バッファ（パーティクルなど）。
    bool CreateDynamic(ID3D11Device* device, std::uint32_t stride, std::uint32_t capacity);
    void Update(ID3D11DeviceContext* context, const void* data, std::uint32_t count);
    void Bind(ID3D11DeviceContext* context) const;
    std::uint32_t GetCount() const { return m_count; }
    std::uint32_t GetCapacity() const { return m_capacity; }

private:
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_buffer;
    std::uint32_t m_stride = 0;
    std::uint32_t m_count = 0;
    std::uint32_t m_capacity = 0;
};

// インデックスバッファ。頂点の描画順を指定する（32bitインデックス）。
class IndexBuffer {
public:
    bool Create(ID3D11Device* device, const std::uint32_t* indices, std::uint32_t count);
    void Bind(ID3D11DeviceContext* context) const;
    std::uint32_t GetCount() const { return m_count; }

private:
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_buffer;
    std::uint32_t m_count = 0;
};

// 構造化バッファ（シェーダから StructuredBuffer として読む）。
// ボーンパレットやモーフデータなど、定数バッファに収まらない配列に使う。
class StructuredBuffer {
public:
    // 静的バッファ（初期データ付き）。
    bool Create(ID3D11Device* device, const void* data, std::uint32_t stride,
                std::uint32_t count);
    // 毎フレーム書き換える動的バッファ。
    bool CreateDynamic(ID3D11Device* device, std::uint32_t stride, std::uint32_t capacity);
    void Update(ID3D11DeviceContext* context, const void* data, std::uint32_t count);
    void BindVertexShader(ID3D11DeviceContext* context, std::uint32_t slot) const;
    // ピクセルシェーダ側の StructuredBuffer へバインドする。
    void BindPixelShader(ID3D11DeviceContext* context, std::uint32_t slot) const;
    std::uint32_t GetCount() const { return m_count; }
    std::uint32_t GetCapacity() const { return m_capacity; }

private:
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_buffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_view;
    std::uint32_t m_stride = 0;
    std::uint32_t m_count = 0;
    std::uint32_t m_capacity = 0;
};

// 定数バッファ。毎フレーム書き換える用途のため動的バッファとして作る。
class ConstantBuffer {
public:
    bool Create(ID3D11Device* device, std::uint32_t size);
    void Update(ID3D11DeviceContext* context, const void* data, std::uint32_t size);
    void BindVertexShader(ID3D11DeviceContext* context, std::uint32_t slot) const;
    // ピクセルシェーダ側の cbuffer へバインドする。シェーダが使うステージごとに
    // バインドが必要で、未バインドの cbuffer はゼロとして読まれる。
    void BindPixelShader(ID3D11DeviceContext* context, std::uint32_t slot) const;

private:
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_buffer;
    std::uint32_t m_size = 0;
};

} // namespace MuDX::Graphics
