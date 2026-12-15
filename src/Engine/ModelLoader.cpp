#include "ModelLoader.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>

#include "../Core/Log.h"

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

} // namespace MuDX::Engine
