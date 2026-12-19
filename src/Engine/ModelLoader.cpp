#include "ModelLoader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>

#include "../Core/Log.h"
#include "ShadingMath.h"

#include "../../third_party/ufbx/ufbx.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace MuDX::Engine {

float ResolveModelEmissiveIntensity(const Core::Color& emissiveColor, float emissiveFactor) {
    // 色が黒ならテクスチャがあっても発光しない（拡散画像の重複参照対策）。
    const bool hasColor = emissiveColor.r > 0.0f || emissiveColor.g > 0.0f ||
                          emissiveColor.b > 0.0f;
    if (!hasColor) {
        return 0.0f;
    }
    return ClampEmissiveIntensity(emissiveFactor);
}

float ResolveModelAmbientOcclusion(bool hasTexture, float factor) {
    if (!hasTexture) {
        return 1.0f; // テクスチャが無ければ遮蔽なし
    }
    if (!std::isfinite(factor) || factor <= 0.0f) {
        return 1.0f; // 係数未設定とみなす
    }
    return std::clamp(factor, 0.0f, 1.0f);
}

namespace {

struct FaceVertex {
    int position = -1;
    int uv = -1;
    int normal = -1;
};

int ResolveIndex(int index, std::size_t count) {
    // OBJのインデックスは1始まり。負の値は末尾からの相対指定。
    if (index > 0) {
        return index - 1;
    }
    if (index < 0) {
        return static_cast<int>(count) + index;
    }
    return -1;
}

FaceVertex ParseFaceVertex(const std::string& token, std::size_t positionCount,
                           std::size_t uvCount, std::size_t normalCount) {
    FaceVertex result;
    // "v/vt/vn" 形式を '/' で分割する（空欄は未指定）。
    std::size_t start = 0;
    int field = 0;
    while (start <= token.size()) {
        const std::size_t slash = token.find('/', start);
        const std::string part = token.substr(
            start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty()) {
            int value = 0;
            try {
                value = std::stoi(part);
            } catch (...) {
                return FaceVertex{};
            }
            if (field == 0) {
                result.position = ResolveIndex(value, positionCount);
            } else if (field == 1) {
                result.uv = ResolveIndex(value, uvCount);
            } else if (field == 2) {
                result.normal = ResolveIndex(value, normalCount);
            }
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
        ++field;
    }
    return result;
}

} // namespace

bool LoadObjModel(const std::wstring& path, std::vector<ModelVertex>& outVertices,
                  std::vector<std::uint32_t>& outIndices) {
    // 括弧初期化だと関数宣言と解釈されるため、波括弧で初期化する。
    std::ifstream stream{std::filesystem::path(path)};
    if (!stream) {
        Core::LogError("LoadObjModel: file not found");
        return false;
    }

    std::vector<Core::Vec3> positions;
    std::vector<Core::Vec2> uvs;
    std::vector<Core::Vec3> normals;
    std::vector<std::vector<FaceVertex>> faces;

    const std::string content((std::istreambuf_iterator<char>(stream)),
                              std::istreambuf_iterator<char>());
    std::stringstream contentStream(content);
    std::string line;
    while (std::getline(contentStream, line)) {
        std::stringstream lineStream(line);
        std::string keyword;
        lineStream >> keyword;
        if (keyword == "v") {
            Core::Vec3 v;
            lineStream >> v.x >> v.y >> v.z;
            v.z = -v.z; // 右手系→左手系
            positions.push_back(v);
        } else if (keyword == "vt") {
            Core::Vec2 uv;
            lineStream >> uv.x >> uv.y;
            uv.y = 1.0f - uv.y; // OBJは下原点、DirectXは上原点
            uvs.push_back(uv);
        } else if (keyword == "vn") {
            Core::Vec3 n;
            lineStream >> n.x >> n.y >> n.z;
            n.z = -n.z;
            normals.push_back(n.Normalized());
        } else if (keyword == "f") {
            std::vector<FaceVertex> face;
            std::string token;
            while (lineStream >> token) {
                face.push_back(ParseFaceVertex(token, positions.size(), uvs.size(), normals.size()));
            }
            if (face.size() >= 3) {
                faces.push_back(std::move(face));
            }
        }
    }

    if (positions.empty() || faces.empty()) {
        Core::LogError("LoadObjModel: no geometry");
        return false;
    }

    outVertices.clear();
    outIndices.clear();
    std::map<std::tuple<int, int, int>, std::uint32_t> vertexCache;
    const bool hasNormals = !normals.empty();
    std::vector<Core::Vec3> computedNormals;

    const auto getVertexIndex = [&](const FaceVertex& fv) -> std::uint32_t {
        const auto key = std::make_tuple(fv.position, fv.uv, fv.normal);
        const auto it = vertexCache.find(key);
        if (it != vertexCache.end()) {
            return it->second;
        }
        ModelVertex vertex;
        vertex.position = positions[static_cast<std::size_t>(fv.position)];
        vertex.uv = fv.uv >= 0 ? uvs[static_cast<std::size_t>(fv.uv)] : Core::Vec2{};
        vertex.normal = fv.normal >= 0 ? normals[static_cast<std::size_t>(fv.normal)]
                                       : Core::Vec3{0.0f, 1.0f, 0.0f};
        const std::uint32_t index = static_cast<std::uint32_t>(outVertices.size());
        outVertices.push_back(vertex);
        computedNormals.push_back({});
        vertexCache[key] = index;
        return index;
    };

    for (const std::vector<FaceVertex>& face : faces) {
        // 範囲外の頂点インデックスを含む面は読み飛ばす。
        bool valid = true;
        for (const FaceVertex& fv : face) {
            if (fv.position < 0 || fv.position >= static_cast<int>(positions.size()) ||
                fv.uv >= static_cast<int>(uvs.size()) ||
                fv.normal >= static_cast<int>(normals.size())) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            continue;
        }
        // 多角形を扇形に三角形化し、巻き方向を反転する（右手系→左手系）。
        for (std::size_t i = 1; i + 1 < face.size(); ++i) {
            const std::uint32_t a = getVertexIndex(face[0]);
            const std::uint32_t b = getVertexIndex(face[i + 1]);
            const std::uint32_t c = getVertexIndex(face[i]);
            outIndices.push_back(a);
            outIndices.push_back(b);
            outIndices.push_back(c);

            if (!hasNormals) {
                const Core::Vec3& pa = outVertices[a].position;
                const Core::Vec3& pb = outVertices[b].position;
                const Core::Vec3& pc = outVertices[c].position;
                const Core::Vec3 faceNormal = Core::Vec3Cross(pb - pa, pc - pa);
                computedNormals[a] = computedNormals[a] + faceNormal;
                computedNormals[b] = computedNormals[b] + faceNormal;
                computedNormals[c] = computedNormals[c] + faceNormal;
            }
        }
    }

    if (!hasNormals) {
        for (std::size_t i = 0; i < outVertices.size(); ++i) {
            outVertices[i].normal = computedNormals[i].Normalized();
        }
    }

    ComputeModelTangents(outVertices, outIndices);

    Core::LogInfo("LoadObjModel: loaded " + std::to_string(outVertices.size()) + " vertices");
    return true;
}

void ComputeModelTangents(std::vector<ModelVertex>& vertices,
                          const std::vector<std::uint32_t>& indices) {
    std::vector<Core::Vec3> tangentSum(vertices.size());
    std::vector<Core::Vec3> bitangentSum(vertices.size());
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        const std::uint32_t i0 = indices[t];
        const std::uint32_t i1 = indices[t + 1];
        const std::uint32_t i2 = indices[t + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }
        const ModelVertex& v0 = vertices[i0];
        const ModelVertex& v1 = vertices[i1];
        const ModelVertex& v2 = vertices[i2];
        const Core::Vec3 edge1 = v1.position - v0.position;
        const Core::Vec3 edge2 = v2.position - v0.position;
        const float du1 = v1.uv.x - v0.uv.x;
        const float dv1 = v1.uv.y - v0.uv.y;
        const float du2 = v2.uv.x - v0.uv.x;
        const float dv2 = v2.uv.y - v0.uv.y;
        const float det = du1 * dv2 - du2 * dv1;
        if (!std::isfinite(det) || std::abs(det) < 1e-12f) {
            continue; // UVが退化した三角形は接線に寄与しない
        }
        const float invDet = 1.0f / det;
        const Core::Vec3 tangent = (edge1 * dv2 - edge2 * dv1) * invDet;
        const Core::Vec3 bitangent = (edge2 * du1 - edge1 * du2) * invDet;
        // 非有限の寄与を蓄積すると接線全体が壊れるため飛ばす。
        if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) ||
            !std::isfinite(tangent.z) || !std::isfinite(bitangent.x) ||
            !std::isfinite(bitangent.y) || !std::isfinite(bitangent.z)) {
            continue;
        }
        tangentSum[i0] = tangentSum[i0] + tangent;
        tangentSum[i1] = tangentSum[i1] + tangent;
        tangentSum[i2] = tangentSum[i2] + tangent;
        bitangentSum[i0] = bitangentSum[i0] + bitangent;
        bitangentSum[i1] = bitangentSum[i1] + bitangent;
        bitangentSum[i2] = bitangentSum[i2] + bitangent;
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        ModelVertex& vertex = vertices[i];
        const Core::Vec3 normal = vertex.normal.Normalized();
        Core::Vec3 tangent = tangentSum[i] - normal * Core::Vec3Dot(normal, tangentSum[i]);
        if (tangent.Length() < 1e-8f) {
            // 法線に直交する任意の接線（UV退化時の代替）。
            const Core::Vec3 axis =
                std::abs(normal.y) < 0.9f ? Core::Vec3{0.0f, 1.0f, 0.0f} : Core::Vec3{1.0f, 0.0f, 0.0f};
            tangent = Core::Vec3Cross(axis, normal);
        }
        vertex.tangent = tangent.Normalized();
        // 従法線の向き: 法線×接線と蓄積した従法線が逆向きなら符号を反転する。
        const float handedness =
            Core::Vec3Dot(Core::Vec3Cross(normal, vertex.tangent), bitangentSum[i]);
        vertex.tangentSign = handedness < 0.0f ? -1.0f : 1.0f;
    }
}


namespace {

// UTF-8文字列への変換（ufbxへ渡すファイル名用）。
std::string WideToUtf8(const std::wstring& wide) {
#ifdef _WIN32
    if (wide.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, utf8.data(), size, nullptr, nullptr);
    return utf8;
#else
    return std::string(wide.begin(), wide.end());
#endif
}

struct VertexKey {
    std::uint32_t px, py, pz, nx, ny, nz, u, v, cr, cg, cb;
    std::uint32_t boneIndices[4];
    std::uint32_t boneWeightBits[4];
    std::uint32_t sourceNode;     // 由来メッシュノード（ブレンドシェイプ対応付け用）
    std::uint32_t sourcePosition; // 由来の位置インデックス
    bool operator==(const VertexKey& other) const {
        if (px != other.px || py != other.py || pz != other.pz || nx != other.nx ||
            ny != other.ny || nz != other.nz || u != other.u || v != other.v ||
            cr != other.cr || cg != other.cg || cb != other.cb ||
            sourceNode != other.sourceNode || sourcePosition != other.sourcePosition) {
            return false;
        }
        for (int i = 0; i < 4; ++i) {
            if (boneIndices[i] != other.boneIndices[i] ||
                boneWeightBits[i] != other.boneWeightBits[i]) {
                return false;
            }
        }
        return true;
    }
};

struct VertexKeyHash {
    std::size_t operator()(const VertexKey& key) const {
        std::size_t hash = key.px * 2654435761u;
        const auto mix = [&hash](std::uint32_t value) {
            hash ^= value * 2654435761u + (hash << 6) + (hash >> 2);
        };
        mix(key.py);
        mix(key.pz);
        mix(key.nx);
        mix(key.ny);
        mix(key.nz);
        mix(key.u);
        mix(key.v);
        mix(key.cr);
        mix(key.cg);
        mix(key.cb);
        for (int i = 0; i < 4; ++i) {
            mix(key.boneIndices[i]);
            mix(key.boneWeightBits[i]);
        }
        mix(key.sourceNode);
        mix(key.sourcePosition);
        return hash;
    }
};

std::uint32_t FloatBits(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

} // namespace

bool LoadFbxModel(const std::wstring& path, std::vector<ModelVertex>& outVertices,
                  std::vector<std::uint32_t>& outIndices,
                  std::vector<ModelSubMesh>& outSubMeshes, ModelSkeleton& outSkeleton) {
    outSubMeshes.clear();
    outSkeleton = ModelSkeleton{};

    // ファイルをメモリへ読み込み、ufbxで解析する（日本語パスでも開けるよう自前で読む）。
    std::ifstream stream{std::filesystem::path(path), std::ios::binary};
    if (!stream) {
        Core::LogError("LoadFbxModel: file not found");
        return false;
    }
    const std::vector<char> data((std::istreambuf_iterator<char>(stream)),
                                 std::istreambuf_iterator<char>());
    if (data.empty()) {
        Core::LogError("LoadFbxModel: empty file");
        return false;
    }

    ufbx_load_opts opts = {};
    opts.target_axes = ufbx_axes_left_handed_y_up; // DirectXの左手系Y-upへ変換
    opts.target_unit_meters = 1.0f;                // メートル単位へ変換
    opts.generate_missing_normals = true;
    const std::string fileName = WideToUtf8(path);
    opts.filename.data = fileName.c_str();
    opts.filename.length = fileName.size();

    ufbx_error error;
    ufbx_scene* scene = ufbx_load_memory(data.data(), data.size(), &opts, &error);
    if (scene == nullptr) {
        Core::LogError(std::string("LoadFbxModel: ") + error.description.data);
        return false;
    }

    // ufbxの行列（3x4アフィン）をエンジンのMat4（行ベクトル方式）へ変換する。
    // ufbxは r.x = m00*x + m01*y + m02*z + m03 の形なので、
    // Mat4.m[i][j] = cols[i].v[j] と置くと Mat4TransformPoint と一致する。
    const auto toMat4 = [](const ufbx_matrix& m) {
        Core::Mat4 result{};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 3; ++j) {
                result.m[i][j] = static_cast<float>(m.cols[i].v[j]);
            }
        }
        return result;
    };

    // テクスチャ1枚分の情報を取り出す（埋め込み優先、次に相対パス）。
    const auto textureInfoOf = [](const ufbx_texture* texture) {
        ModelTextureInfo info;
        if (texture == nullptr) {
            return info;
        }
        if (texture->content.size > 0) {
            const auto* bytes = static_cast<const std::uint8_t*>(texture->content.data);
            info.embedded.assign(bytes, bytes + texture->content.size);
        } else if (texture->relative_filename.length > 0) {
            info.fileName.assign(texture->relative_filename.data,
                                 texture->relative_filename.length);
        } else if (texture->filename.length > 0) {
            info.fileName.assign(texture->filename.data, texture->filename.length);
        }
        return info;
    };

    // マテリアルの拡散テクスチャ情報を取り出す。
    const auto materialTexture = [&textureInfoOf](const ufbx_material* material) {
        if (material == nullptr) {
            return ModelTextureInfo{};
        }
        const ufbx_texture* texture = material->pbr.base_color.texture;
        if (texture == nullptr) {
            texture = material->fbx.diffuse_color.texture;
        }
        return textureInfoOf(texture);
    };

    // マテリアルのPBR情報（法線・粗さ・金属感）をサブメッシュへ取り出す。
    const auto materialPbr = [&textureInfoOf](const ufbx_material* material,
                                              ModelSubMesh& subMesh) {
        if (material == nullptr) {
            return;
        }
        const ufbx_texture* normalTexture = material->pbr.normal_map.texture;
        if (normalTexture == nullptr) {
            normalTexture = material->fbx.normal_map.texture;
        }
        subMesh.normalTexture = textureInfoOf(normalTexture);
        const float normalFactor = static_cast<float>(material->pbr.normal_map.value_real);
        subMesh.normalScale = normalTexture != nullptr && normalFactor > 0.0f ? normalFactor : 1.0f;
        subMesh.roughnessTexture = textureInfoOf(material->pbr.roughness.texture);
        subMesh.metallicTexture = textureInfoOf(material->pbr.metalness.texture);
        subMesh.ambientOcclusionTexture =
            textureInfoOf(material->pbr.ambient_occlusion.texture);
        // 非有限値は既定値へ寄せる（std::clamp は NaN をそのまま通すため）。
        const auto clampPbrScalar = [](double value, float fallback) {
            const float scalar = static_cast<float>(value);
            return std::isfinite(scalar) ? std::clamp(scalar, 0.0f, 1.0f) : fallback;
        };
        subMesh.roughness = clampPbrScalar(material->pbr.roughness.value_real, 0.5f);
        subMesh.metallic = clampPbrScalar(material->pbr.metalness.value_real, 0.0f);
        subMesh.ambientOcclusion = ResolveModelAmbientOcclusion(
            material->pbr.ambient_occlusion.texture != nullptr,
            static_cast<float>(material->pbr.ambient_occlusion.value_real));
        // 発光（emissive）: 色×倍率×テクスチャで効く。色が黒のマテリアルは
        // 発光テクスチャがあっても発光なしとして扱い、テクスチャも読み込まない
        // （拡散画像が発光スロットへ重複参照されるモデルで全体が光らないため）。
        {
            const ufbx_vec4& pbrColor = material->pbr.emission_color.value_vec4;
            Core::Color emissiveColor{static_cast<float>(pbrColor.x),
                                      static_cast<float>(pbrColor.y),
                                      static_cast<float>(pbrColor.z), 1.0f};
            float emissiveFactor = static_cast<float>(material->pbr.emission_factor.value_real);
            const ufbx_texture* emissiveTexture = material->pbr.emission_color.texture;
            if (emissiveTexture == nullptr) {
                emissiveTexture = material->fbx.emission_color.texture;
            }
            if (emissiveColor.r <= 0.0f && emissiveColor.g <= 0.0f && emissiveColor.b <= 0.0f) {
                // PBR側が黒でもFBX側に色があればそちらを使う。
                const ufbx_vec4& fbxColor = material->fbx.emission_color.value_vec4;
                emissiveColor = {static_cast<float>(fbxColor.x), static_cast<float>(fbxColor.y),
                                 static_cast<float>(fbxColor.z), 1.0f};
                emissiveFactor = static_cast<float>(material->fbx.emission_factor.value_real);
            }
            subMesh.emissiveIntensity = ResolveModelEmissiveIntensity(emissiveColor, emissiveFactor);
            if (subMesh.emissiveIntensity > 0.0f) {
                subMesh.emissiveColor = {ClampEmissiveColorChannel(emissiveColor.r),
                                         ClampEmissiveColorChannel(emissiveColor.g),
                                         ClampEmissiveColorChannel(emissiveColor.b), 1.0f};
                subMesh.emissiveTexture = textureInfoOf(emissiveTexture);
            }
        }
        // 値が既定（粗さ0.5・金属感0）でテクスチャも無いマテリアルは、
        // 名前から質感を推定する（VRChat系モデルの命名を想定した控えめな補正）。
        const bool hasPbrTextures = material->pbr.roughness.texture != nullptr ||
                                    material->pbr.metalness.texture != nullptr;
        if (!hasPbrTextures && subMesh.roughness == 0.5f && subMesh.metallic == 0.0f) {
            std::string name(material->element.name.data, material->element.name.length);
            for (char& c : name) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (name.find("eye") != std::string::npos) {
                subMesh.roughness = 0.15f; // 瞳は光沢を強くする
            } else if (name.find("silver") != std::string::npos ||
                       name.find("metal") != std::string::npos ||
                       name.find("gold") != std::string::npos) {
                subMesh.roughness = 0.3f;
                subMesh.metallic = 0.9f;
            } else if (name.find("hair") != std::string::npos) {
                subMesh.roughness = 0.35f;
            } else if (name.find("skin") != std::string::npos) {
                subMesh.roughness = 0.55f;
            }
        }
    };

    // マテリアルの拡散色を取り出す（頂点色として焼き込む）。
    const auto materialColor = [](const ufbx_material* material) {
        Core::Color color{1.0f, 1.0f, 1.0f, 1.0f};
        if (material == nullptr) {
            return color;
        }
        const ufbx_vec4& value = material->pbr.base_color.value_vec4;
        color = {static_cast<float>(value.x), static_cast<float>(value.y),
                 static_cast<float>(value.z), static_cast<float>(value.w)};
        if (color.a <= 0.0f) {
            color.a = 1.0f;
        }
        // テクスチャがあるのに拡散色が黒のFBX（Blender書き出し等）は白として扱う。
        const bool hasTexture = material->pbr.base_color.texture != nullptr ||
                                material->fbx.diffuse_color.texture != nullptr;
        if (hasTexture && color.r <= 0.0f && color.g <= 0.0f && color.b <= 0.0f) {
            color.r = color.g = color.b = 1.0f;
        }
        return color;
    };

    // アルファ切り抜きマテリアルかどうか（名前・透明度テクスチャで判定）。
    const auto materialAlphaCutout = [](const ufbx_material* material) {
        if (material == nullptr) {
            return false;
        }
        if (material->pbr.opacity.texture != nullptr ||
            material->fbx.transparency_color.texture != nullptr) {
            return true;
        }
        std::string name(material->element.name.data, material->element.name.length);
        for (char& c : name) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return name.find("alpha") != std::string::npos;
    };

    // ---- 骨格の構築 ----
    // スキンクラスタが参照するボーンノードとその祖先を集める。
    std::vector<const ufbx_node*> boneNodes;
    {
        std::set<const ufbx_node*> collected;
        for (std::size_t n = 0; n < scene->nodes.count; ++n) {
            const ufbx_mesh* mesh = scene->nodes.data[n]->mesh;
            if (mesh == nullptr || mesh->skin_deformers.count == 0) {
                continue;
            }
            const ufbx_skin_deformer* skin = mesh->skin_deformers.data[0];
            for (std::size_t c = 0; c < skin->clusters.count; ++c) {
                const ufbx_node* boneNode = skin->clusters.data[c]->bone_node;
                for (const ufbx_node* cursor = boneNode; cursor != nullptr;
                     cursor = cursor->parent) {
                    if (!collected.insert(cursor).second) {
                        break;
                    }
                    boneNodes.push_back(cursor);
                }
            }
        }
        // 親が子より前に来るよう深さ順に並べる。
        const auto depthOf = [](const ufbx_node* node) {
            int depth = 0;
            for (const ufbx_node* cursor = node->parent; cursor != nullptr;
                 cursor = cursor->parent) {
                ++depth;
            }
            return depth;
        };
        std::sort(boneNodes.begin(), boneNodes.end(),
                  [&](const ufbx_node* a, const ufbx_node* b) {
                      const int depthA = depthOf(a);
                      const int depthB = depthOf(b);
                      if (depthA != depthB) {
                          return depthA < depthB;
                      }
                      return a->typed_id < b->typed_id;
                  });
    }
    std::unordered_map<const ufbx_node*, int> boneIndexOf;
    std::vector<bool> boneHasClusterInverseBind;
    for (const ufbx_node* node : boneNodes) {
        ModelBone bone;
        bone.name.assign(node->name.data, node->name.length);
        bone.bindWorld = toMat4(node->node_to_world);
        const auto parentIt = node->parent ? boneIndexOf.find(node->parent) : boneIndexOf.end();
        bone.parent = parentIt != boneIndexOf.end() ? parentIt->second : -1;
        bone.bindLocal = bone.parent >= 0 ? toMat4(node->node_to_parent) : bone.bindWorld;
        bone.inverseBind = Core::Mat4Inverse(bone.bindWorld);
        boneIndexOf[node] = static_cast<int>(outSkeleton.bones.size());
        outSkeleton.bones.push_back(std::move(bone));
        boneHasClusterInverseBind.push_back(false);
    }
    const bool hasSkeleton = !outSkeleton.bones.empty();

    // メッシュノードの最も近い骨格祖先ボーン（スキン無しメッシュの追従先）。
    const auto nearestBoneOf = [&](const ufbx_node* node) -> int {
        for (const ufbx_node* cursor = node; cursor != nullptr; cursor = cursor->parent) {
            const auto it = boneIndexOf.find(cursor);
            if (it != boneIndexOf.end()) {
                return it->second;
            }
        }
        return -1;
    };

    outVertices.clear();
    outIndices.clear();
    std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> vertexCache;
    // 出力頂点ごとの由来（ノードtyped_id << 32 | 位置インデックス）。
    std::vector<std::uint64_t> vertexSources;

    const auto getVertexIndex = [&](const ModelVertex& vertex, std::uint32_t sourceNode,
                                    std::uint32_t sourcePosition) -> std::uint32_t {
        VertexKey key{};
        key.px = FloatBits(vertex.position.x);
        key.py = FloatBits(vertex.position.y);
        key.pz = FloatBits(vertex.position.z);
        key.nx = FloatBits(vertex.normal.x);
        key.ny = FloatBits(vertex.normal.y);
        key.nz = FloatBits(vertex.normal.z);
        key.u = FloatBits(vertex.uv.x);
        key.v = FloatBits(vertex.uv.y);
        key.cr = FloatBits(vertex.color.r);
        key.cg = FloatBits(vertex.color.g);
        key.cb = FloatBits(vertex.color.b);
        for (int i = 0; i < 4; ++i) {
            key.boneIndices[i] = vertex.boneIndices[i];
            key.boneWeightBits[i] = FloatBits(vertex.boneWeights[i]);
        }
        key.sourceNode = sourceNode;
        key.sourcePosition = sourcePosition;
        const auto it = vertexCache.find(key);
        if (it != vertexCache.end()) {
            return it->second;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(outVertices.size());
        outVertices.push_back(vertex);
        vertexSources.push_back((static_cast<std::uint64_t>(sourceNode) << 32) | sourcePosition);
        vertexCache[key] = index;
        return index;
    };

    // ブレンドシェイプの蓄積（チャンネル名で統合し、由来頂点ごとにオフセットを集める）。
    struct BlendAccum {
        float defaultWeight = 0.0f;
        // 由来キー → モデル空間のオフセット（位置・法線）
        std::unordered_map<std::uint64_t, std::pair<Core::Vec3, Core::Vec3>> offsets;
    };
    std::vector<BlendAccum> blendAccums;
    std::vector<std::string> blendNames;
    std::unordered_map<std::string, std::size_t> blendIndexOf;
    const auto blendChannelFor = [&](const std::string& name, float defaultWeight) -> BlendAccum& {
        const auto it = blendIndexOf.find(name);
        if (it != blendIndexOf.end()) {
            return blendAccums[it->second];
        }
        blendIndexOf[name] = blendAccums.size();
        blendNames.push_back(name);
        BlendAccum accum;
        accum.defaultWeight = defaultWeight;
        blendAccums.push_back(std::move(accum));
        return blendAccums.back();
    };

    // マテリアルごとにインデックスを集め、サブメッシュとして並べる。
    struct MaterialGroup {
        const ufbx_material* material = nullptr;
        std::vector<std::uint32_t> indices;
    };
    std::vector<MaterialGroup> groups;
    const auto groupFor = [&](const ufbx_material* material) -> MaterialGroup& {
        for (MaterialGroup& group : groups) {
            if (group.material == material) {
                return group;
            }
        }
        groups.push_back({material, {}});
        return groups.back();
    };

    for (std::size_t nodeIndex = 0; nodeIndex < scene->nodes.count; ++nodeIndex) {
        const ufbx_node* node = scene->nodes.data[nodeIndex];
        const ufbx_mesh* mesh = node->mesh;
        if (mesh == nullptr) {
            continue;
        }
        const Core::Mat4 geometryToWorld = toMat4(node->geometry_to_world);
        const Core::Mat4 geometryNormalMatrix = Core::Mat4NormalMatrix(geometryToWorld);
        const bool hasUv = mesh->vertex_uv.exists;
        const bool hasVertexColor = mesh->vertex_color.exists;
        const ufbx_skin_deformer* skin =
            mesh->skin_deformers.count > 0 ? mesh->skin_deformers.data[0] : nullptr;

        // クラスタから inverseBind を決める（最初に参照したメッシュ基準）。
        // palette(bind) = inverseBind × bindWorld = inv(geometryToWorld) × cluster.geometry_to_world
        // となり、従来のバインドポーズ焼き込みと一致する。
        if (skin != nullptr) {
            const Core::Mat4 inverseGeometry = Core::Mat4Inverse(geometryToWorld);
            for (std::size_t c = 0; c < skin->clusters.count; ++c) {
                const ufbx_skin_cluster* cluster = skin->clusters.data[c];
                if (cluster->bone_node == nullptr) {
                    continue;
                }
                const auto boneIt = boneIndexOf.find(cluster->bone_node);
                if (boneIt == boneIndexOf.end() || boneHasClusterInverseBind[boneIt->second]) {
                    continue;
                }
                ModelBone& bone = outSkeleton.bones[boneIt->second];
                bone.inverseBind = Core::Mat4Multiply(
                    Core::Mat4Multiply(inverseGeometry, toMat4(cluster->geometry_to_world)),
                    Core::Mat4Inverse(bone.bindWorld));
                boneHasClusterInverseBind[boneIt->second] = true;
            }
        }

        // 位置インデックスごとのボーンウェイト（上位4本、正規化）を求める。
        const int fallbackBone = hasSkeleton ? nearestBoneOf(node) : -1;
        std::unordered_map<std::uint32_t, std::pair<std::array<std::uint32_t, 4>,
                                                     std::array<float, 4>>>
            boneWeightsCache;
        const auto boneWeightsFor =
            [&](std::uint32_t positionIndex) -> const std::pair<std::array<std::uint32_t, 4>,
                                                                 std::array<float, 4>>& {
            const auto it = boneWeightsCache.find(positionIndex);
            if (it != boneWeightsCache.end()) {
                return it->second;
            }
            std::pair<std::array<std::uint32_t, 4>, std::array<float, 4>> result{
                {0, 0, 0, 0}, {0.0f, 0.0f, 0.0f, 0.0f}};
            std::vector<std::pair<float, std::uint32_t>> weights;
            if (skin != nullptr && positionIndex < skin->vertices.count) {
                const ufbx_skin_vertex& skinVertex = skin->vertices.data[positionIndex];
                for (std::uint32_t w = 0; w < skinVertex.num_weights; ++w) {
                    // 壊れたFBXでウェイト配列の範囲外を読まないよう確認する。
                    const std::size_t weightIndex =
                        static_cast<std::size_t>(skinVertex.weight_begin) + w;
                    if (weightIndex >= skin->weights.count) {
                        break;
                    }
                    const ufbx_skin_weight& weight = skin->weights.data[weightIndex];
                    // 非有限のウェイトは並べ替え（sort）の前提も壊すため除く。
                    if (weight.cluster_index >= skin->clusters.count ||
                        !std::isfinite(weight.weight) || weight.weight <= 0.0) {
                        continue;
                    }
                    const ufbx_node* boneNode =
                        skin->clusters.data[weight.cluster_index]->bone_node;
                    if (boneNode == nullptr) {
                        continue;
                    }
                    const auto boneIt = boneIndexOf.find(boneNode);
                    if (boneIt == boneIndexOf.end()) {
                        continue;
                    }
                    weights.emplace_back(static_cast<float>(weight.weight),
                                         static_cast<std::uint32_t>(boneIt->second));
                }
            }
            if (weights.empty() && fallbackBone >= 0) {
                weights.emplace_back(1.0f, static_cast<std::uint32_t>(fallbackBone));
            }
            std::sort(weights.begin(), weights.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
            float total = 0.0f;
            const std::size_t take = std::min<std::size_t>(weights.size(), 4);
            for (std::size_t i = 0; i < take; ++i) {
                total += weights[i].first;
            }
            if (total > 0.0f) {
                for (std::size_t i = 0; i < take; ++i) {
                    result.first[i] = weights[i].second;
                    result.second[i] = weights[i].first / total;
                }
            }
            return boneWeightsCache.emplace(positionIndex, result).first->second;
        };

        // ブレンドシェイプのオフセットをモデル空間で蓄積する。
        for (std::size_t d = 0; d < mesh->blend_deformers.count; ++d) {
            const ufbx_blend_deformer* deformer = mesh->blend_deformers.data[d];
            for (std::size_t c = 0; c < deformer->channels.count; ++c) {
                const ufbx_blend_channel* channel = deformer->channels.data[c];
                if (channel->target_shape == nullptr) {
                    continue;
                }
                const std::string name(channel->name.data, channel->name.length);
                const float defaultWeight = static_cast<float>(
                    channel->weight < 0.0 ? 0.0 : (channel->weight > 1.0 ? 1.0 : channel->weight));
                BlendAccum& accum = blendChannelFor(name, defaultWeight);
                const ufbx_blend_shape* shape = channel->target_shape;
                for (std::size_t o = 0; o < shape->num_offsets; ++o) {
                    // 配列の実個数を超えて読まないよう確認する（壊れたFBX対策）。
                    if (o >= shape->offset_vertices.count ||
                        o >= shape->position_offsets.count) {
                        break;
                    }
                    const std::uint32_t vertexIndex = shape->offset_vertices.data[o];
                    if (vertexIndex >= mesh->num_vertices) {
                        continue;
                    }
                    const ufbx_vec3& posOffset = shape->position_offsets.data[o];
                    Core::Vec3 normalOffset{};
                    if (o < shape->normal_offsets.count) {
                        const ufbx_vec3& nrmOffset = shape->normal_offsets.data[o];
                        normalOffset = Core::Mat4TransformDirection(
                            geometryNormalMatrix,
                            {static_cast<float>(nrmOffset.x), static_cast<float>(nrmOffset.y),
                             static_cast<float>(nrmOffset.z)});
                    }
                    const std::uint64_t key =
                        (static_cast<std::uint64_t>(node->typed_id) << 32) | vertexIndex;
                    auto& entry = accum.offsets[key];
                    const Core::Vec3 modelOffset = Core::Mat4TransformDirection(
                        geometryToWorld,
                        {static_cast<float>(posOffset.x), static_cast<float>(posOffset.y),
                         static_cast<float>(posOffset.z)});
                    entry.first = entry.first + modelOffset;
                    entry.second = entry.second + normalOffset;
                }
            }
        }

        // マテリアルパートごとに面を処理する（パートが無い場合は全体を1つとして扱う）。
        const std::size_t partCount = mesh->material_parts.count > 0 ? mesh->material_parts.count : 1;
        for (std::size_t partIndex = 0; partIndex < partCount; ++partIndex) {
            const ufbx_material* material = nullptr;
            if (partIndex < mesh->materials.count) {
                material = mesh->materials.data[partIndex];
            }
            MaterialGroup& group = groupFor(material);
            const Core::Color color = materialColor(material);

            const auto appendFace = [&](const ufbx_face& face) {
                std::vector<std::uint32_t> triIndices(face.num_indices * 3, 0);
                const std::uint32_t numTris =
                    ufbx_triangulate_face(triIndices.data(), triIndices.size(), mesh, face);
                // 三角形単位で処理し、範囲外の頂点参照を含む三角形は飛ばす
                // （壊れたFBXで配列の範囲外を読まないため）。
                for (std::uint32_t tri = 0; tri < numTris; ++tri) {
                    const std::size_t triBase = static_cast<std::size_t>(tri) * 3;
                    if (triBase + 2 >= triIndices.size()) {
                        break;
                    }
                    // 右手系→左手系変換で巻き方向が逆になるため、各三角形の2番目と3番目を入れ替える。
                    const std::uint32_t cornerOrder[3] = {0, 2, 1};
                    bool triangleValid = true;
                    for (int corner = 0; corner < 3; ++corner) {
                        const std::uint32_t vertexIndex =
                            triIndices[triBase + cornerOrder[corner]];
                        if (vertexIndex >= mesh->vertex_position.indices.count) {
                            triangleValid = false;
                            break;
                        }
                    }
                    if (!triangleValid) {
                        continue;
                    }
                    for (int corner = 0; corner < 3; ++corner) {
                    const std::uint32_t vertexIndex =
                        triIndices[triBase + cornerOrder[corner]];
                    const std::uint32_t positionIndex =
                        static_cast<std::uint32_t>(mesh->vertex_position.indices.data[vertexIndex]);
                    const ufbx_vec3 localPosition =
                        ufbx_get_vertex_vec3(&mesh->vertex_position, vertexIndex);
                    const ufbx_vec3 localNormal =
                        ufbx_get_vertex_vec3(&mesh->vertex_normal, vertexIndex);
                    ModelVertex vertex;
                    // 頂点はバインドポーズのモデル空間で保持する（変形は描画時スキニング）。
                    vertex.position = Core::Mat4TransformPoint(
                        geometryToWorld,
                        {static_cast<float>(localPosition.x),
                         static_cast<float>(localPosition.y),
                         static_cast<float>(localPosition.z)});
                    vertex.normal = Core::Mat4TransformDirection(
                                        geometryNormalMatrix,
                                        {static_cast<float>(localNormal.x),
                                         static_cast<float>(localNormal.y),
                                         static_cast<float>(localNormal.z)})
                                        .Normalized();
                    if (hasUv) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, vertexIndex);
                        // FBXは下原点、DirectXは上原点のためVを反転する。
                        vertex.uv = {static_cast<float>(uv.x), 1.0f - static_cast<float>(uv.y)};
                    }
                    vertex.color = color;
                    if (hasVertexColor) {
                        const ufbx_vec4 vc = ufbx_get_vertex_vec4(&mesh->vertex_color, vertexIndex);
                        vertex.color.r *= static_cast<float>(vc.x);
                        vertex.color.g *= static_cast<float>(vc.y);
                        vertex.color.b *= static_cast<float>(vc.z);
                        vertex.color.a *= static_cast<float>(vc.w);
                    }
                    const auto& boneWeights = boneWeightsFor(positionIndex);
                    for (int b = 0; b < 4; ++b) {
                        vertex.boneIndices[b] = boneWeights.first[b];
                        vertex.boneWeights[b] = boneWeights.second[b];
                    }
                    group.indices.push_back(
                        getVertexIndex(vertex, node->typed_id, positionIndex));
                    }
                }
            };

            if (mesh->material_parts.count > 0) {
                const ufbx_mesh_part& part = mesh->material_parts.data[partIndex];
                for (std::size_t f = 0; f < part.face_indices.count; ++f) {
                    const std::uint32_t faceIndex = part.face_indices.data[f];
                    if (faceIndex >= mesh->faces.count) {
                        continue; // 範囲外の面参照は飛ばす（壊れたFBX対策）
                    }
                    appendFace(mesh->faces.data[faceIndex]);
                }
            } else {
                for (std::size_t f = 0; f < mesh->faces.count; ++f) {
                    appendFace(mesh->faces.data[f]);
                }
            }
        }
    }

    // グループ順にインデックスを並べ、サブメッシュ範囲を確定する。
    for (const MaterialGroup& group : groups) {
        if (group.indices.empty()) {
            continue;
        }
        ModelSubMesh subMesh;
        subMesh.indexOffset = static_cast<std::uint32_t>(outIndices.size());
        subMesh.indexCount = static_cast<std::uint32_t>(group.indices.size());
        subMesh.texture = materialTexture(group.material);
        subMesh.alphaCutout = materialAlphaCutout(group.material);
        materialPbr(group.material, subMesh);
        outSubMeshes.push_back(std::move(subMesh));
        outIndices.insert(outIndices.end(), group.indices.begin(), group.indices.end());
    }

    // ブレンドシェイプを出力頂点へ対応付ける（同じ由来の頂点すべてに付ける）。
    if (!blendAccums.empty()) {
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> verticesBySource;
        for (std::uint32_t i = 0; i < vertexSources.size(); ++i) {
            verticesBySource[vertexSources[i]].push_back(i);
        }
        for (std::size_t c = 0; c < blendAccums.size(); ++c) {
            ModelBlendShapeChannel channel;
            channel.name = blendNames[c];
            channel.defaultWeight = blendAccums[c].defaultWeight;
            for (const auto& [sourceKey, offsets] : blendAccums[c].offsets) {
                const auto it = verticesBySource.find(sourceKey);
                if (it == verticesBySource.end()) {
                    continue;
                }
                if (offsets.first.Length() <= 0.0f && offsets.second.Length() <= 0.0f) {
                    continue;
                }
                for (const std::uint32_t vertexIndex : it->second) {
                    ModelBlendShapeChannel::Entry entry;
                    entry.vertex = vertexIndex;
                    entry.positionOffset = offsets.first;
                    entry.normalOffset = offsets.second;
                    channel.entries.push_back(entry);
                }
            }
            outSkeleton.blendShapes.push_back(std::move(channel));
        }
    }

    ufbx_free_scene(scene);

    ComputeModelTangents(outVertices, outIndices);

    if (outVertices.empty() || outIndices.empty()) {
        Core::LogError("LoadFbxModel: no geometry");
        return false;
    }
    Core::LogInfo("LoadFbxModel: loaded " + std::to_string(outVertices.size()) + " vertices, " +
                  std::to_string(outSubMeshes.size()) + " submeshes, " +
                  std::to_string(outSkeleton.bones.size()) + " bones, " +
                  std::to_string(outSkeleton.blendShapes.size()) + " blend shapes");
    return true;
}

namespace {

bool IsFiniteVec3(Core::Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool IsFiniteMat4(const Core::Mat4& m) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(m.m[r][c])) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

bool SanitizeLoadedModel(std::vector<ModelVertex>& vertices,
                         const std::vector<std::uint32_t>& indices,
                         std::vector<ModelSubMesh>& subMeshes,
                         ModelSkeleton& skeleton) {
    if (vertices.empty() || indices.empty()) {
        Core::LogError("SanitizeLoadedModel: empty geometry");
        return false;
    }
    // 頂点インデックスは幾何の前提なので、破綻していたら使えないものとして扱う。
    for (const std::uint32_t index : indices) {
        if (index >= vertices.size()) {
            Core::LogError("SanitizeLoadedModel: vertex index out of range");
            return false;
        }
    }
    bool repaired = false;
    // サブメッシュ範囲がインデックス列を超えていたら使えないものとして扱う。
    for (const ModelSubMesh& subMesh : subMeshes) {
        const std::uint64_t end =
            static_cast<std::uint64_t>(subMesh.indexOffset) + subMesh.indexCount;
        if (end > indices.size()) {
            Core::LogError("SanitizeLoadedModel: submesh range out of bounds");
            return false;
        }
    }
    // PBRのスカラー値も非有限値・範囲外を安全な値へ寄せる。
    for (ModelSubMesh& subMesh : subMeshes) {
        const auto clampScalar = [&repaired](float& value, float minValue, float maxValue,
                                             float fallback) {
            const float clamped =
                std::isfinite(value) ? std::clamp(value, minValue, maxValue) : fallback;
            if (clamped != value) {
                repaired = true;
            }
            value = clamped;
        };
        clampScalar(subMesh.roughness, 0.0f, 1.0f, 0.5f);
        clampScalar(subMesh.metallic, 0.0f, 1.0f, 0.0f);
        clampScalar(subMesh.ambientOcclusion, 0.0f, 1.0f, 1.0f);
        clampScalar(subMesh.normalScale, 0.0f, 4.0f, 1.0f);
    }
    // 発光の色と強さは非有限値・範囲外を安全な値へ寄せる（描画側で
    // 画面全体が壊れないようにする）。
    for (ModelSubMesh& subMesh : subMeshes) {
        const Core::Color before = subMesh.emissiveColor;
        subMesh.emissiveColor.r = ClampEmissiveColorChannel(before.r);
        subMesh.emissiveColor.g = ClampEmissiveColorChannel(before.g);
        subMesh.emissiveColor.b = ClampEmissiveColorChannel(before.b);
        subMesh.emissiveColor.a = 1.0f;
        const float intensity = ClampEmissiveIntensity(subMesh.emissiveIntensity);
        if (subMesh.emissiveColor.r != before.r || subMesh.emissiveColor.g != before.g ||
            subMesh.emissiveColor.b != before.b || intensity != subMesh.emissiveIntensity) {
            repaired = true;
        }
        subMesh.emissiveIntensity = intensity;
    }

    // 骨格の親子関係: 親は自分より前にある前提でFKが計算されるため、
    // 範囲外・自己参照・後方参照はルート扱いへ寄せる。
    const int boneCount = static_cast<int>(skeleton.bones.size());
    for (int i = 0; i < boneCount; ++i) {
        ModelBone& bone = skeleton.bones[static_cast<std::size_t>(i)];
        if (bone.parent < -1 || bone.parent >= i) {
            bone.parent = -1;
            bone.bindLocal = bone.bindWorld;
            repaired = true;
        }
        // 非有限の行列は単位行列へ寄せる（パレット全体へ伝播させない）。
        if (!IsFiniteMat4(bone.bindLocal)) {
            bone.bindLocal = Core::Mat4Identity();
            repaired = true;
        }
        if (!IsFiniteMat4(bone.bindWorld)) {
            bone.bindWorld = Core::Mat4Identity();
            repaired = true;
        }
        if (!IsFiniteMat4(bone.inverseBind)) {
            bone.inverseBind = Core::Mat4Identity();
            repaired = true;
        }
    }

    // 頂点: 非有限値とボーン参照を安全な値へ寄せる。
    for (ModelVertex& vertex : vertices) {
        if (!IsFiniteVec3(vertex.position)) {
            vertex.position = {};
            repaired = true;
        }
        if (!IsFiniteVec3(vertex.normal) || vertex.normal.Length() <= 0.0f) {
            vertex.normal = {0.0f, 1.0f, 0.0f};
            repaired = true;
        }
        if (!std::isfinite(vertex.uv.x) || !std::isfinite(vertex.uv.y)) {
            vertex.uv = {};
            repaired = true;
        }
        if (!IsFiniteVec3(vertex.tangent) || vertex.tangent.Length() <= 0.0f) {
            vertex.tangent = {1.0f, 0.0f, 0.0f};
            repaired = true;
        }
        if (!std::isfinite(vertex.tangentSign) || vertex.tangentSign == 0.0f) {
            vertex.tangentSign = 1.0f;
            repaired = true;
        }
        float weightSum = 0.0f;
        for (int b = 0; b < 4; ++b) {
            float weight = vertex.boneWeights[b];
            if (!std::isfinite(weight) || weight < 0.0f ||
                vertex.boneIndices[b] >= static_cast<std::uint32_t>(boneCount)) {
                weight = 0.0f;
                vertex.boneIndices[b] = 0;
                repaired = true;
            }
            vertex.boneWeights[b] = weight;
            weightSum += weight;
        }
        // 合計が1でない場合は正規化し直す（合計0はバインドポーズ表示になる）。
        if (weightSum > 0.0f && std::isfinite(weightSum)) {
            if (std::abs(weightSum - 1.0f) > 1e-4f) {
                for (float& weight : vertex.boneWeights) {
                    weight /= weightSum;
                }
                repaired = true;
            }
        }
    }

    // ブレンドシェイプ: 範囲外の頂点参照と非有限オフセットを取り除く。
    for (ModelBlendShapeChannel& channel : skeleton.blendShapes) {
        if (!std::isfinite(channel.defaultWeight)) {
            channel.defaultWeight = 0.0f;
            repaired = true;
        }
        std::vector<ModelBlendShapeChannel::Entry> kept;
        kept.reserve(channel.entries.size());
        for (const ModelBlendShapeChannel::Entry& entry : channel.entries) {
            if (entry.vertex >= vertices.size() || !IsFiniteVec3(entry.positionOffset) ||
                !IsFiniteVec3(entry.normalOffset)) {
                repaired = true;
                continue;
            }
            kept.push_back(entry);
        }
        channel.entries = std::move(kept);
    }

    if (repaired) {
        Core::LogWarning("SanitizeLoadedModel: repaired invalid model data");
    }
    return true;
}

} // namespace MuDX::Engine
