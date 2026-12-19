#pragma once

#include <cstdint>
#include <vector>

#include "AssetImport.h"
#include "ModelLoader.h"

namespace MuDX::Engine {

// モデルからLODを自動生成する（端点へのエッジ崩壊によるQEM簡略化）。
// サブメッシュごとに独立に簡略化するため、サブメッシュ境界は壊れない。
// 生存頂点は既存頂点のままなので、スキンウェイト（正規化済み）と
// ボーン番号は有効なまま保たれる。三角形数が少ないモデルや
// 削減できなかった場合は空を返す。
// morphReferenced は頂点ごとのモーフ参照有無（空なら全て無しとして扱う）。
// モーフ参照頂点の崩壊にはペナルティが付き、表情の細部が守られる。
std::vector<LodMeshData> GenerateMeshLods(const std::vector<ModelVertex>& vertices,
                                          const std::vector<std::uint32_t>& indices,
                                          const std::vector<ModelSubMesh>& subMeshes,
                                          const ModelImportSettings& settings,
                                          const std::vector<char>& morphReferenced = {});

// 画面上の大きさの割合（投影サイズ）。perspective の場合は距離で割り、
// 平行投影の場合は距離を使わない。projectionScale は射影行列の
// 縦方向の倍率（m[1][1]）を渡す。
float ComputeScreenFraction(float worldRadius, float distance, float projectionScale,
                            bool perspective);

// LOD段を選ぶ。forcedLod >= 0 の場合はその段へ固定する。
// 自動選択では投影サイズの閾値で決め、細かい段へ戻るときは
// 1.25倍の余裕を要求してちらつきを防ぐ（ヒステリシス）。
// lodBias は閾値判定の倍率（大きいほど遠くまで細かい段を使う）。
int SelectLodLevel(float screenFraction, int currentLevel, float lodBias, int forcedLod,
                   int availableLevels);

} // namespace MuDX::Engine
