#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>

#include <d3d11.h>
#include <wrl/client.h>

#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"
#include "../Graphics/Texture.h"
#include "Camera.h"
#include "Font.h"
#include "ParticleSystem.h"
#include "Scene.h"

namespace MuDX::Engine {

// シーンを描画する。メインカメラがあればそれを使い、なければエディタカメラを使う。
// ライティングは平行光源＋環境光。選択中エンティティの枠と地面グリッドも描ける。
class SceneRenderer {
public:
    bool Initialize(Graphics::GraphicsDevice& graphics);

    // アセット相対パスの解決基準フォルダ（エディタ: シーンのフォルダ、Player: exeのフォルダ）。
    void SetAssetBaseDirectory(const std::wstring& directory) { m_assetBaseDirectory = directory; }

    // ビュー行列と投影行列は呼び出し側が決める（エディタカメラ / メインカメラ）。
    // selectedId が0なら選択枠なし。drawGrid でグリッドを描く
    // （gridOnXY が true ならXY平面、false なら地面XZ平面）。
    void Render(const Scene& scene, const Core::Mat4& view, const Core::Mat4& projection,
                std::uint32_t selectedId, bool drawGrid, bool gridOnXY = false,
                const ParticleSystem* particles = nullptr);

private:
    struct Mesh {
        // マテリアルごとの描画範囲とテクスチャ（FBXのサブメッシュ）。
        struct SubMesh {
            std::uint32_t indexOffset = 0;
            std::uint32_t indexCount = 0;
            std::string texturePath;           // アセット基準の相対パス
            Graphics::Texture embeddedTexture; // FBX埋め込みテクスチャ
            bool hasEmbeddedTexture = false;
            bool alphaCutout = false; // アルファ切り抜き＋両面描画
        };
        Graphics::VertexBuffer vertexBuffer;
        Graphics::IndexBuffer indexBuffer;
        std::vector<SubMesh> subMeshes;
        // 輪郭線（シルエット）計算用のCPU側ジオメトリ。
        struct Edge {
            std::uint32_t v0 = 0;
            std::uint32_t v1 = 0;
            std::int32_t tri0 = -1;
            std::int32_t tri1 = -1;
            bool crease = false; // 面の角度が大きい稜線
        };
        std::vector<Core::Vec3> cpuPositions;
        std::vector<std::uint32_t> cpuIndices;
        std::vector<Edge> edges;
    };

    // useSubMeshTextures が true の場合、サブメッシュごとのテクスチャで描く
    // （texture はテクスチャ未設定サブメッシュの代替として使う）。
    // transparentPass が true の場合は半透明サブメッシュだけを描く（false はそれ以外）。
    void DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                  Graphics::Texture& texture, const Core::Color& tint, float uvRepeat,
                  D3D11_PRIMITIVE_TOPOLOGY topology, bool useSubMeshTextures = false,
                  bool transparentPass = false);
    // メッシュの見た目に沿った輪郭線（シルエット＋稜線）を線で描く。
    void DrawSelectionOutline(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& view,
                              const Core::Mat4& viewProjection, const Core::Color& color);
    // CPU側ジオメトリから辺の隣接情報を作る。
    static void BuildEdges(Mesh& mesh);
    // サブメッシュのアルファ描画方式をテクスチャのアルファ統計から決める。
    // 0: 不透明、1: 切り抜き、2: 半透明ブレンド。
    int SubMeshAlphaMode(Mesh::SubMesh& subMesh, Graphics::Texture& fallbackTexture);
    // スプライトとテキスト（半透明）を奥から順に描く。不透明メッシュの後に呼ぶ。
    void DrawSprites(const Scene& scene, const Core::Mat4& view,
                     const Core::Mat4& viewProjection);
    // パーティクル（ビルボード）を描く。スプライトの後に呼ぶ。
    void DrawParticles(const Scene& scene, const ParticleSystem& particles,
                       const Core::Mat4& view, const Core::Mat4& viewProjection);

    struct FontEntry {
        Font font;
        Graphics::Texture atlasTexture;
        bool loadFailed = false;
    };
    // フォントを取得する（空パスはOS標準フォント。キャッシュ付き）。
    FontEntry& GetFont(const std::string& relativePath);

    // 相対パスのテクスチャを取得する（キャッシュ付き）。失敗時は白テクスチャ。
    Graphics::Texture& GetTexture(const std::string& relativePath);
    // 相対パスのOBJモデルを取得する（キャッシュ付き）。失敗時は立方体。
    Mesh& GetModelMesh(const std::string& relativePath);
    std::wstring ResolveAssetPath(const std::string& relativePath) const;

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
    Graphics::Texture m_whiteTexture;
    Graphics::Texture m_checkerTexture;
    Graphics::Texture m_particleTexture; // 柔らかい円（既定のパーティクル画像）

    // スプライト用（ライティングなし、アルファブレンド）。
    Graphics::VertexShader m_spriteVertexShader;
    Graphics::PixelShader m_spritePixelShader;
    Graphics::ConstantBuffer m_spriteConstantBuffer;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_spriteBlendState;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_additiveBlendState;
    Graphics::VertexBuffer m_particleVertexBuffer;
    Graphics::IndexBuffer m_particleIndexBuffer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_spriteDepthState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_spriteRasterizerState;
    Graphics::VertexBuffer m_lineBuffer;
    std::uint32_t m_lineCapacity = 0;

    Mesh m_cubeMesh;
    Mesh m_planeMesh;
    Mesh m_cylinderMesh;
    Mesh m_sphereMesh;
    Mesh m_wireCubeMesh;
    Mesh m_wireSphereMesh;
    Mesh m_gridMesh;
    Mesh m_gridXYMesh;
    Mesh m_spriteQuadMesh;

    // Render() がシーンのライトから設定する現在のライト定数。
    Core::Color m_lightDirection{0.4f, 0.8f, -0.3f, 1.0f};
    Core::Color m_lightColor{1.0f, 1.0f, 1.0f, 1.0f};

    std::wstring m_assetBaseDirectory;
    std::map<std::string, FontEntry> m_fontCache;
    std::map<std::string, Graphics::Texture> m_textureCache;
    std::map<std::string, Mesh> m_modelCache;
    std::set<std::string> m_failedAssets; // 読み込み失敗済み（再試行とログ連発を防ぐ）
};

} // namespace MuDX::Engine
