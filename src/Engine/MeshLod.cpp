#include "MeshLod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <unordered_set>

#include "../Core/Log.h"

namespace MuDX::Engine {

namespace {

// 4x4対称行列（QEM用）。上三角10成分を保持する。
struct Quadric {
    double m[10] = {}; // xx xy xz xw yy yz yw zz zw ww

    void AddPlane(double a, double b, double c, double d, double weight) {
        const double p[4] = {a, b, c, d};
        int index = 0;
        for (int i = 0; i < 4; ++i) {
            for (int j = i; j < 4; ++j) {
                m[index++] += weight * p[i] * p[j];
            }
        }
    }
    void Add(const Quadric& other) {
        for (int i = 0; i < 10; ++i) {
            m[i] += other.m[i];
        }
    }
    // 点における誤差（平面までの距離の2乗の重み付き和）。
    double Evaluate(double x, double y, double z) const {
        const double v[4] = {x, y, z, 1.0};
        double sum = 0.0;
        int index = 0;
        for (int i = 0; i < 4; ++i) {
            for (int j = i; j < 4; ++j) {
                sum += (i == j ? 1.0 : 2.0) * m[index++] * v[i] * v[j];
            }
        }
        return sum;
    }
};

struct Triangle {
    std::uint32_t v[3] = {0, 0, 0};
    bool alive = true;
};

struct EdgeCandidate {
    double cost = 0.0;     // QEM＋ペナルティ（優先順位用）
    double qemError = 0.0; // 幾何誤差のみ（誤差上限の判定用）
    std::uint32_t from = 0; // 消える頂点
    std::uint32_t to = 0;   // 生存する頂点
    std::uint32_t version = 0;
    bool operator>(const EdgeCandidate& other) const { return cost > other.cost; }
};

// サブメッシュ1つ分の簡略化器。
class SubMeshSimplifier {
public:
    SubMeshSimplifier(const std::vector<ModelVertex>& vertices,
                      const std::vector<std::uint32_t>& subIndices,
                      const std::vector<char>& morphReferenced, float modelDiagonal)
        : m_vertices(vertices), m_morphReferenced(morphReferenced),
          m_modelDiagonal(std::max(modelDiagonal, 1e-6f)) {
        const std::size_t triangleCount = subIndices.size() / 3;
        m_triangles.reserve(triangleCount);
        for (std::size_t t = 0; t < triangleCount; ++t) {
            Triangle tri;
            tri.v[0] = subIndices[t * 3];
            tri.v[1] = subIndices[t * 3 + 1];
            tri.v[2] = subIndices[t * 3 + 2];
            m_triangles.push_back(tri);
        }
        BuildAdjacency();
        BuildQuadrics();
        BuildEdges();
    }

    std::uint32_t TriangleCount() const {
        std::uint32_t count = 0;
        for (const Triangle& tri : m_triangles) {
            if (tri.alive) {
                ++count;
            }
        }
        return count;
    }

    // 目標三角形数まで崩壊を進める。幾何誤差が上限を超える崩壊は
    // 行わない（髪などの薄い形状が壊れる前に止める）。
    // 実際に到達した三角形数を返す。
    std::uint32_t SimplifyTo(std::uint32_t targetTriangles, double maxQemError) {
        std::uint32_t alive = TriangleCount();
        while (alive > targetTriangles && !m_queue.empty()) {
            const EdgeCandidate candidate = m_queue.top();
            m_queue.pop();
            if (std::sqrt(std::max(candidate.qemError, 0.0)) > maxQemError) {
                continue; // 誤差が大きすぎる崩壊は行わない（近傍変化で再候補化される）
            }
            const std::uint32_t from = FindRoot(candidate.from);
            const std::uint32_t to = FindRoot(candidate.to);
            if (from == to) {
                continue;
            }
            // 古い候補（頂点の版が変わっている）は捨てる。
            if (candidate.version != m_vertexVersion[from] ||
                candidate.from != from || candidate.to != to) {
                continue;
            }
            if (!CanCollapse(from, to)) {
                continue; // この辺は崩壊不可（再試行しない）
            }
            Collapse(from, to);
            m_maxError =
                std::max(m_maxError, std::sqrt(std::max(candidate.qemError, 0.0)));
            alive = TriangleCount();
        }
        return alive;
    }

    // 現在の三角形からインデックス列を作る。
    void AppendIndices(std::vector<std::uint32_t>& out) const {
        for (const Triangle& tri : m_triangles) {
            if (!tri.alive) {
                continue;
            }
            out.push_back(tri.v[0]);
            out.push_back(tri.v[1]);
            out.push_back(tri.v[2]);
        }
    }

    double MaxError() const { return m_maxError; }

private:
    std::uint32_t FindRoot(std::uint32_t vertex) {
        std::uint32_t root = vertex;
        while (m_parent[root] != root) {
            root = m_parent[root];
        }
        while (m_parent[vertex] != root) {
            const std::uint32_t next = m_parent[vertex];
            m_parent[vertex] = root;
            vertex = next;
        }
        return root;
    }

    void BuildAdjacency() {
        m_parent.resize(m_vertices.size());
        m_vertexVersion.assign(m_vertices.size(), 0);
        m_vertexTriangles.assign(m_vertices.size(), {});
        for (std::uint32_t i = 0; i < m_vertices.size(); ++i) {
            m_parent[i] = i;
        }
        for (std::uint32_t t = 0; t < m_triangles.size(); ++t) {
            for (int c = 0; c < 3; ++c) {
                m_vertexTriangles[m_triangles[t].v[c]].push_back(t);
            }
        }
        // 境界辺（このサブメッシュ内で1回だけ現れる辺）を求める。
        std::unordered_map<std::uint64_t, int> edgeUse;
        const auto edgeKey = [](std::uint32_t a, std::uint32_t b) {
            if (a > b) {
                std::swap(a, b);
            }
            return (static_cast<std::uint64_t>(a) << 32) | b;
        };
        for (const Triangle& tri : m_triangles) {
            for (int c = 0; c < 3; ++c) {
                edgeUse[edgeKey(tri.v[c], tri.v[(c + 1) % 3])]++;
            }
        }
        m_boundaryVertex.assign(m_vertices.size(), false);
        m_boundaryEdges.reserve(edgeUse.size());
        for (const auto& [key, use] : edgeUse) {
            if (use == 1) {
                m_boundaryEdges.insert(key);
                m_boundaryVertex[static_cast<std::uint32_t>(key >> 32)] = true;
                m_boundaryVertex[static_cast<std::uint32_t>(key & 0xFFFFFFFFu)] = true;
            }
        }
        m_edgeKeyOf = edgeKey;
    }

    void BuildQuadrics() {
        m_quadrics.assign(m_vertices.size(), Quadric{});
        // 頂点ごとの面法線のばらつき（0: 平坦、1: 正反対の面が混在）。
        std::vector<Core::Vec3> normalSums(m_vertices.size(), Core::Vec3{});
        std::vector<int> normalCounts(m_vertices.size(), 0);
        for (const Triangle& tri : m_triangles) {
            const Core::Vec3& p0 = m_vertices[tri.v[0]].position;
            const Core::Vec3& p1 = m_vertices[tri.v[1]].position;
            const Core::Vec3& p2 = m_vertices[tri.v[2]].position;
            const Core::Vec3 faceNormal =
                Core::Vec3Cross(p1 - p0, p2 - p0).Normalized();
            for (int c = 0; c < 3; ++c) {
                normalSums[tri.v[c]] = normalSums[tri.v[c]] + faceNormal;
                normalCounts[tri.v[c]]++;
            }
        }
        m_normalVariance.assign(m_vertices.size(), 0.0);
        for (std::size_t i = 0; i < m_vertices.size(); ++i) {
            if (normalCounts[i] > 0) {
                const double coherence =
                    normalSums[i].Length() / static_cast<double>(normalCounts[i]);
                m_normalVariance[i] = std::clamp(1.0 - coherence, 0.0, 1.0);
            }
        }
        for (const Triangle& tri : m_triangles) {
            const Core::Vec3& p0 = m_vertices[tri.v[0]].position;
            const Core::Vec3& p1 = m_vertices[tri.v[1]].position;
            const Core::Vec3& p2 = m_vertices[tri.v[2]].position;
            const Core::Vec3 e1 = p1 - p0;
            const Core::Vec3 e2 = p2 - p0;
            Core::Vec3 normal = Core::Vec3Cross(e1, e2);
            const float area2 = normal.Length();
            if (area2 <= 1e-12f) {
                continue;
            }
            normal = normal * (1.0f / area2);
            const double d = -Core::Vec3Dot(normal, p0);
            const double weight = area2 * 0.5; // 面積で重み付け
            for (int c = 0; c < 3; ++c) {
                m_quadrics[tri.v[c]].AddPlane(normal.x, normal.y, normal.z, d, weight);
            }
            // 境界辺には境界に垂直な平面の制約を加える（境界の形を守る）。
            // 髪の束のような薄い形状が崩壊で千切れるのを防ぐ。
            for (int c = 0; c < 3; ++c) {
                const std::uint32_t a = tri.v[c];
                const std::uint32_t b = tri.v[(c + 1) % 3];
                if (m_boundaryEdges.count(m_edgeKeyOf(a, b)) == 0) {
                    continue;
                }
                const Core::Vec3 edgeDir =
                    (m_vertices[b].position - m_vertices[a].position).Normalized();
                Core::Vec3 planeNormal = Core::Vec3Cross(edgeDir, normal);
                const float planeLen = planeNormal.Length();
                if (planeLen <= 1e-12f) {
                    continue;
                }
                planeNormal = planeNormal * (1.0f / planeLen);
                const double pd = -Core::Vec3Dot(planeNormal, m_vertices[a].position);
                const double edgeLength =
                    (m_vertices[b].position - m_vertices[a].position).Length();
                const double boundaryWeight = edgeLength * 10.0;
                m_quadrics[a].AddPlane(planeNormal.x, planeNormal.y, planeNormal.z, pd,
                                       boundaryWeight);
                m_quadrics[b].AddPlane(planeNormal.x, planeNormal.y, planeNormal.z, pd,
                                       boundaryWeight);
            }
        }
    }

    void BuildEdges() {
        std::unordered_set<std::uint64_t> seen;
        for (const Triangle& tri : m_triangles) {
            for (int c = 0; c < 3; ++c) {
                const std::uint32_t a = tri.v[c];
                const std::uint32_t b = tri.v[(c + 1) % 3];
                if (!seen.insert(m_edgeKeyOf(a, b)).second) {
                    continue;
                }
                PushEdge(a, b);
                PushEdge(b, a);
            }
        }
    }

    // 頂点 from を to へ崩壊させるコスト（QEM＋属性ペナルティ）。
    // qemErrorOut へ幾何誤差のみを返す。
    double CollapseCost(std::uint32_t from, std::uint32_t to, double& qemErrorOut) const {
        Quadric combined = m_quadrics[from];
        combined.Add(m_quadrics[to]);
        const Core::Vec3& p = m_vertices[to].position;
        double cost = combined.Evaluate(p.x, p.y, p.z);
        qemErrorOut = cost;

        const double diag2 = static_cast<double>(m_modelDiagonal) * m_modelDiagonal;
        // 境界頂点を非境界へ崩壊させると輪郭が崩れるため強く罰する。
        // 境界同士でも、境界辺でない場合は罰する。
        const bool fromBoundary = m_boundaryVertex[from];
        const bool toBoundary = m_boundaryVertex[to];
        if (fromBoundary && !toBoundary) {
            cost += diag2 * 4.0;
        } else if (fromBoundary && toBoundary &&
                   m_boundaryEdges.count(m_edgeKeyOf(from, to)) == 0) {
            cost += diag2 * 1.0;
        } else if (fromBoundary && toBoundary) {
            // 境界辺の崩壊は輪郭を縮めるため、辺の長さに応じて罰する。
            const double edgeLength =
                (m_vertices[to].position - m_vertices[from].position).Length();
            cost += edgeLength * edgeLength * 2.0;
        }
        // 法線のばらつきが大きい頂点（髪カード等の薄い形状や鋭い稜線）は
        // 崩壊させると穴や折れが生じやすいため罰する。
        cost += diag2 * 0.05 * m_normalVariance[from];
        // UV・法線の差（テクスチャの伸び・陰影の崩れ防止）。
        const ModelVertex& vf = m_vertices[from];
        const ModelVertex& vt = m_vertices[to];
        const double uvDist = std::hypot(static_cast<double>(vf.uv.x - vt.uv.x),
                                         static_cast<double>(vf.uv.y - vt.uv.y));
        cost += diag2 * 0.02 * uvDist;
        const double normalDot = std::clamp(
            static_cast<double>(Core::Vec3Dot(vf.normal, vt.normal)), -1.0, 1.0);
        cost += diag2 * 0.005 * (1.0 - normalDot);
        // 支配ボーンが違う頂点同士の崩壊は変形を壊しやすいため罰する。
        if (DominantBone(vf) != DominantBone(vt)) {
            cost += diag2 * 0.05;
        }
        // モーフ参照頂点を消すと表情の細部が失われるため罰する。
        if (from < m_morphReferenced.size() && m_morphReferenced[from]) {
            cost += diag2 * 0.02;
        }
        return cost;
    }

    static std::uint32_t DominantBone(const ModelVertex& vertex) {
        int best = 0;
        for (int i = 1; i < 4; ++i) {
            if (vertex.boneWeights[i] > vertex.boneWeights[best]) {
                best = i;
            }
        }
        return vertex.boneWeights[best] > 0.0f ? vertex.boneIndices[best] : 0xFFFFFFFFu;
    }

    void PushEdge(std::uint32_t from, std::uint32_t to) {
        EdgeCandidate candidate;
        candidate.cost = CollapseCost(from, to, candidate.qemError);
        candidate.from = from;
        candidate.to = to;
        candidate.version = m_vertexVersion[from];
        m_queue.push(candidate);
    }

    // 崩壊で三角形が裏返らないか、位相が壊れないか確認する。
    bool CanCollapse(std::uint32_t from, std::uint32_t to) const {
        // リンク条件: from と to の共通近傍は、辺 from-to を含む三角形の
        // 対向頂点だけであること。薄い形状を跨ぐ崩壊や穴あきを防ぐ。
        {
            std::unordered_set<std::uint32_t> fromNeighbors;
            std::unordered_set<std::uint32_t> edgeOpposites;
            for (const std::uint32_t t : m_vertexTriangles[from]) {
                const Triangle& tri = m_triangles[t];
                if (!tri.alive) {
                    continue;
                }
                bool hasTo = false;
                for (int c = 0; c < 3; ++c) {
                    if (tri.v[c] == to) {
                        hasTo = true;
                    } else if (tri.v[c] != from) {
                        fromNeighbors.insert(tri.v[c]);
                    }
                }
                if (hasTo) {
                    for (int c = 0; c < 3; ++c) {
                        if (tri.v[c] != from && tri.v[c] != to) {
                            edgeOpposites.insert(tri.v[c]);
                        }
                    }
                }
            }
            for (const std::uint32_t t : m_vertexTriangles[to]) {
                const Triangle& tri = m_triangles[t];
                if (!tri.alive) {
                    continue;
                }
                for (int c = 0; c < 3; ++c) {
                    const std::uint32_t v = tri.v[c];
                    if (v != to && v != from && fromNeighbors.count(v) > 0 &&
                        edgeOpposites.count(v) == 0) {
                        return false;
                    }
                }
            }
        }
        const Core::Vec3& toPos = m_vertices[to].position;
        for (const std::uint32_t t : m_vertexTriangles[from]) {
            const Triangle& tri = m_triangles[t];
            if (!tri.alive) {
                continue;
            }
            if (tri.v[0] == to || tri.v[1] == to || tri.v[2] == to) {
                continue; // 辺を共有する三角形は消えるだけ
            }
            const Core::Vec3& p0 = m_vertices[tri.v[0]].position;
            const Core::Vec3& p1 = m_vertices[tri.v[1]].position;
            const Core::Vec3& p2 = m_vertices[tri.v[2]].position;
            const Core::Vec3 before = Core::Vec3Cross(p1 - p0, p2 - p0);
            Core::Vec3 q[3] = {p0, p1, p2};
            for (int c = 0; c < 3; ++c) {
                if (tri.v[c] == from) {
                    q[c] = toPos;
                }
            }
            const Core::Vec3 after = Core::Vec3Cross(q[1] - q[0], q[2] - q[0]);
            if (Core::Vec3Dot(before, after) <= 0.0f) {
                return false; // 裏返り・退化
            }
            // 面積が極端に潰れる崩壊も防ぐ（薄い形状の穴あき防止）。
            const float beforeArea = before.Length();
            const float afterArea = after.Length();
            if (beforeArea > 1e-12f && afterArea < beforeArea * 0.05f) {
                return false;
            }
        }
        return true;
    }

    void Collapse(std::uint32_t from, std::uint32_t to) {
        m_parent[from] = to;
        m_quadrics[to].Add(m_quadrics[from]);
        ++m_vertexVersion[to];
        ++m_vertexVersion[from];
        // from の三角形を to へ移し、退化したものを消す。
        std::vector<std::uint32_t> moved;
        for (const std::uint32_t t : m_vertexTriangles[from]) {
            Triangle& tri = m_triangles[t];
            if (!tri.alive) {
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                if (tri.v[c] == from) {
                    tri.v[c] = to;
                }
            }
            if (tri.v[0] == tri.v[1] || tri.v[1] == tri.v[2] || tri.v[2] == tri.v[0]) {
                tri.alive = false;
            } else {
                moved.push_back(t);
            }
        }
        m_vertexTriangles[from].clear();
        auto& toTriangles = m_vertexTriangles[to];
        toTriangles.insert(toTriangles.end(), moved.begin(), moved.end());
        // to の近傍辺のコストを再計算する。
        std::unordered_set<std::uint32_t> neighbors;
        for (const std::uint32_t t : toTriangles) {
            const Triangle& tri = m_triangles[t];
            if (!tri.alive) {
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                if (tri.v[c] != to) {
                    neighbors.insert(tri.v[c]);
                }
            }
        }
        for (const std::uint32_t neighbor : neighbors) {
            PushEdge(to, neighbor);
            PushEdge(neighbor, to);
        }
    }

    const std::vector<ModelVertex>& m_vertices;
    const std::vector<char>& m_morphReferenced;
    float m_modelDiagonal = 1.0f;
    std::vector<Triangle> m_triangles;
    std::vector<std::uint32_t> m_parent;
    std::vector<std::uint32_t> m_vertexVersion;
    std::vector<std::vector<std::uint32_t>> m_vertexTriangles;
    std::vector<Quadric> m_quadrics;
    std::vector<double> m_normalVariance;
    std::vector<char> m_boundaryVertex;
    std::unordered_set<std::uint64_t> m_boundaryEdges;
    std::uint64_t (*m_edgeKeyOf)(std::uint32_t, std::uint32_t) = nullptr;
    std::priority_queue<EdgeCandidate, std::vector<EdgeCandidate>,
                        std::greater<EdgeCandidate>>
        m_queue;
    double m_maxError = 0.0;
};

} // namespace

std::vector<LodMeshData> GenerateMeshLods(const std::vector<ModelVertex>& vertices,
                                          const std::vector<std::uint32_t>& indices,
                                          const std::vector<ModelSubMesh>& subMeshes,
                                          const ModelImportSettings& settings,
                                          const std::vector<char>& morphReferencedIn) {
    std::vector<LodMeshData> result;
    if (!settings.lodEnabled || settings.lodLevels <= 0 || vertices.empty() ||
        indices.size() < 3) {
        return result;
    }
    const std::uint32_t totalTriangles = static_cast<std::uint32_t>(indices.size() / 3);
    // 三角形数が少ないモデルはLODの効果が薄いため生成しない。
    constexpr std::uint32_t kMinTrianglesForLod = 512;
    if (totalTriangles < kMinTrianglesForLod) {
        return result;
    }
    // モーフ参照頂点（崩壊ペナルティ用）。渡されなければ全て無し。
    std::vector<char> morphReferenced = morphReferencedIn;
    morphReferenced.resize(vertices.size(), 0);

    // モデル全体の対角線（ペナルティの尺度）。
    Core::Vec3 minPos = vertices[0].position;
    Core::Vec3 maxPos = vertices[0].position;
    for (const ModelVertex& v : vertices) {
        minPos.x = std::min(minPos.x, v.position.x);
        minPos.y = std::min(minPos.y, v.position.y);
        minPos.z = std::min(minPos.z, v.position.z);
        maxPos.x = std::max(maxPos.x, v.position.x);
        maxPos.y = std::max(maxPos.y, v.position.y);
        maxPos.z = std::max(maxPos.z, v.position.z);
    }
    const float diagonal = (maxPos - minPos).Length();

    // サブメッシュ範囲（無い場合は全体を1つとして扱う）。
    struct Range {
        std::uint32_t offset;
        std::uint32_t count;
    };
    std::vector<Range> ranges;
    if (subMeshes.empty()) {
        ranges.push_back({0, static_cast<std::uint32_t>(indices.size())});
    } else {
        for (const ModelSubMesh& sub : subMeshes) {
            ranges.push_back({sub.indexOffset, sub.indexCount});
        }
    }

    const float ratios[2] = {settings.lod1Ratio, settings.lod2Ratio};
    const int levels = std::clamp(settings.lodLevels, 0, 2);
    // 小さいサブメッシュは崩壊させない（目などの細部を守る）。
    constexpr std::uint32_t kMinSubMeshTriangles = 64;

    for (int level = 0; level < levels; ++level) {
        const float ratio = std::clamp(ratios[level], 0.02f, 0.95f);
        LodMeshData lod;
        lod.subMeshOffsets.reserve(ranges.size());
        lod.subMeshCounts.reserve(ranges.size());
        double maxError = 0.0;
        for (const Range& range : ranges) {
            const std::uint32_t offset =
                static_cast<std::uint32_t>(lod.indices.size());
            const std::uint32_t subTriangles = range.count / 3;
            if (subTriangles < kMinSubMeshTriangles || range.offset + range.count > indices.size()) {
                // そのまま使う（範囲が不正な場合も元の列を保つ）。
                const std::uint32_t safeCount =
                    range.offset < indices.size()
                        ? std::min(range.count,
                                   static_cast<std::uint32_t>(indices.size()) - range.offset)
                        : 0;
                lod.indices.insert(lod.indices.end(), indices.begin() + range.offset,
                                   indices.begin() + range.offset + safeCount);
                lod.subMeshOffsets.push_back(offset);
                lod.subMeshCounts.push_back(safeCount);
                continue;
            }
            std::vector<std::uint32_t> subIndices(indices.begin() + range.offset,
                                                  indices.begin() + range.offset + range.count);
            SubMeshSimplifier simplifier(vertices, subIndices, morphReferenced, diagonal);
            const std::uint32_t target = std::max<std::uint32_t>(
                1, static_cast<std::uint32_t>(std::lround(subTriangles * ratio)));
            // 幾何誤差の上限（モデル対角線に対する割合）。薄い形状が
            // 壊れる前に止めるため、目標に届かなくても上限を優先する。
            const double maxQemError =
                static_cast<double>(diagonal) * (level == 0 ? 0.006 : 0.012);
            simplifier.SimplifyTo(target, maxQemError);
            simplifier.AppendIndices(lod.indices);
            maxError = std::max(maxError, simplifier.MaxError());
            lod.subMeshOffsets.push_back(offset);
            lod.subMeshCounts.push_back(
                static_cast<std::uint32_t>(lod.indices.size()) - offset);
        }
        lod.triangleCount = static_cast<std::uint32_t>(lod.indices.size() / 3);
        lod.maxError = static_cast<float>(maxError);
        // 削減がほとんど効いていない段は採用しない（無駄なバッファを作らない）。
        if (lod.triangleCount == 0 ||
            lod.triangleCount >= static_cast<std::uint32_t>(totalTriangles * 0.98f)) {
            break;
        }
        result.push_back(std::move(lod));
    }
    return result;
}

float ComputeScreenFraction(float worldRadius, float distance, float projectionScale,
                            bool perspective) {
    if (!std::isfinite(worldRadius) || worldRadius <= 0.0f ||
        !std::isfinite(projectionScale) || projectionScale <= 0.0f) {
        return 1.0f;
    }
    const float divisor = perspective ? std::max(distance, 1e-4f) : 1.0f;
    if (!std::isfinite(divisor)) {
        return 1.0f;
    }
    return worldRadius * projectionScale / divisor;
}

int SelectLodLevel(float screenFraction, int currentLevel, float lodBias, int forcedLod,
                   int availableLevels) {
    if (availableLevels <= 1) {
        return 0;
    }
    const int maxLevel = availableLevels - 1;
    if (forcedLod >= 0) {
        return std::clamp(forcedLod, 0, maxLevel);
    }
    const float bias = (std::isfinite(lodBias) && lodBias > 0.0f) ? lodBias : 1.0f;
    const float fraction =
        (std::isfinite(screenFraction) ? screenFraction : 1.0f) * bias;
    // 投影サイズ（画面高さに対する半径の割合）の閾値。
    constexpr float kLod0Threshold = 0.25f;
    constexpr float kLod1Threshold = 0.08f;
    int desired = fraction > kLod0Threshold ? 0 : (fraction > kLod1Threshold ? 1 : 2);
    desired = std::min(desired, maxLevel);
    const int current = std::clamp(currentLevel, 0, maxLevel);
    if (desired < current) {
        // 細かい段へ戻るときは1.25倍の余裕を要求し、境界付近の
        // ちらつきを防ぐ。
        const float upThreshold =
            (desired == 0 ? kLod0Threshold : kLod1Threshold) * 1.25f;
        if (fraction <= upThreshold) {
            return current;
        }
    }
    return desired;
}

} // namespace MuDX::Engine
