#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "../Graphics/Buffer.h"
#include "../Graphics/GraphicsDevice.h"
#include "../Graphics/Shader.h"
#include "../Graphics/Texture.h"
#include "AnimationSystem.h"
#include "AssetImport.h"
#include "Camera.h"
#include "FogMath.h"
#include "Font.h"
#include "IblMath.h"
#include "LightMath.h"
#include "MeshStatsInfo.h"
#include "Material.h"
#include "MeshLod.h"
#include "ModelLoader.h"
#include "ParticleSystem.h"
#include "Scene.h"
#include "ScreenUi.h"
#include "TextureImporter.h"
#include "SkyMath.h"
#include "ShadowMapMath.h"

namespace MuDX::Engine {

// シーンを描画する。メインカメラがあればそれを使い、なければエディタカメラを使う。
// ライティングは平行光源＋環境光。選択中エンティティの枠と地面グリッドも描ける。
class SceneRenderer {
public:
    ~SceneRenderer(); // LOD生成ワーカーを停止する
    bool Initialize(Graphics::GraphicsDevice& graphics);

    // アセット相対パスの解決基準フォルダ（エディタ: シーンのフォルダ、Player: exeのフォルダ）。
    void SetAssetBaseDirectory(const std::wstring& directory) { m_assetBaseDirectory = directory; }

    // ビュー行列と投影行列は呼び出し側が決める（エディタカメラ / メインカメラ）。
    // selectedIds が空なら選択枠なし（複数選択では全てに輪郭を描く）。
    // drawGrid でグリッドを描く（gridOnXY が true ならXY平面、false なら地面XZ平面）。
    // countDrawCalls が false の場合はドローコール計測を行わず、前回の
    // 計測結果を保持する（エディタでScene/Gameの両ビューを描くときに、
    // 統計表示が二重計上にならないよう片方だけ数えるため）。
    // clearColor は呼び出し側が描画先をクリアした色（表示用sRGB値）。
    // ポストプロセス有効時のHDR背景色に使う。
    void Render(const Scene& scene, const Core::Mat4& view, const Core::Mat4& projection,
                const std::vector<std::uint32_t>& selectedIds, bool drawGrid,
                bool gridOnXY = false, const ParticleSystem* particles = nullptr,
                const AnimationSystem* animation = nullptr,
                const ScreenUiSystem* screenUi = nullptr, bool countDrawCalls = true,
                const Core::Color& clearColor = {0.05f, 0.06f, 0.10f, 1.0f});

    // エンティティのメッシュのモデル空間バウンディング球を取得する
    // （エディタのフォーカス計算用）。メッシュが無い場合は false。
    bool GetMeshBounds(const Entity& entity, Core::Vec3& outCenter, float& outRadius);

    // エンティティのモデル骨格を取得する（エディタのボーン選択・自動検出用）。
    // スキン付きモデルでない場合は nullptr。
    const ModelSkeleton* GetModelSkeleton(const Entity& entity);

    // モデルをサムネイル用レンダーターゲットへ描く（エディタのProjectパネル用）。
    // バウンディング球に合わせた固定カメラでバインドポーズを描き、
    // 結果は target の表示用テクスチャへ解決済みの状態で返す。
    // 描画前後の出力先・ビューポート・バインド状態は復元する。
    bool RenderModelThumbnail(const std::string& relativePath,
                              Graphics::GraphicsDevice::RenderTarget& target);

    // 直近の Render() でのドローコール数（DrawIndexed の呼び出し回数）。
    // total は全パス合計、shadow はシャドウマップ分、outline は選択輪郭分、
    // main はそれ以外（本体・半透明・スプライト・パーティクル・グリッド・
    // ポストプロセス等）。サムネイル描画は数えない。
    struct DrawCallStats {
        std::uint32_t total = 0;
        std::uint32_t main = 0;
        std::uint32_t shadow = 0;
        std::uint32_t outline = 0;
    };
    DrawCallStats GetDrawCallStats() const { return m_lastDrawCallStats; }

    // 直近の Render() でのライト統計（Scene Stats と Inspector の理由表示用）。
    struct LightFrameStats {
        std::uint32_t totalLights = 0;
        std::uint32_t directionalLights = 0;
        std::uint32_t localLights = 0;          // 描画に使った局所ライト数
        std::uint32_t droppedLocalLights = 0;   // 上限で落とした局所ライト数
        std::uint32_t droppedDirectionalLights = 0;
        std::uint32_t clusterCount = 0;
        std::uint32_t activeClusters = 0;
        std::uint32_t maxLightsPerCluster = 0;
        std::uint32_t clusterAssignments = 0;
        std::uint32_t truncatedClusterAssignments = 0;
        std::uint32_t directionalShadowCount = 0;
        std::uint32_t spotShadowCount = 0;
        std::uint32_t pointShadowCount = 0;
        std::uint32_t droppedShadowLights = 0;
        // エンティティIDごとの影の状態（Inspectorの理由表示用）。
        std::map<std::uint32_t, ShadowLightStatus> shadowStatusByEntity;
        // 上限で落とした局所ライトのエンティティID。
        std::unordered_set<std::uint32_t> droppedLocalLightIds;
    };
    const LightFrameStats& GetLightFrameStats() const { return m_lightFrameStats; }

    // テクスチャの非同期読み込みが完了するたびに増える世代番号。
    // 統計表示などの再計算判定に使う（読み込み完了後に数値が変わるため）。
    std::uint64_t GetTextureLoadGeneration() const {
        return m_textureDecoder.GetGeneration() + m_textureImporter.GetGeneration();
    }

    // インポートキャッシュへの書き込みを許可するか（Playerでは配布
    // フォルダを汚さないよう無効化する）。
    // GPUの圧縮形式対応状況（Build Gameのクッキングで使う）。
    TextureFormatSupport GetTextureFormatSupport() const { return m_formatSupport; }
    void SetImportCacheWriteEnabled(bool enabled) {
        m_textureImporter.SetCacheWriteEnabled(enabled);
        m_lodCacheWriteEnabled = enabled;
    }

    // エンティティのメッシュ統計情報を取得する（エディタのScene Stats用）。
    // MeshRendererが無い場合は false。モデルは必要に応じて読み込む
    // （描画時と同じキャッシュを使う）。読み込めない場合は代替メッシュ
    // （立方体）の数値を返し、resolved を false にする。
    bool GetMeshStatsInfo(const Entity& entity, MeshStatsInfo& out);
    // テクスチャパスの統計情報を取得する（usage は描画時の用途で、
    // 圧縮形式の解決に使う）。参照を返せた場合は true（読み込み失敗でも
    // resolved=false の参照を返す）。空パスは false。
    bool GetTextureStatsInfo(const std::string& relativePath, TextureUsage usage,
                             MeshTextureStatsRef& out);
    // スカイボックス用パノラマ画像の統計情報を取得する（縮小読み込みした
    // 実テクスチャの寸法を返す）。参照を返せた場合は true。空パスは false。
    bool GetSkyTextureStatsInfo(const std::string& relativePath, MeshTextureStatsRef& out);
    // フォントのグリフアトラスの統計情報を取得する（空パスはOS標準フォント）。
    // 参照を返せた場合は true（読み込み失敗でも resolved=false の参照を返す）。
    bool GetFontStatsInfo(const std::string& fontPath, MeshTextureStatsRef& out);

    // 指定パスの読み込みキャッシュを忘れる（エディタのアセット操作用）。
    // テクスチャ・モデル・フォント・失敗キャッシュと非同期デコードの
    // 状態を消し、そのパスを参照するモデルのキャッシュも作り直させる。
    // ファイルの移動・改名・削除後に古い内容が表示されないようにする。
    void ForgetAsset(const std::string& relativePath);

    // マテリアルアセットの編集中プレビュー（エディタ用）。
    // 設定中はファイルの内容より優先して描画に使われ、確定時に
    // ClearMaterialPreview で外す。編集中の値を参照する全エンティティへ
    // 即時反映するために使う。
    void SetMaterialPreview(const std::string& relativePath, const MaterialData& data);
    void ClearMaterialPreview(const std::string& relativePath);
    // マテリアルの読み込み・プレビュー変更のたびに増える世代番号。
    // 統計表示などの再計算判定に使う。
    std::uint64_t GetMaterialGeneration() const { return m_materialGeneration; }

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
            // PBRマテリアル（法線・粗さ・金属感）。テクスチャはリニアで読む。
            std::string normalTexturePath;
            Graphics::Texture embeddedNormalTexture;
            bool hasEmbeddedNormalTexture = false;
            std::string roughnessTexturePath;
            Graphics::Texture embeddedRoughnessTexture;
            bool hasEmbeddedRoughnessTexture = false;
            std::string metallicTexturePath;
            Graphics::Texture embeddedMetallicTexture;
            bool hasEmbeddedMetallicTexture = false;
            std::string ambientOcclusionTexturePath;
            Graphics::Texture embeddedAmbientOcclusionTexture;
            bool hasEmbeddedAmbientOcclusionTexture = false;
            float roughness = 0.5f;
            float metallic = 0.0f;
            float ambientOcclusion = 1.0f; // AOの強さ（0: 無効、1: テクスチャどおり）
            float normalScale = 1.0f;
            // 発光（emissive）。テクスチャはsRGBで読む。強さ0なら発光なし。
            std::string emissiveTexturePath;
            Graphics::Texture embeddedEmissiveTexture;
            bool hasEmbeddedEmissiveTexture = false;
            Core::Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f}; // 発光色（表示用sRGB）
            float emissiveIntensity = 0.0f; // 発光の強さ倍率（0〜16）
        };
        Graphics::VertexBuffer vertexBuffer;
        Graphics::IndexBuffer indexBuffer;
        std::vector<SubMesh> subMeshes;
        // LOD（段1以降）。頂点バッファはLOD0と共有し、インデックス
        // バッファとサブメッシュ範囲だけを段ごとに持つ。
        struct LodLevel {
            Graphics::IndexBuffer indexBuffer;
            std::vector<std::uint32_t> subMeshOffsets;
            std::vector<std::uint32_t> subMeshCounts;
            std::uint32_t triangleCount = 0;
        };
        std::vector<LodLevel> lodLevels;
        std::uint32_t triangleCount = 0; // LOD0の三角形数（統計用）
        // 利用可能なLOD段数（LOD0を含む）。
        int AvailableLodLevels() const {
            return 1 + static_cast<int>(lodLevels.size());
        }
        // モデル空間のバウンディング球（サムネイルのカメラ計算用）。
        Core::Vec3 boundsCenter{};
        float boundsRadius = 0.5f;
        bool boundsValid = false;
        // スキニング用（FBXの骨格とブレンドシェイプ。無い場合は skinned=false）。
        ModelSkeleton skeleton;
        bool skinned = false;
        Graphics::StructuredBuffer morphEntries; // 頂点順に並べたモーフオフセット
        Graphics::StructuredBuffer morphRanges;  // 頂点ごとの (開始, 個数)
        std::uint32_t morphEntryCount = 0;
    };

    // 1エンティティ分のスキニング入力（ボーンパレットとモーフウェイト）。
    struct SkinningData {
        std::vector<Core::Mat4> palettes;
        std::vector<Core::Mat4> normalPalettes;
        std::vector<float> morphWeights;
    };
    // エンティティのAnimatorとアニメーション状態からスキニング入力を作る。
    // メッシュがスキン付きでない場合は false。
    bool PrepareSkinning(const Entity& entity, const Mesh& mesh,
                         const Core::Mat4& entityWorld,
                         const AnimationSystem* animation, SkinningData& out,
                         const Scene* scene = nullptr) const;
    // メッシュ描画の定数バッファ（HLSL側の cbuffer Scene とレイアウト一致）。
    struct SceneConstants {
        Core::Mat4 mvp;
        Core::Mat4 world;
        Core::Mat4 view;
        Core::Mat4 projection;
        Core::Mat4 shadowViewProjection; // ワールド→シャドウマップ変換
        Core::Color tint;
        Core::Color lightDirection; // xyz: 光源への方向、w: 強さ
        Core::Color lightColor;
        // x: 影の強さ、y: 1テクセル分のUV、z: 深度バイアス、w: 法線バイアス（ワールド単位）
        Core::Color shadowParams;
        float uvRepeat;
        // テクスチャのアルファ切り抜き方式。0: なし、1: discard（MSAA無効時）、
        // 2: AlphaToCoverage（MSAA有効時。被覆率はテクスチャアルファのみで決める）
        float alphaCutout;
        float solidColor;       // 1でライティングなしの単色描画（輪郭用）
        float outlineThickness; // >0で選択輪郭用に画面上でずらして描く
        Core::Vec2 viewportSize;
        Core::Vec2 outlineOffset; // 輪郭描画時の画面上オフセット（NDC単位）
        float skinningEnabled;    // 1でボーンスキニング有効
        float morphEnabled;       // 1でブレンドシェイプ有効
        float skinningPadding[2];
        Core::Color cameraPosition{0.0f, 0.0f, 0.0f, 0.0f}; // xyz: カメラのワールド位置
        // x: 粗さ、y: 金属感、z: 法線マップの強さ、w: 法線マップ有効（1で有効）
        Core::Color materialParams{0.5f, 0.0f, 1.0f, 0.0f};
        // x: 半球環境光の強さ、y: リムライトの強さ、z: AOの強さ
        Core::Color ambientParams{1.0f, 0.35f, 1.0f, 0.0f};
        Core::Color morphWeights[128]; // チャンネルごとのウェイト（512チャンネル分）
        // x: HDR出力（1でリニア色のまま浮動小数点ターゲットへ出す）
        Core::Color postParams{0.0f, 0.0f, 0.0f, 0.0f};
        // x: IBL有効（1で環境マップの環境光を使う）、y: IBLの強さ、
        // z: 鏡面用キューブマップの最大ミップ
        Core::Color iblParams{0.0f, 0.0f, 0.0f, 0.0f};
        // 発光（emissive）。rgb: 発光色（リニア変換済み）×強さ、w: 発光テクスチャ有効
        Core::Color emissiveParams{0.0f, 0.0f, 0.0f, 0.0f};       // サブメッシュ側（モデル）
        Core::Color entityEmissiveParams{0.0f, 0.0f, 0.0f, 0.0f}; // エンティティ側
        // 距離フォグ。rgb: フォグ色（リニア）、w: フォグ有効（1で有効）
        Core::Color fogColor{0.0f, 0.0f, 0.0f, 0.0f};
        // x: 開始距離、y: 終了距離、z: 密度、w: 方式（0: 線形、1: 指数）
        Core::Color fogParams{0.0f, 0.0f, 0.0f, 0.0f};
        // Forward+ クラスタ。x: タイルX数、y: タイルY数、z: 深度スライス数、
        // w: 平行投影（1で線形分割、0で対数分割）
        Core::Color clusterParams{0.0f, 0.0f, 0.0f, 0.0f};
        // x: 近平面、y: 遠平面、z: 対数分割の倍率、w: 対数分割の偏り
        Core::Color clusterDepthParams{0.0f, 0.0f, 0.0f, 0.0f};
        // x: 主方向性ライトが影を持つ（1で影係数を掛ける）、
        // y: 追加の方向性ライト数、z: 局所ライト数、w: クラスタ評価有効
        Core::Color directionalParams{0.0f, 0.0f, 0.0f, 0.0f};
        // 深度パス用。x: 深度方式（1で距離÷rangeの線形深度）、y: range
        Core::Color shadowDepthParams{0.0f, 0.0f, 0.0f, 0.0f};
        // 深度パス用。xyz: ポイントライトの位置（線形深度の計算用）
        Core::Color shadowLightPosition{0.0f, 0.0f, 0.0f, 0.0f};
    };
    // スキニング入力をシェーダへ渡す（定数とStructuredBufferのバインド）。
    void BindSkinning(const Mesh& mesh, const SkinningData* skinning,
                      SceneConstants& constants);
    // 現在のフォグ設定をシェーダ定数へ写す。apply が false の場合は
    // 有効フラグを落とす（グリッド・枠などのエディタ表示用）。
    void FillFogConstants(Core::Color& fogColor, Core::Color& fogParams, bool apply) const;

    // ドローコールの分類（統計表示用）。
    enum class DrawCallKind {
        Main,
        Shadow,
        Outline,
    };
    // メッシュ描画に使うマテリアル情報。
    // asset が非nullptr の場合はマテリアルアセットの値で描画する。
    // nullptr の場合はインライン上書き値を使う（-1 はモデル側の値、
    // テクスチャパスが空ならモデル側のテクスチャを使う）。
    // アセット割り当て時も、テクスチャ未設定のスロットはモデル側の
    // テクスチャへフォールバックする。発光はモデル側の発光とは別に
    // 加算される（アセット割り当て時はアセットの発光を使う）。
    struct MeshMaterialParams {
        const MaterialData* asset = nullptr;
        float roughnessOverride = -1.0f;
        float metallicOverride = -1.0f;
        float normalScaleOverride = -1.0f;
        float ambientOcclusionOverride = -1.0f;
        std::string normalTexturePath;
        std::string roughnessTexturePath;
        std::string metallicTexturePath;
        std::string ambientOcclusionTexturePath;
        Core::Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f};
        float emissiveIntensity = 0.0f;
        std::string emissiveTexturePath;
    };
    // DrawMesh の既定マテリアル（モデル側の値で描く従来挙動）。
    static const MeshMaterialParams& DefaultMeshMaterialParams();
    // useSubMeshTextures が true の場合、サブメッシュごとのテクスチャで描く
    // （texture はテクスチャ未設定サブメッシュの代替として使う）。
    // transparentPass が true の場合は半透明サブメッシュだけを描く（false はそれ以外）。
    // receiveShadow が false の場合は影を受けない（グリッド・ワイヤーフレーム用）。
    // material はマテリアル情報（既定値は従来どおりモデル側の値で描く）。
    // drawCallKind はドローコール統計の分類（選択枠・コライダ枠は Outline）。
    void DrawMesh(Mesh& mesh, const Core::Mat4& world, const Core::Mat4& viewProjection,
                  Graphics::Texture& texture, const Core::Color& tint, float uvRepeat,
                  D3D11_PRIMITIVE_TOPOLOGY topology, bool useSubMeshTextures = false,
                  bool transparentPass = false, const SkinningData* skinning = nullptr,
                  bool receiveShadow = true,
                  const MeshMaterialParams& material = DefaultMeshMaterialParams(),
                  DrawCallKind drawCallKind = DrawCallKind::Main, int lodLevel = 0);
    // LOD生成をワーカースレッドへ依頼する（完了まではLOD0で描く）。
    void RequestLodGeneration(const std::string& relativePath,
                              std::vector<ModelVertex> vertices,
                              std::vector<std::uint32_t> indices,
                              std::vector<ModelSubMesh> subMeshes, ModelSkeleton skeleton,
                              std::vector<char> morphReferenced,
                              const ModelImportSettings& settings,
                              std::uint64_t contentHash, std::uint64_t fingerprint);
    // 完了したLOD生成をGPUへ反映する（Renderの先頭で呼ぶ）。
    void ProcessLodResults();
    // LOD生成ワーカーの本体。
    void LodWorkerLoop();
    // メッシュへLODバッファ群を作成する。作成できた段数を返す。
    int UploadLodLevels(Mesh& mesh, const std::vector<LodMeshData>& lods);
    // エンティティのLOD段を決める（投影サイズ＋ヒステリシス）。
    int SelectEntityLod(const Entity& entity, const Mesh& mesh, const Core::Mat4& world,
                        const Core::Mat4& projection);
    // メッシュエンティティ1件分の描画情報（影・本体・半透明・輪郭で共通）。
    // スキニング入力は1回だけ作り、全パスで同じポーズを使う。
    struct RenderItem {
        const Entity* entity = nullptr;
        Mesh* mesh = nullptr;
        Graphics::Texture* texture = nullptr;
        bool useSubMeshTextures = false;
        bool hasTransparentSubMesh = false; // 半透明パスでも描く必要があるか
        Core::Mat4 world;
        Core::Color tint{1.0f, 1.0f, 1.0f, 1.0f};
        float uvRepeat = 1.0f;
        MeshMaterialParams material; // マテリアル情報（アセットまたはインライン）
        SkinningData skinning;
        bool hasSkinning = false;
        int lodLevel = 0; // このフレームで使うLOD段（本体・半透明・輪郭で共通）
    };
    // シャドウマップ（深度テクスチャ）を指定解像度で用意する。失敗時は false。
    bool EnsureShadowMap(std::uint32_t mapSize);
    // スポット影用の深度テクスチャ配列（kMaxSpotShadows 枚）を用意する。
    bool EnsureSpotShadowMaps(std::uint32_t mapSize);
    // ポイント影用のキューブ配列（kMaxPointShadows 個）を用意する。
    bool EnsurePointShadowMaps(std::uint32_t mapSize);
    // 深度パス1回分の条件（描画先・カメラ・深度方式）。
    struct ShadowPassParams {
        ID3D11DepthStencilView* depthView = nullptr;
        std::uint32_t mapSize = 0;
        Core::Mat4 view = Core::Mat4Identity();
        Core::Mat4 projection = Core::Mat4Identity();
        Core::Mat4 viewProjection = Core::Mat4Identity();
        float depthMode = 0.0f; // 1で距離÷rangeの線形深度（ポイント影用）
        Core::Vec3 lightPosition{};
        float range = 1.0f;
    };
    // 全メッシュの深度を指定の深度ビューへ描く（半透明サブメッシュは影を落とさない）。
    void DrawShadowPass(std::vector<RenderItem>& items, const ShadowPassParams& params);
    // 深度パスでメッシュ1件を描く（スキニング＋モーフ適用後の形で影を落とす）。
    void DrawShadowMesh(RenderItem& item, const ShadowPassParams& params);
    // GPUへ渡す局所ライト（HLSL側の LocalLight とレイアウト一致）。
    struct GpuLocalLight {
        Core::Color positionRange;    // xyz: 位置、w: range
        Core::Color colorType;        // rgb: リニア色×強さ、w: 種類（1: ポイント、2: スポット）
        Core::Color directionCosOuter; // xyz: スポットの進行方向、w: 外側半角のcos
        Core::Color spotShadow;       // x: 内側半角のcos、y: 影データ添字（-1: なし）
    };
    // GPUへ渡す追加の方向性ライト（HLSL側の DirectionalLight と一致）。
    struct GpuDirectionalLight {
        Core::Color directionIntensity; // xyz: 光源への方向、w: 強さ
        Core::Color colorShadow;        // rgb: 色（表示用sRGB）、w: 影を持つ（1で有効）
    };
    // GPUへ渡す影ライト（HLSL側の ShadowLight と一致）。
    struct GpuShadowLight {
        Core::Mat4 viewProjection;
        Core::Color params;        // x: 影の強さ、y: 1テクセル分のUV、z: 深度バイアス、w: 法線バイアス
        Core::Color positionRange; // xyz: ライト位置、w: range（ポイント影用）
        Core::Color kindIndex;     // x: 種類（0: スポット、1: ポイント）、y: テクスチャ添字、z: 解像度
    };
    // GPUへ渡すクラスタ範囲（HLSL側の uint2 と一致）。
    struct GpuClusterRange {
        std::uint32_t offset = 0;
        std::uint32_t count = 0;
    };
    // HLSL側の構造体とレイアウトが一致することを保証する。
    static_assert(sizeof(GpuLocalLight) == 64, "GpuLocalLight layout mismatch");
    static_assert(sizeof(GpuDirectionalLight) == 32, "GpuDirectionalLight layout mismatch");
    static_assert(sizeof(GpuShadowLight) == 112, "GpuShadowLight layout mismatch");
    static_assert(sizeof(GpuClusterRange) == 8, "GpuClusterRange layout mismatch");
    // 1フレーム分のライト準備結果（影パスの実行と定数設定に使う）。
    struct PreparedLights {
        std::uint32_t primaryDirectionalId = 0; // 主方向性ライト（0: なし＝既定光）
        bool hasPrimaryDirectional = false;
        bool hasShadowDirectional = false;
        std::uint32_t shadowDirectionalId = 0;
        Core::Vec3 shadowDirectionalToLight{0.4f, 0.8f, -0.3f};
        float shadowDirectionalStrength = 0.0f;
        std::uint32_t shadowDirectionalMapSize = 2048;
        float shadowDirectionalDistance = 40.0f;
        // スポット影パス（影添字順）。
        std::vector<SpotShadowCamera> spotCameras;
        // ポイント影パス（影添字順）。面カメラは実行時に作る。
        struct PointShadowEntry {
            Core::Vec3 position{};
            float range = 10.0f;
            std::uint32_t mapSize = 1024;
        };
        std::vector<PointShadowEntry> pointEntries;
    };
    // シーンのライトを集め、クラスタ割り当てと影選択を行い、GPUバッファへ送る。
    // 主方向性ライトの定数（m_lightDirection 等）もここで設定する。
    void PrepareLights(const Scene& scene, const Core::Mat4& view,
                       const Core::Mat4& projection, std::uint32_t viewportWidth,
                       std::uint32_t viewportHeight);
    // ライト用バッファと影テクスチャをピクセルシェーダへバインドする。
    void BindLightingBuffers(ID3D11DeviceContext* context);
    // 動的構造化バッファの容量が足りなければ作り直す。成功時 true。
    bool EnsureStructuredCapacity(Graphics::StructuredBuffer& buffer, std::uint32_t slot,
                                  std::uint32_t stride, std::uint32_t needed);
    // ステンシル方式で選択輪郭を描く（本体の内側には描かれない）。
    // 全対象のシルエットをステンシルに書き、画面上で少しずらして描くことで
    // シルエットに沿った一定の太さの輪郭を作る。
    void DrawSelectionOutline(const std::vector<RenderItem*>& items,
                              const Core::Mat4& viewProjection, const Core::Color& color);
    // サブメッシュのアルファ描画方式をテクスチャのアルファ統計から決める。
    // 0: 不透明、1: 切り抜き、2: 半透明ブレンド。
    int SubMeshAlphaMode(Mesh::SubMesh& subMesh, Graphics::Texture& fallbackTexture);
    // 切り抜き対象サブメッシュ用の alphaCutout 定数値を返す。
    // 現在の描画先がMSAA（サンプル数2以上）なら方式2（AlphaToCoverage）、
    // 1サンプルなら方式1（discard）。切り抜き対象でなければ0。
    float CutoutConstant(bool cutoutLike) const;
    // スプライトとテキスト（半透明）を奥から順に描く。不透明メッシュの後に呼ぶ。
    void DrawSprites(const Scene& scene, const Core::Mat4& view,
                     const Core::Mat4& viewProjection);
    // パーティクル（ビルボード）を描く。スプライトの後に呼ぶ。
    void DrawParticles(const Scene& scene, const ParticleSystem& particles,
                       const Core::Mat4& view, const Core::Mat4& viewProjection);
    // スカイボックス（空の背景）を最遠深度で描く。不透明メッシュの後、
    // 半透明描画の前に呼ぶ。スカイ無効時は何もしない。
    void DrawSky(const Scene& scene, const Core::Mat4& viewProjection);
    // スカイ設定から環境マップ（放射照度・鏡面反射用キューブマップ）を
    // 用意する。指紋が前回と同じなら作り直さない。生成・アップロードに
    // 失敗した指紋では再試行せず false を返す（従来の半球環境光で描く）。
    bool EnsureEnvironmentMaps(const Scene& scene);
    // 環境キューブマップ用テクスチャとビューを用意する（未作成なら作る）。
    // アップロード前に両マップ分を確保し終えるために分離してある。
    // 失敗時は false。
    bool EnsureCubeTexture(std::uint32_t baseSize, std::uint32_t mipLevels,
                           Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
                           Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view);
    // 準備済みの half データをGPUテクスチャへ送る。確保を伴わないため
    // 失敗経路を持たない（両マップ分の確保が済んだ後に呼ぶこと）。
    void UploadPreparedCubeMap(const CubeHalfUploadData& data,
                               ID3D11Texture2D* texture, std::uint32_t mipLevels);
    // ポストプロセス用のHDRターゲットとブルーム段を指定条件で用意する。
    // 条件が前回と同じなら作り直さない。作成に失敗した条件では再試行せず
    // false を返す（呼び出し側は従来経路で描く）。
    bool EnsurePostProcessTargets(std::uint32_t width, std::uint32_t height, int samples);
    // HDR描画結果へブルームとトーンマッピングを適用し、表示用ターゲットへ
    // 合成する。深度はHDR側の深度バッファを付けたままにし、後続の
    // グリッド・選択輪郭描画で遮蔽が従来どおり効くようにする。
    void ApplyPostProcess(const PostProcessSettings& settings,
                          ID3D11RenderTargetView* outputTarget,
                          const D3D11_VIEWPORT& outputViewport);
    // 画面固定UIを画面空間で描く。シーン描画の後に呼ぶ。
    // screenUi が nullptr の場合はボタンの通常色で描く（編集プレビュー）。
    // selectedIds に含まれるUI要素には選択枠を重ねる。
    void DrawScreenUi(const Scene& scene, const ScreenUiSystem* screenUi,
                      const std::vector<std::uint32_t>& selectedIds);

    struct FontEntry {
        Font font;
        Graphics::Texture atlasTexture;
        bool loadFailed = false;
    };
    // フォントを取得する（空パスはOS標準フォント。キャッシュ付き）。
    FontEntry& GetFont(const std::string& relativePath);

    // DrawIndexed を1回数える（Render() の実行中だけ数える）。
    void CountDrawCall(DrawCallKind kind);

    // 相対パスのテクスチャを取得する（キャッシュ付き）。読み込みは非同期で、
    // 完了するまでは白テクスチャを返す。失敗時も白テクスチャ。
    // usage は圧縮形式と色空間の既定を決める用途（データ系はリニアで読む）。
    Graphics::Texture& GetTexture(const std::string& relativePath,
                                  TextureUsage usage = TextureUsage::Data);
    // モデル用テクスチャを取得する（sRGBとして読む。キャッシュ付き、非同期）。
    Graphics::Texture& GetModelTexture(const std::string& relativePath);
    // インポート設定と用途から処理条件を解決する（設定はパスごとにキャッシュする）。
    TextureProcessOptions OptionsForTexture(const std::string& relativePath,
                                            TextureUsage usage, bool defaultSrgb);
    // テクスチャキャッシュのキー（パス＋解決済み条件の指紋）。
    static std::string ImportedTextureKey(const std::string& relativePath,
                                          const TextureProcessOptions& options);
    // 処理済みテクスチャをGPUへ送ってキャッシュへ入れる。成功時 true。
    bool UploadImportedTexture(const std::string& key, const std::string& relativePath,
                               ProcessedTexture&& processed);
    // スカイボックス用パノラマ画像を取得する。巨大画像の同期デコードで
    // 固まらないよう長辺を制限して縮小読み込みし、パスごとに1枚だけ保持する。
    // 読み込み中・読み込めない場合は nullptr（同じパスでは再試行しない）。
    Graphics::Texture* GetSkyTexture(const std::string& relativePath);
    // 非同期読み込みが完了したテクスチャをGPUへ送り、キャッシュへ入れる。
    // メインスレッドから呼ぶこと（Render の開始時など）。
    void ProcessCompletedTextureLoads();
    // テクスチャを同期インポートしてキャッシュへ入れる（成功時 true）。
    // サムネイル描画のように、その場で実テクスチャが必要な場合に使う。
    bool LoadTextureSync(const std::string& relativePath, TextureUsage usage,
                         bool defaultSrgb);
    // 相対パスのOBJモデルを取得する（キャッシュ付き）。失敗時は立方体。
    Mesh& GetModelMesh(const std::string& relativePath);
    std::wstring ResolveAssetPath(const std::string& relativePath) const;
    // マテリアルアセットを解決する（キャッシュ付き）。編集中プレビューが
    // あればそれを優先する。読み込めない場合は nullptr（呼び出し側は
    // インライン値へフォールバックする）。返したポインタはキャッシュの
    // ノードを指すため、ForgetAsset までは安定する。
    const MaterialData* ResolveMaterialAsset(const std::string& relativePath);
    // マテリアルファイルの変更（サイズ・更新時刻）を検知して読み直す。
    // Render の開始時に呼ぶ（外部エディタでの編集にも追随するため）。
    void RefreshMaterialCache();

    Graphics::GraphicsDevice* m_graphics = nullptr;
    Graphics::VertexShader m_vertexShader;
    Graphics::PixelShader m_pixelShader;
    Graphics::ConstantBuffer m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
    Graphics::Texture m_whiteTexture;
    Graphics::Texture m_flatNormalTexture; // 法線マップ未設定時の平坦な法線（128,128,255）
    Graphics::Texture m_checkerTexture;
    Graphics::Texture m_particleTexture; // 柔らかい円（既定のパーティクル画像）

    // スプライト用（ライティングなし、アルファブレンド）。
    Graphics::VertexShader m_spriteVertexShader;
    Graphics::PixelShader m_spritePixelShader;
    Graphics::ConstantBuffer m_spriteConstantBuffer;
    // スカイボックス用（全画面三角形を最遠深度で描く）。
    Graphics::VertexShader m_skyVertexShader;
    Graphics::PixelShader m_skyPixelShader;
    Graphics::ConstantBuffer m_skyConstantBuffer;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_spriteBlendState;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_additiveBlendState;
    Graphics::VertexBuffer m_particleVertexBuffer;
    Graphics::IndexBuffer m_particleIndexBuffer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_spriteDepthState;
    // 画面固定UI用（深度テストなし。3D形状に隠されず常に最前面に描く）。
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_uiDepthState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_spriteRasterizerState;
    // 既定のラスタライザ（裏面カリング＋MultisampleEnable有効）。
    // Feature Level 10.0 では MultisampleEnable が無効だとMSAA描画先でも
    // 三角形・ラインにアンチエイリアスが掛からないため、既定状態
    // （RSSetState(nullptr)）の代わりにこれを使う。1サンプルの描画先では無害。
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_defaultRasterizerState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_stencilMaskState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_stencilOutlineState;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_noColorBlendState;
    // アルファ切り抜き用: アルファ値をMSAAカバレッジへ変換し、切り抜き境界を滑らかにする。
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_alphaToCoverageBlendState;
    // 選択輪郭のステンシルマスク用: AlphaToCoverage有効＋色書き込みなし。
    // 本体と同じ被覆率でステンシルを書くため、輪郭と本体の被覆が一致する。
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_alphaToCoverageNoColorBlendState;
    Core::Mat4 m_currentView;
    Core::Mat4 m_currentProjection;
    // Render() 内のワールド行列キャッシュ。GetWorldMatrix は親を辿るたびに
    // 線形探索するため、深い階層では描画が二乗〜三乗時間になる。
    // Render() の開始で捨て、対応表とメモ化で全エンティティ分を線形時間にする。
    const Scene* m_worldCacheScene = nullptr;
    std::unordered_map<std::uint32_t, const Entity*> m_worldCacheById;
    std::unordered_map<std::uint32_t, Core::Mat4> m_worldCache;
    // キャッシュ経由のワールド行列（GetWorldMatrix と同じ合成順序）。
    Core::Mat4 WorldMatrixOf(const Scene& scene, const Entity& entity);
    // スキニング用（ボーン行列は float4 行として渡す。最大1024ボーン）。
    Graphics::StructuredBuffer m_bonePaletteBuffer;
    Graphics::StructuredBuffer m_boneNormalPaletteBuffer;
    Graphics::StructuredBuffer m_dummyMorphEntries;
    Graphics::StructuredBuffer m_dummyMorphRanges;

    Mesh m_cubeMesh;
    Mesh m_planeMesh;
    Mesh m_cylinderMesh;
    Mesh m_sphereMesh;
    Mesh m_wireCubeMesh;
    Mesh m_wireSphereMesh;
    Mesh m_wireConeMesh; // スポットライトの範囲表示用（頂点が原点、+Zへ開く）
    Mesh m_gridMesh;
    Mesh m_gridXYMesh;
    Mesh m_spriteQuadMesh;

    // Render() がシーンのライトから設定する現在のライト定数。
    Core::Color m_lightDirection{0.4f, 0.8f, -0.3f, 1.0f};
    Core::Color m_lightColor{1.0f, 1.0f, 1.0f, 1.0f};
    Core::Vec3 m_cameraPosition{}; // Render() がビュー行列から求めるカメラ位置
    float m_ambientStrength = 1.0f;

    // シャドウマップ（深度テクスチャ＋比較サンプラー＋深度専用ピクセルシェーダ）。
    Graphics::PixelShader m_shadowPixelShader;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_shadowTexture;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_shadowDepthView;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_shadowView;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_shadowSampler;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_shadowRasterizerState;
    std::uint32_t m_shadowMapSize = 0;       // 現在確保済みの解像度
    std::uint32_t m_shadowFailedSize = 0;    // 作成に失敗した解像度（再試行とログ連発を防ぐ）
    bool m_shadowEnabled = false;            // 今フレーム影を描いたか
    Core::Mat4 m_shadowViewProjection = Core::Mat4Identity();
    Core::Color m_shadowParams{0.0f, 0.0f, 0.0f, 0.0f};

    // マルチライト（Forward+）用。バッファは Initialize で作り、
    // PrepareLights が毎フレーム書き換える。
    Graphics::StructuredBuffer m_localLightBuffer;
    Graphics::StructuredBuffer m_directionalLightBuffer;
    Graphics::StructuredBuffer m_clusterRangeBuffer;
    Graphics::StructuredBuffer m_clusterIndexBuffer;
    Graphics::StructuredBuffer m_shadowLightBuffer;
    bool m_lightBuffersReady = false; // ライト用バッファが使えるか
    // スポット影（深度テクスチャ配列）。
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_spotShadowTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_spotShadowView;
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> m_spotShadowDepthViews;
    std::uint32_t m_spotShadowMapSize = 0;
    std::uint32_t m_spotShadowFailedSize = 0;
    // ポイント影（深度キューブ配列。面ごとに深度ビューを持つ）。
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_pointShadowTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_pointShadowView;
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> m_pointShadowDepthViews;
    std::uint32_t m_pointShadowMapSize = 0;
    std::uint32_t m_pointShadowFailedSize = 0;
    // PrepareLights が設定する今フレームのライト状態（DrawMesh の定数用）。
    PreparedLights m_preparedLights;
    Core::Color m_clusterParams{0.0f, 0.0f, 0.0f, 0.0f};
    Core::Color m_clusterDepthParams{0.0f, 0.0f, 0.0f, 0.0f};
    Core::Color m_directionalParams{0.0f, 0.0f, 0.0f, 0.0f};
    bool m_clustersReady = false;    // クラスタ評価が使えるか
    bool m_primaryHasShadow = false; // 主方向性ライトが影を持つか
    LightFrameStats m_lightFrameStats;
    std::uint64_t m_lastLightDropSignature = ~std::uint64_t{0}; // ログ連発防止用

    // ドローコール計測（Render() の開始でリセットし、終了で確定する）。
    DrawCallStats m_currentDrawCallStats;
    DrawCallStats m_lastDrawCallStats;
    bool m_countingDrawCalls = false;

    std::wstring m_assetBaseDirectory;
    std::map<std::string, FontEntry> m_fontCache;
    // インポート済みテクスチャのキャッシュ。キーは「パス＋解決済み条件の
    // 指紋」で、同じファイルでも用途（色/法線/データ）ごとに別テクスチャ
    // になりうる（圧縮形式が変わるため）。
    std::map<std::string, Graphics::Texture> m_importedTextures;
    std::set<std::string> m_failedTextureKeys; // インポート失敗済みキー
    // パスごとのインポート設定キャッシュ（metaファイルの再読み込みを避ける）。
    std::map<std::string, TextureImportSettings> m_importSettingsCache;
    TextureFormatSupport m_formatSupport; // Initialize でGPU対応を調べる
    std::map<std::string, Mesh> m_modelCache;
    // LOD生成ワーカー（生成は非同期、完了後にバッファをアップロードする）。
    struct LodJob {
        std::string path;
        std::vector<ModelVertex> vertices;
        std::vector<std::uint32_t> indices;
        std::vector<ModelSubMesh> subMeshes;
        ModelSkeleton skeleton;
        std::vector<char> morphReferenced;
        ModelImportSettings settings;
        std::uint64_t contentHash = 0;
        std::uint64_t fingerprint = 0;
        std::uint64_t generation = 0;
    };
    struct LodResult {
        std::string path;
        std::vector<LodMeshData> lods;
        std::uint64_t generation = 0;
    };
    std::thread m_lodThread;
    std::mutex m_lodMutex;
    std::condition_variable m_lodCondition;
    std::deque<LodJob> m_lodJobs;
    std::deque<LodResult> m_lodResults;
    bool m_lodThreadStop = false;
    bool m_lodThreadStarted = false;
    bool m_lodCacheWriteEnabled = true; // Playerでは無効化する
    std::map<std::string, std::uint64_t> m_lodGenerationByPath;
    // エンティティごとの現在のLOD段（ヒステリシス用）。
    std::unordered_map<std::uint32_t, int> m_lodStateByEntity;
    std::set<std::string> m_failedAssets; // 読み込み失敗済み（再試行とログ連発を防ぐ）
    // マテリアルアセットのキャッシュ。ファイルのサイズと更新時刻で
    // 変更を検知し、外部編集にも追随する。
    struct MaterialEntry {
        MaterialData data;
        bool loaded = false;       // 読み込み成功（data が有効）
        bool loadAttempted = false;
        bool stampValid = false;   // fileSize / writeTime が有効
        std::uint64_t fileSize = 0;
        std::int64_t writeTime = 0;
    };
    std::map<std::string, MaterialEntry> m_materialCache;
    std::map<std::string, MaterialData> m_materialPreviews; // 編集中プレビュー
    std::uint64_t m_materialGeneration = 0;
    // テクスチャの非同期デコード（スカイボックス用パノラマ画像）。
    // 大きな画像の同期デコードがメインスレッドを数秒以上占有して
    // フリーズに見えるのを防ぐ。
    Graphics::AsyncImageDecoder m_textureDecoder;
    // テクスチャのインポート変換（デコード・圧縮・キャッシュ）。
    TextureImporter m_textureImporter;
    // 非同期インポートを依頼したキー一覧（完了反映の走査対象）。
    std::vector<std::string> m_pendingTextureKeys;
    // true の間はテクスチャを同期読み込みする（モデルサムネイル描画用）。
    bool m_syncTextureLoads = false;
    // スカイボックス用パノラマ画像（縮小読み込み済み。パスが変わったら読み直す）。
    Graphics::Texture m_skyTexture;
    std::string m_skyTexturePath;
    bool m_skyTextureReady = false;
    bool m_skyTextureFailed = false;
    // 環境マップ生成用に保持するパノラマ画像のCPU側ピクセル（縮小済み）。
    PanoramaPixels m_skyPanoramaPixels;

    // IBL用（空から生成した環境キューブマップとその指紋）。
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_irradianceTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_irradianceView;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_prefilteredTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_prefilteredView;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_iblSamplerState; // リニア・クランプ
    IblFingerprint m_envFingerprint;        // 生成済み環境マップの指紋
    IblFingerprint m_envFailedFingerprint;  // 生成に失敗した指紋（再試行防止）
    IblRegenerationGate m_envRegenerationGate; // ドラッグ中の再生成先送り
    RetryCooldown m_envRetryCooldown;       // 生成失敗後の再試行間隔
    bool m_envMapsReady = false;            // 環境マップが使えるか
    bool m_envFailed = false;               // 失敗指紋が記録されているか
    bool m_iblActive = false;               // 今フレームIBLの環境光を使うか
    float m_iblIntensity = 1.0f;            // 今フレームのIBLの強さ（丸め済み）

    // 距離フォグ用（Render() がシーン設定から解決する現在値）。
    FogSettings m_fogSettings;          // 丸め済みのフォグ設定
    Core::Vec3 m_fogColorLinear{};      // 解決済みのフォグ色（リニア）
    bool m_fogActive = false;           // 今フレームフォグを掛けるか

    // ポストプロセス用（HDR描画先・解決先・深度と、ブルームの縮小段）。
    // サイズとサンプル数が変わったときだけ作り直す。
    Graphics::VertexShader m_postVertexShader;
    Graphics::PixelShader m_postBrightPixelShader;
    Graphics::PixelShader m_postDownsamplePixelShader;
    Graphics::PixelShader m_postUpsamplePixelShader;
    Graphics::PixelShader m_postCompositePixelShader;
    Graphics::ConstantBuffer m_postConstantBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_postSamplerState; // リニア・クランプ
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_postAdditiveBlendState; // ONE/ONE加算
    bool m_postProcessAvailable = false; // ポスト用シェーダが使えるか
    bool m_hdrOutput = false;            // HDRターゲットへ描画中か（シェーダの出力形式切替）
    struct HdrTarget {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> renderTexture;   // 描画先（MSAA時はMSAAテクスチャ）
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderView;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> resolvedTexture; // MSAA解決先（1サンプル時は空）
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resolvedView;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> depthTexture;    // ステンシル付き深度
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        int samples = 0;
    };
    struct BloomLevel {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderView;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    // HDRターゲットとブルーム段の組。Scene/Game両ビューでサイズが異なる
    // 場合に毎フレーム作り直さないよう、2組まで保持して使い回す。
    struct PostTargetSet {
        HdrTarget hdr;
        std::vector<BloomLevel> bloomLevels;
    };
    PostTargetSet m_postTargetSets[2];
    int m_activePostTargetSet = 0; // 現在の描画で使う組
    // 作成に失敗した条件の記録（同じ条件では再試行とログ連発を防ぐ）。
    // クールダウン経過後は再試行する（一時的な確保失敗で恒久無効化しない）。
    std::uint32_t m_postFailedWidth = 0;
    std::uint32_t m_postFailedHeight = 0;
    int m_postFailedSamples = 0;
    RetryCooldown m_postRetryCooldown;
};

inline const SceneRenderer::MeshMaterialParams& SceneRenderer::DefaultMeshMaterialParams() {
    static const MeshMaterialParams params{};
    return params;
}

} // namespace MuDX::Engine
