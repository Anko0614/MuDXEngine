#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ModelLoader.h"
#include "TextureProcessing.h"

namespace MuDX::Engine {

// アセットのインポート設定と変換キャッシュ（クック済みデータ）の管理。
// 設定はアセットごとのサイドカーファイル `<アセット名>.meta.json` へ保存し、
// 変換結果は `<アセット基準>/.mudx/import/` へキャッシュする。
// キャッシュの有効性は原本の内容ハッシュと設定の指紋で判定する。

// テクスチャのインポート設定（metaファイルの内容）。
struct TextureImportSettings {
    TextureCompression compression = TextureCompression::Auto;
    std::uint32_t maxSize = 0;     // 長辺の上限（0: 無制限）
    bool srgbSpecified = false;    // srgb を明示指定したか
    bool srgb = false;             // sRGBとして読むか（未指定時は用途の既定）
    bool generateMipsSpecified = false;
    bool generateMips = true;      // ミップ生成（未指定時は圧縮有効時のみ生成）
};

// モデルのインポート設定（metaファイルの内容）。
struct ModelImportSettings {
    bool lodEnabled = true;        // LOD自動生成
    int lodLevels = 2;             // 追加LOD段数（0〜2）
    float lod1Ratio = 0.5f;        // LOD1の三角形削減率（残す割合）
    float lod2Ratio = 0.25f;       // LOD2の三角形削減率
};

// metaファイルのパス（アセット相対パス＋".meta.json"）。
std::string ImportMetaPath(const std::string& assetRelativePath);
// パスがインポート設定ファイル（.meta.json）か。
bool IsImportMetaPath(const std::string& path);

// metaファイルのテキストからテクスチャ設定を読む。
// 読めない・形式が違う場合は既定値を返し、戻り値は false。
bool ParseTextureImportSettings(const std::string& jsonText, TextureImportSettings& out);
// テクスチャ設定をmetaファイルのテキストへ変換する。
std::string SerializeTextureImportSettings(const TextureImportSettings& settings);
// metaファイルのテキストからモデル設定を読む。
bool ParseModelImportSettings(const std::string& jsonText, ModelImportSettings& out);
// モデル設定をmetaファイルのテキストへ変換する。
std::string SerializeModelImportSettings(const ModelImportSettings& settings);

// アセット基準フォルダからmetaファイルを読んでテクスチャ設定を得る。
// metaが無い・読めない場合は既定値を返す（例外は投げない）。
TextureImportSettings LoadTextureImportSettings(const std::wstring& assetBaseDirectory,
                                                const std::string& assetRelativePath);
// アセット基準フォルダからmetaファイルを読んでモデル設定を得る。
ModelImportSettings LoadModelImportSettings(const std::wstring& assetBaseDirectory,
                                            const std::string& assetRelativePath);
// metaファイルへテクスチャ設定を書く（原子書き込み）。成功時 true。
bool SaveTextureImportSettings(const std::wstring& assetBaseDirectory,
                               const std::string& assetRelativePath,
                               const TextureImportSettings& settings);
// metaファイルへモデル設定を書く（原子書き込み）。成功時 true。
bool SaveModelImportSettings(const std::wstring& assetBaseDirectory,
                             const std::string& assetRelativePath,
                             const ModelImportSettings& settings);

// GPUのBC形式対応（形式解決のフォールバック判定用）。
struct TextureFormatSupport {
    bool bc7 = true;
    bool bc5 = true;
    bool bc4 = true;
    bool bc3 = true;
    bool bc1 = true;
};

// 設定と用途から最終的な処理条件を解決する。
// Auto は用途で決める: Color→BC7、Normal→BC5、Data→BC7（ORM安全）、
// Sprite→None（従来どおり）。対応していない形式は下位形式へ落とす
// （BC7→BC3→RGBA、BC5/BC4→RGBA）。
// 用途ごとの既定sRGB（設定で未指定の場合）。色テクスチャのみsRGBで、
// 2D表示（Sprite）は従来どおりリニアで読む。実行時とクッキングで
// 指紋を一致させるため、この関数を共通で使うこと。
inline bool DefaultTextureSrgb(TextureUsage usage) {
    return usage == TextureUsage::Color;
}

TextureProcessOptions ResolveTextureProcessOptions(const TextureImportSettings& settings,
                                                   TextureUsage usage, bool defaultSrgb,
                                                   const TextureFormatSupport& support);

// 設定の指紋（キャッシュ有効性判定用）。解決済み条件から作る。
std::uint64_t TextureSettingsFingerprint(const TextureProcessOptions& options);
// モデル設定の指紋。
std::uint64_t ModelSettingsFingerprint(const ModelImportSettings& settings);

// バイト列のFNV-1a 64bitハッシュ（キャッシュ有効性判定用）。
std::uint64_t HashBytes(const std::uint8_t* data, std::size_t size);
inline std::uint64_t HashBytes(const std::vector<std::uint8_t>& bytes) {
    return HashBytes(bytes.data(), bytes.size());
}

// 変換キャッシュのフォルダ（アセット基準＋".mudx/import"）。
std::wstring ImportCacheDirectory(const std::wstring& assetBaseDirectory);
// テクスチャ用キャッシュファイルのパス。
// 名前は相対パス・内容ハッシュ・設定指紋から決まるため、原本や設定が
// 変われば別ファイルになる（古いキャッシュは孤児として残る）。
std::wstring TextureCacheFilePath(const std::wstring& assetBaseDirectory,
                                  const std::string& assetRelativePath,
                                  std::uint64_t contentHash,
                                  std::uint64_t settingsFingerprint);
// モデル用キャッシュファイルのパス。
std::wstring ModelCacheFilePath(const std::wstring& assetBaseDirectory,
                                const std::string& assetRelativePath,
                                std::uint64_t contentHash,
                                std::uint64_t settingsFingerprint);

// ファイル全体を読む（例外を投げない）。失敗時は false。
bool ReadFileBytes(const std::wstring& path, std::vector<std::uint8_t>& out);
// ファイルへ原子書き込みする（例外を投げない）。失敗時は false。
bool WriteFileBytesAtomically(const std::wstring& path,
                              const std::vector<std::uint8_t>& bytes);

// クック済みテクスチャをバイト列へ変換する（形式バージョン付き）。
std::vector<std::uint8_t> SerializeCookedTexture(const ProcessedTexture& texture,
                                                 std::uint64_t contentHash,
                                                 std::uint64_t settingsFingerprint);
// クック済みテクスチャを復元する。内容ハッシュと指紋が一致し、形式が
// 妥当な場合のみ true（壊れたデータでは false を返し呼び出し側が原本へ戻る）。
bool ParseCookedTexture(const std::vector<std::uint8_t>& bytes,
                        std::uint64_t expectedContentHash,
                        std::uint64_t expectedSettingsFingerprint,
                        ProcessedTexture& out);

// クック済みモデル（頂点・インデックス・サブメッシュ・骨格・LOD）。
struct CookedModelData {
    std::vector<ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ModelSubMesh> subMeshes;
    ModelSkeleton skeleton;
    std::vector<LodMeshData> lods;
};

// クック済みモデルをバイト列へ変換する（形式バージョン付き）。
std::vector<std::uint8_t> SerializeCookedModel(const CookedModelData& model,
                                               std::uint64_t contentHash,
                                               std::uint64_t settingsFingerprint);
// クック済みモデルを復元する。内容ハッシュと指紋が一致し、形式が
// 妥当な場合のみ true（壊れたデータでは false を返し呼び出し側が原本へ戻る）。
bool ParseCookedModel(const std::vector<std::uint8_t>& bytes,
                      std::uint64_t expectedContentHash,
                      std::uint64_t expectedSettingsFingerprint, CookedModelData& out);

} // namespace MuDX::Engine
