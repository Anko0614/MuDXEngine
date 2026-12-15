#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Engine {

// OBJモデル読み込み用の頂点。
struct ModelVertex {
    Core::Vec3 position;
    Core::Vec3 normal;
    Core::Vec2 uv;
};

// Wavefront OBJ ファイルを読み込む（v / vt / vn / f のみ対応）。
// 右手系のOBJを左手系（DirectX）へ変換する（Z反転＋巻き方向反転＋UVのV反転）。
// 法線が無い場合は面から計算する。
bool LoadObjModel(const std::wstring& path, std::vector<ModelVertex>& outVertices,
                  std::vector<std::uint32_t>& outIndices);

} // namespace MuDX::Engine
