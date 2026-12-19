#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Engine {

// モデル読み込み用の頂点。
// position / normal はモデル空間（FBXのワールド変換を適用済み）のバインドポーズ。
// スキニング時はボーンパレット（inverseBind × ボーンワールド）で変形する。
struct ModelVertex {
    Core::Vec3 position;
    Core::Vec3 normal;
    Core::Vec2 uv;
    Core::Color color{1.0f, 1.0f, 1.0f, 1.0f}; // マテリアルの拡散色
    std::uint32_t boneIndices[4] = {0, 0, 0, 0}; // 影響するボーン（最大4本）
    float boneWeights[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // 正規化済みウェイト（合計1）
    Core::Vec3 tangent{1.0f, 0.0f, 0.0f}; // 法線マップ用の接線（UVのU方向）
    float tangentSign = 1.0f;             // 従法線の向き（±1）
};

// 頂点の接線を位置とUVから計算する（法線マップ用）。
// 三角形ごとに求めた接線・従法線を頂点へ蓄積し、法線で直交化する。
// UVが退化した頂点では法線に直交する任意の接線を使う。
void ComputeModelTangents(std::vector<ModelVertex>& vertices,
                          const std::vector<std::uint32_t>& indices);

// 骨格のボーン1本。行列はモデル空間基準（行ベクトル方式）。
struct ModelBone {
    std::string name;
    int parent = -1;              // 親ボーンのインデックス（-1はルート）
    Core::Mat4 bindLocal;         // バインド時の親に対するローカル行列
    Core::Mat4 bindWorld;         // バインド時のワールド行列
    Core::Mat4 inverseBind;       // モデル空間の頂点をボーン空間へ移す行列
};

// ブレンドシェイプ（モーフ）1チャンネル。オフセットはモデル空間で、
// スキニング前に加算する。非ゼロの頂点だけをスパースに保持する。
struct ModelBlendShapeChannel {
    std::string name;
    float defaultWeight = 0.0f; // FBXに保存された静的ウェイト（0〜1）
    struct Entry {
        std::uint32_t vertex = 0; // 出力頂点インデックス
        Core::Vec3 positionOffset;
        Core::Vec3 normalOffset;
    };
    std::vector<Entry> entries;
};

// FBXから取り出した骨格とブレンドシェイプ。
struct ModelSkeleton {
    std::vector<ModelBone> bones;
    std::vector<ModelBlendShapeChannel> blendShapes;

    bool HasSkin() const { return !bones.empty(); }
    // 名前でボーンを探す（見つからなければ -1）。
    int FindBone(const std::string& name) const {
        for (std::size_t i = 0; i < bones.size(); ++i) {
            if (bones[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    // 名前でブレンドシェイプチャンネルを探す（見つからなければ -1）。
    int FindBlendShape(const std::string& name) const {
        for (std::size_t i = 0; i < blendShapes.size(); ++i) {
            if (blendShapes[i].name == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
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

// マテリアルごとの描画範囲（サブメッシュ）。
struct ModelSubMesh {
    std::uint32_t indexOffset = 0;
    std::uint32_t indexCount = 0;
    ModelTextureInfo texture;
    bool alphaCutout = false; // テクスチャのアルファで切り抜く（髪など）
    // PBRマテリアル情報（FBXのpbr値。テクスチャがある場合は値×テクセルで使う）。
    ModelTextureInfo normalTexture;    // 法線マップ（リニアで読む）
    ModelTextureInfo roughnessTexture; // 粗さマップ（G成分）
    ModelTextureInfo metallicTexture;  // 金属感マップ（B成分）
    ModelTextureInfo ambientOcclusionTexture; // AOマップ（R成分）
    float roughness = 0.5f;            // 粗さ（0: 鏡面、1: 拡散）
    float metallic = 0.0f;             // 金属感（0: 非金属、1: 金属）
    float ambientOcclusion = 1.0f;     // AOの強さ（0: 無効、1: テクスチャどおり）
    float normalScale = 1.0f;          // 法線マップの強さ
    // 発光（emissive）。発光色×強さ×発光テクスチャがライティング結果へ
    // 加算される。強さ0なら発光なし（テクスチャも読み込まない）。
    ModelTextureInfo emissiveTexture;  // 発光マップ（sRGBで読む）
    Core::Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f}; // 発光色（表示用sRGB）
    float emissiveIntensity = 0.0f;    // 発光の強さ倍率（0〜16）
};

// LOD1段分のデータ。頂点バッファはLOD0と共有し、インデックス列だけを
// 差し替える（スキニング・モーフ・境界がそのまま使える）。
struct LodMeshData {
    std::vector<std::uint32_t> indices;        // 全サブメッシュ連結
    std::vector<std::uint32_t> subMeshOffsets; // サブメッシュごとの開始位置
    std::vector<std::uint32_t> subMeshCounts;  // サブメッシュごとの個数
    float maxError = 0.0f; // 簡略化誤差の上限（モデル空間の距離換算）
    std::uint32_t triangleCount = 0;

    bool IsValid() const {
        return !indices.empty() && subMeshOffsets.size() == subMeshCounts.size();
    }
};

// FBXマテリアルの発光色と発光倍率から、取り込む発光の強さを決める。
// 発光は「色×倍率×テクスチャ」で効くため、色が黒（全成分0以下）または
// 倍率が0以下の場合は発光なし（0）として扱う。拡散画像が発光スロットへ
// 重複参照されているモデル（VRChat系FBX等）でも、色が黒なら光らない。
// 戻り値は0〜16へ丸めた強さ。非有限値は0として扱う。
float ResolveModelEmissiveIntensity(const Core::Color& emissiveColor, float emissiveFactor);

// FBXマテリアルのAO係数から取り込む強さを決める。
// AOテクスチャが無い場合は遮蔽なし（1）。テクスチャがあり係数が
// 正の場合はその値（0〜1へ丸める）、係数が0以下・非有限の場合は
// 係数未設定とみなして1にする（FBXでは係数が書かれないことが多いため）。
float ResolveModelAmbientOcclusion(bool hasTexture, float factor);

// FBX ファイルを読み込む（ufbx使用）。全メッシュをワールド変換込みで統合し、
// マテリアルごとにサブメッシュへ分ける（テクスチャはサブメッシュ単位で適用される）。
// 左手系Y-up・メートル単位へ変換する。法線が無い場合は生成する。
// スキン付きメッシュがある場合は骨格とブレンドシェイプを outSkeleton へ取り出す
// （頂点はバインドポーズのモデル空間で保持し、変形は描画時のスキニングで行う）。
bool LoadFbxModel(const std::wstring& path, std::vector<ModelVertex>& outVertices,
                  std::vector<std::uint32_t>& outIndices,
                  std::vector<ModelSubMesh>& outSubMeshes, ModelSkeleton& outSkeleton);

// 読み込んだモデルデータを描画前に検証・補正する。
// 壊れた入力（範囲外インデックス・非有限値・不正な親子関係など）で
// 描画経路が範囲外アクセスや異常終了を起こさないようにする。
// 補正できるもの（ボーンインデックス・ウェイト・非有限値・親）は
// 安全な値へ寄せて true を返し、幾何として使えないもの
// （頂点インデックスやサブメッシュ範囲の破綻）は false を返す。
// 補正した場合はログに警告を出す。
bool SanitizeLoadedModel(std::vector<ModelVertex>& vertices,
                         const std::vector<std::uint32_t>& indices,
                         std::vector<ModelSubMesh>& subMeshes,
                         ModelSkeleton& skeleton);

} // namespace MuDX::Engine
