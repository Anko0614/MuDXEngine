#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace MuDX::Engine {

// シーン統計表示用のメッシュ・テクスチャ情報。
// SceneRenderer が実際の描画リソースから集めて返し、エディタ側で集計する。
// D3Dに依存しない素のデータとして分けてある（集計ロジックを単体テストするため）。

// テクスチャ1件への参照。key はユニーク判定用の識別子で、
// ファイルテクスチャは読み込みキャッシュの種類（モデル用sRGB / 通常リニア）
// ごとに別テクスチャとして数える（同じパスでもGPU上は別物になるため）。
struct MeshTextureStatsRef {
    std::string key;              // ユニーク判定用キー
    std::uint32_t width = 0;      // 解決できた場合の寸法
    std::uint32_t height = 0;
    bool resolved = false;        // 寸法が取得できたか（読み込み失敗時は false）
    // GPU形式（TextureFormatKind の値）とミップ数、GPUバイト数。
    // byteSize が0の場合は寸法から推定する（フォント等の旧経路）。
    int formatKind = 0;
    std::uint32_t mipLevels = 1;
    std::uint64_t byteSize = 0;
};

// メッシュ1件分の統計情報。
struct MeshStatsInfo {
    std::string meshKey;   // ユニーク判定用キー（例: "primitive:Cube", "model:assets/a.fbx"）
    std::string label;     // 表示名（例: "Cube", "a.fbx"）
    std::uint64_t vertexCount = 0;
    std::uint64_t triangleCount = 0;
    // モデルが読み込めず代替メッシュ（立方体）で数えている場合は false。
    bool resolved = true;
    // このメッシュの描画で使うテクスチャ（サブメッシュ分を含む）。
    std::vector<MeshTextureStatsRef> textures;
};

// テクスチャの推定メモリ量（バイト）。
// 参照に実バイト数（圧縮後の全ミップ合計）があればそれを使い、
// 無ければ RGBA8・ミップ1レベルとして幅×高さ×4バイトで見積もる
// （GPU側のアライメント等は含まない推定値）。
inline std::uint64_t EstimateTextureBytes(std::uint32_t width, std::uint32_t height) {
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4u;
}

inline std::uint64_t EstimateTextureBytes(const MeshTextureStatsRef& ref) {
    if (ref.byteSize > 0) {
        return ref.byteSize;
    }
    return EstimateTextureBytes(ref.width, ref.height);
}

} // namespace MuDX::Engine
