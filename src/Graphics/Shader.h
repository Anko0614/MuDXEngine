#pragma once

#include <string_view>

#include <d3d11.h>
#include <wrl/client.h>

namespace MuDX::Graphics {

// 頂点シェーダと入力レイアウトをまとめて管理する。
// シェーダはHLSL文字列から実行時にコンパイルする（M1段階の簡易方式）。
class VertexShader {
public:
    bool Create(ID3D11Device* device, std::string_view hlsl, const char* entryPoint,
                const D3D11_INPUT_ELEMENT_DESC* layout, UINT layoutCount);
    void Bind(ID3D11DeviceContext* context) const;

private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_shader;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;
};

// ピクセルシェーダを管理する。
class PixelShader {
public:
    bool Create(ID3D11Device* device, std::string_view hlsl, const char* entryPoint);
    void Bind(ID3D11DeviceContext* context) const;

private:
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_shader;
};

} // namespace MuDX::Graphics
