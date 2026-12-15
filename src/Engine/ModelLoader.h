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

// FBXのマテリアルから取得したテクスチャ情報。
struct ModelTextureInfo {
    std::string fileName;              // モデルと同じフォルダ基準の相対パス（空なら無し）
    std::vector<std::uint8_t> embedded; // FBXに埋め込まれた画像データ（あれば）
};

// FBX ファイルを読み込む（ufbx使用）。全メッシュをワールド変換込みで1つに統合する。
// 左手系Y-up・メートル単位へ変換する。法線が無い場合は生成する。
bool LoadFbxModel(const std::wstring& path, std::vector<ModelVertex>& outVertices,
                  std::vector<std::uint32_t>& outIndices, ModelTextureInfo& outTexture);

} // namespace MuDX::Engine
