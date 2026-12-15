#include "Shader.h"

#include <d3dcompiler.h>

#include "../Core/Log.h"

namespace MuDX::Graphics {

namespace {

// HLSLをコンパイルする。失敗時はコンパイラのメッセージをログに出す。
bool CompileShader(std::string_view hlsl, const char* entryPoint, const char* target,
                   Microsoft::WRL::ComPtr<ID3DBlob>& outBlob) {
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr,
                            entryPoint, target, flags, 0, &outBlob, &errors);
    if (FAILED(hr)) {
        if (errors) {
            Core::LogError(static_cast<const char*>(errors->GetBufferPointer()));
        } else {
            Core::LogError("D3DCompile failed");
        }
        return false;
    }
    return true;
}

} // namespace

bool VertexShader::Create(ID3D11Device* device, std::string_view hlsl, const char* entryPoint,
                          const D3D11_INPUT_ELEMENT_DESC* layout, UINT layoutCount) {
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (!CompileShader(hlsl, entryPoint, "vs_5_0", blob)) {
        return false;
    }

    HRESULT hr = device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                            nullptr, &m_shader);
    if (FAILED(hr)) {
        Core::LogError("CreateVertexShader failed");
        return false;
    }

    hr = device->CreateInputLayout(layout, layoutCount, blob->GetBufferPointer(),
                                   blob->GetBufferSize(), &m_inputLayout);
    if (FAILED(hr)) {
        Core::LogError("CreateInputLayout failed");
        return false;
    }
    return true;
}

void VertexShader::Bind(ID3D11DeviceContext* context) const {
    context->IASetInputLayout(m_inputLayout.Get());
    context->VSSetShader(m_shader.Get(), nullptr, 0);
}

bool PixelShader::Create(ID3D11Device* device, std::string_view hlsl, const char* entryPoint) {
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (!CompileShader(hlsl, entryPoint, "ps_5_0", blob)) {
        return false;
    }

    HRESULT hr = device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
                                           nullptr, &m_shader);
    if (FAILED(hr)) {
        Core::LogError("CreatePixelShader failed");
        return false;
    }
    return true;
}

void PixelShader::Bind(ID3D11DeviceContext* context) const {
    context->PSSetShader(m_shader.Get(), nullptr, 0);
}

} // namespace MuDX::Graphics
