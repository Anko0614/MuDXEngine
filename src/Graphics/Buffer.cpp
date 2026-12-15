#include "Buffer.h"

#include <cstring>

#include "../Core/Log.h"

namespace MuDX::Graphics {

bool VertexBuffer::Create(ID3D11Device* device, const void* data,
                          std::uint32_t stride, std::uint32_t count) {
    m_stride = stride;
    m_count = count;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = stride * count;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = data;

    HRESULT hr = device->CreateBuffer(&desc, &initData, &m_buffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (vertex) failed");
        return false;
    }
    return true;
}

bool VertexBuffer::CreateDynamic(ID3D11Device* device, std::uint32_t stride,
                                 std::uint32_t capacity) {
    m_stride = stride;
    m_count = 0;
    m_capacity = capacity;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = stride * capacity;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    const HRESULT hr = device->CreateBuffer(&desc, nullptr, &m_buffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (dynamic vertex) failed");
        return false;
    }
    return true;
}

void VertexBuffer::Update(ID3D11DeviceContext* context, const void* data, std::uint32_t count) {
    m_count = count > m_capacity ? m_capacity : count;
    if (m_count == 0) {
        return;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(m_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return;
    }
    std::memcpy(mapped.pData, data, static_cast<std::size_t>(m_stride) * m_count);
    context->Unmap(m_buffer.Get(), 0);
}

void VertexBuffer::Bind(ID3D11DeviceContext* context) const {
    const UINT stride = m_stride;
    const UINT offset = 0;
    context->IASetVertexBuffers(0, 1, m_buffer.GetAddressOf(), &stride, &offset);
}

bool IndexBuffer::Create(ID3D11Device* device, const std::uint32_t* indices, std::uint32_t count) {
    m_count = count;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(std::uint32_t) * count;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_INDEX_BUFFER;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = indices;

    HRESULT hr = device->CreateBuffer(&desc, &initData, &m_buffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (index) failed");
        return false;
    }
    return true;
}

void IndexBuffer::Bind(ID3D11DeviceContext* context) const {
    context->IASetIndexBuffer(m_buffer.Get(), DXGI_FORMAT_R32_UINT, 0);
}

bool ConstantBuffer::Create(ID3D11Device* device, std::uint32_t size) {
    // 定数バッファのサイズは16バイト単位に切り上げる必要がある。
    m_size = (size + 15) / 16 * 16;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = m_size;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    HRESULT hr = device->CreateBuffer(&desc, nullptr, &m_buffer);
    if (FAILED(hr)) {
        Core::LogError("CreateBuffer (constant) failed");
        return false;
    }
    return true;
}

void ConstantBuffer::Update(ID3D11DeviceContext* context, const void* data, std::uint32_t size) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = context->Map(m_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) {
        Core::LogError("ConstantBuffer Map failed");
        return;
    }
    std::memcpy(mapped.pData, data, size);
    context->Unmap(m_buffer.Get(), 0);
}

void ConstantBuffer::BindVertexShader(ID3D11DeviceContext* context, std::uint32_t slot) const {
    context->VSSetConstantBuffers(slot, 1, m_buffer.GetAddressOf());
}

void ConstantBuffer::BindPixelShader(ID3D11DeviceContext* context, std::uint32_t slot) const {
    context->PSSetConstantBuffers(slot, 1, m_buffer.GetAddressOf());
}

} // namespace MuDX::Graphics
