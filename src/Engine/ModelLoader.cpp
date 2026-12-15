#include "ModelLoader.h"

#include <filesystem>
#include <fstream>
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
    std::uint32_t px, py, pz, nx, ny, nz, u, v;
    bool operator==(const VertexKey& other) const {
        return px == other.px && py == other.py && pz == other.pz && nx == other.nx &&
               ny == other.ny && nz == other.nz && u == other.u && v == other.v;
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
                  std::vector<std::uint32_t>& outIndices, ModelTextureInfo& outTexture) {
    outTexture = {};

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

    outVertices.clear();
    outIndices.clear();
    std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> vertexCache;

    const auto getVertexIndex = [&](const ModelVertex& vertex) -> std::uint32_t {
        const VertexKey key{FloatBits(vertex.position.x), FloatBits(vertex.position.y),
                            FloatBits(vertex.position.z), FloatBits(vertex.normal.x),
                            FloatBits(vertex.normal.y),   FloatBits(vertex.normal.z),
                            FloatBits(vertex.uv.x),       FloatBits(vertex.uv.y)};
        const auto it = vertexCache.find(key);
        if (it != vertexCache.end()) {
            return it->second;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(outVertices.size());
        outVertices.push_back(vertex);
        vertexCache[key] = index;
        return index;
    };

    // 全ノードのメッシュをワールド変換込みで統合する。
    for (std::size_t nodeIndex = 0; nodeIndex < scene->nodes.count; ++nodeIndex) {
        const ufbx_node* node = scene->nodes.data[nodeIndex];
        const ufbx_mesh* mesh = node->mesh;
        if (mesh == nullptr) {
            continue;
        }
        const ufbx_matrix normalMatrix = ufbx_matrix_for_normals(&node->geometry_to_world);
        const bool hasUv = mesh->vertex_uv.exists;

        std::vector<std::uint32_t> triIndices;
        for (std::size_t faceIndex = 0; faceIndex < mesh->faces.count; ++faceIndex) {
            const ufbx_face face = mesh->faces.data[faceIndex];
            triIndices.assign(face.num_indices * 3, 0);
            const std::uint32_t numTris =
                ufbx_triangulate_face(triIndices.data(), triIndices.size(), mesh, face);
            for (std::uint32_t i = 0; i < numTris * 3; ++i) {
                // 右手系→左手系変換で巻き方向が逆になるため、各三角形の2番目と3番目を入れ替える。
                const std::uint32_t triBase = (i / 3) * 3;
                const std::uint32_t vertexIndex =
                    triIndices[triBase + (i % 3 == 0 ? 0 : (i % 3 == 1 ? 2 : 1))];
                const ufbx_vec3 position = ufbx_transform_position(
                    &node->geometry_to_world,
                    ufbx_get_vertex_vec3(&mesh->vertex_position, vertexIndex));
                const ufbx_vec3 normal = ufbx_transform_direction(
                    &normalMatrix, ufbx_get_vertex_vec3(&mesh->vertex_normal, vertexIndex));
                ModelVertex vertex;
                vertex.position = {static_cast<float>(position.x), static_cast<float>(position.y),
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
                outIndices.push_back(getVertexIndex(vertex));
            }
        }
    }

    // 最初に見つかった拡散テクスチャを採用する（埋め込みがあれば優先）。
    for (std::size_t i = 0; i < scene->materials.count && outTexture.fileName.empty() &&
                            outTexture.embedded.empty();
         ++i) {
        const ufbx_material* material = scene->materials.data[i];
        const ufbx_texture* texture = material->pbr.base_color.texture;
        if (texture == nullptr) {
            texture = material->fbx.diffuse_color.texture;
        }
        if (texture == nullptr) {
            continue;
        }
        if (texture->content.size > 0) {
            const auto* bytes = static_cast<const std::uint8_t*>(texture->content.data);
            outTexture.embedded.assign(bytes, bytes + texture->content.size);
        } else if (texture->relative_filename.length > 0) {
            outTexture.fileName.assign(texture->relative_filename.data,
                                       texture->relative_filename.length);
        } else if (texture->filename.length > 0) {
            outTexture.fileName.assign(texture->filename.data, texture->filename.length);
        }
    }

    ufbx_free_scene(scene);

    if (outVertices.empty() || outIndices.empty()) {
        Core::LogError("LoadFbxModel: no geometry");
        return false;
    }
    Core::LogInfo("LoadFbxModel: loaded " + std::to_string(outVertices.size()) + " vertices");
    return true;
}

} // namespace MuDX::Engine
