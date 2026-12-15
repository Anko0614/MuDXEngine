#include "ModelLoader.h"

#include <filesystem>
#include <fstream>
#include <cctype>
#include <cstring>
#include <map>
#include <unordered_map>
#include <sstream>
#include <string>
#include <tuple>

#include "../Core/Log.h"

#include "../../third_party/ufbx/ufbx.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace MuDX::Engine {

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

    Core::LogInfo("LoadObjModel: loaded " + std::to_string(outVertices.size()) + " vertices");
    return true;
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
    bool operator==(const VertexKey& other) const {
        return px == other.px && py == other.py && pz == other.pz && nx == other.nx &&
               ny == other.ny && nz == other.nz && u == other.u && v == other.v &&
               cr == other.cr && cg == other.cg && cb == other.cb;
    }
};

struct VertexKeyHash {
    std::size_t operator()(const VertexKey& key) const {
        std::size_t hash = key.px * 2654435761u;
        hash ^= key.py * 40503u + (hash << 6) + (hash >> 2);
        hash ^= key.pz * 2654435761u + (hash << 6) + (hash >> 2);
        hash ^= key.nx * 40503u + (hash << 6) + (hash >> 2);
        hash ^= key.ny * 2654435761u + (hash << 6) + (hash >> 2);
        hash ^= key.nz * 40503u + (hash << 6) + (hash >> 2);
        hash ^= key.u * 2654435761u + (hash << 6) + (hash >> 2);
        hash ^= key.v * 40503u + (hash << 6) + (hash >> 2);
        hash ^= key.cr * 2654435761u + (hash << 6) + (hash >> 2);
        hash ^= key.cg * 40503u + (hash << 6) + (hash >> 2);
        hash ^= key.cb * 2654435761u + (hash << 6) + (hash >> 2);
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
                  std::vector<ModelSubMesh>& outSubMeshes) {
    outSubMeshes.clear();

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

    // マテリアルのテクスチャ情報を取り出す。
    const auto materialTexture = [](const ufbx_material* material) {
        ModelTextureInfo info;
        if (material == nullptr) {
            return info;
        }
        const ufbx_texture* texture = material->pbr.base_color.texture;
        if (texture == nullptr) {
            texture = material->fbx.diffuse_color.texture;
        }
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

    outVertices.clear();
    outIndices.clear();
    std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> vertexCache;

    const auto getVertexIndex = [&](const ModelVertex& vertex) -> std::uint32_t {
        const VertexKey key{FloatBits(vertex.position.x), FloatBits(vertex.position.y),
                            FloatBits(vertex.position.z), FloatBits(vertex.normal.x),
                            FloatBits(vertex.normal.y),   FloatBits(vertex.normal.z),
                            FloatBits(vertex.uv.x),       FloatBits(vertex.uv.y),
                            FloatBits(vertex.color.r),    FloatBits(vertex.color.g),
                            FloatBits(vertex.color.b)};
        const auto it = vertexCache.find(key);
        if (it != vertexCache.end()) {
            return it->second;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(outVertices.size());
        outVertices.push_back(vertex);
        vertexCache[key] = index;
        return index;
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
        const ufbx_matrix normalMatrix = ufbx_matrix_for_normals(&node->geometry_to_world);
        const bool hasUv = mesh->vertex_uv.exists;
        const bool hasVertexColor = mesh->vertex_color.exists;
        const ufbx_skin_deformer* skin =
            mesh->skin_deformers.count > 0 ? mesh->skin_deformers.data[0] : nullptr;

        // ブレンドシェイプの静的ウェイトを頂点（位置インデックス）ごとに集める。
        std::unordered_map<std::uint32_t, ufbx_vec3> blendOffsets;
        for (std::size_t d = 0; d < mesh->blend_deformers.count; ++d) {
            const ufbx_blend_deformer* deformer = mesh->blend_deformers.data[d];
            for (std::size_t c = 0; c < deformer->channels.count; ++c) {
                const ufbx_blend_channel* channel = deformer->channels.data[c];
                if (channel->weight <= 0.0 || channel->target_shape == nullptr) {
                    continue;
                }
                const ufbx_blend_shape* shape = channel->target_shape;
                const double weight = channel->weight > 1.0 ? 1.0 : channel->weight;
                for (std::size_t o = 0; o < shape->num_offsets; ++o) {
                    const std::uint32_t vertexIndex = shape->offset_vertices.data[o];
                    if (vertexIndex >= mesh->num_vertices) {
                        continue;
                    }
                    ufbx_vec3& offset = blendOffsets[vertexIndex];
                    offset.x += shape->position_offsets.data[o].x * weight;
                    offset.y += shape->position_offsets.data[o].y * weight;
                    offset.z += shape->position_offsets.data[o].z * weight;
                }
            }
        }

        // スキニング行列を位置インデックスごとに計算する（バインドポーズ評価）。
        std::unordered_map<std::uint32_t, ufbx_matrix> skinMatrices;
        const auto skinMatrixFor = [&](std::uint32_t positionIndex) -> const ufbx_matrix& {
            const auto it = skinMatrices.find(positionIndex);
            if (it != skinMatrices.end()) {
                return it->second;
            }
            ufbx_matrix blended = {};
            double totalWeight = 0.0;
            if (skin != nullptr && positionIndex < skin->vertices.count) {
                const ufbx_skin_vertex& skinVertex = skin->vertices.data[positionIndex];
                for (std::uint32_t w = 0; w < skinVertex.num_weights; ++w) {
                    const ufbx_skin_weight& weight =
                        skin->weights.data[skinVertex.weight_begin + w];
                    if (weight.cluster_index >= skin->clusters.count || weight.weight <= 0.0) {
                        continue;
                    }
                    const ufbx_matrix& m =
                        skin->clusters.data[weight.cluster_index]->geometry_to_world;
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 4; ++c) {
                            blended.cols[c].v[r] += m.cols[c].v[r] * weight.weight;
                        }
                    }
                    totalWeight += weight.weight;
                }
            }
            if (totalWeight > 0.0) {
                for (int r = 0; r < 3; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        blended.cols[c].v[r] /= totalWeight;
                    }
                }
            } else {
                blended = node->geometry_to_world;
            }
            return skinMatrices.emplace(positionIndex, blended).first->second;
        };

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
                for (std::uint32_t i = 0; i < numTris * 3; ++i) {
                    // 右手系→左手系変換で巻き方向が逆になるため、各三角形の2番目と3番目を入れ替える。
                    const std::uint32_t triBase = (i / 3) * 3;
                    const std::uint32_t vertexIndex =
                        triIndices[triBase + (i % 3 == 0 ? 0 : (i % 3 == 1 ? 2 : 1))];
                    const std::uint32_t positionIndex =
                        static_cast<std::uint32_t>(mesh->vertex_position.indices.data[vertexIndex]);
                    ufbx_vec3 localPosition =
                        ufbx_get_vertex_vec3(&mesh->vertex_position, vertexIndex);
                    const auto blendIt = blendOffsets.find(positionIndex);
                    if (blendIt != blendOffsets.end()) {
                        localPosition.x += blendIt->second.x;
                        localPosition.y += blendIt->second.y;
                        localPosition.z += blendIt->second.z;
                    }
                    const ufbx_matrix& vertexMatrix =
                        skin != nullptr ? skinMatrixFor(positionIndex) : node->geometry_to_world;
                    const ufbx_matrix vertexNormalMatrix =
                        skin != nullptr ? ufbx_matrix_for_normals(&vertexMatrix) : normalMatrix;
                    const ufbx_vec3 position =
                        ufbx_transform_position(&vertexMatrix, localPosition);
                    const ufbx_vec3 normal = ufbx_transform_direction(
                        &vertexNormalMatrix,
                        ufbx_get_vertex_vec3(&mesh->vertex_normal, vertexIndex));
                    ModelVertex vertex;
                    vertex.position = {static_cast<float>(position.x),
                                       static_cast<float>(position.y),
                                       static_cast<float>(position.z)};
                    vertex.normal = Core::Vec3{static_cast<float>(normal.x),
                                               static_cast<float>(normal.y),
                                               static_cast<float>(normal.z)}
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
                    group.indices.push_back(getVertexIndex(vertex));
                }
            };

            if (mesh->material_parts.count > 0) {
                const ufbx_mesh_part& part = mesh->material_parts.data[partIndex];
                for (std::size_t f = 0; f < part.face_indices.count; ++f) {
                    appendFace(mesh->faces.data[part.face_indices.data[f]]);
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
        outSubMeshes.push_back(std::move(subMesh));
        outIndices.insert(outIndices.end(), group.indices.begin(), group.indices.end());
    }

    ufbx_free_scene(scene);

    if (outVertices.empty() || outIndices.empty()) {
        Core::LogError("LoadFbxModel: no geometry");
        return false;
    }
    Core::LogInfo("LoadFbxModel: loaded " + std::to_string(outVertices.size()) + " vertices, " +
                  std::to_string(outSubMeshes.size()) + " submeshes");
    return true;
}

} // namespace MuDX::Engine
