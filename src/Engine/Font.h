#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "../Core/Math.h"

namespace MuDX::Engine {

// テキスト描画用のフォント。TrueTypeフォント（.ttf/.ttc/.otf）を読み込み、
// グリフを必要に応じてRGBAアトラスへラスタライズする。
// レイアウトはワールド単位（size = 行の高さの目安）で行い、
// 描画側はアトラスをテクスチャとして四角形を描く。
class Font {
public:
    struct Glyph {
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
        // ベースライン原点の相対座標（size=1 のときの値）。y は上が正。
        float x0 = 0.0f;
        float y0 = 0.0f; // 下端
        float x1 = 0.0f;
        float y1 = 0.0f; // 上端
        float advance = 0.0f;
        bool hasBitmap = false; // 空白など、描くものがないグリフは false
    };

    struct Quad {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
    };

    enum class Alignment {
        Left = 0,
        Center = 1,
        Right = 2,
    };

    Font() = default;
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    bool LoadFromFile(const std::filesystem::path& path);
    // OS標準フォントを探して読み込む（日本語フォントを優先）。フォント未指定時の既定。
    bool LoadDefault();
    bool IsLoaded() const { return m_loaded; }

    // グリフを取得する（未ラスタライズならアトラスへ追加する）。
    const Glyph& GetGlyph(std::uint32_t codepoint);
    float GetKerning(std::uint32_t left, std::uint32_t right) const;
    float GetLineHeight() const { return m_lineHeight; }
    float GetAscent() const { return m_ascent; }

    // テキストをレイアウトし、描画用四角形を返す。
    // 原点は配置基準（左/中央/右）で、1行目の上端が y=0、下方向が負。
    std::vector<Quad> LayoutText(const std::string& utf8Text, float size,
                                 Alignment alignment);
    // 1行分の幅（size=1 のときの値）。
    float MeasureLineWidth(const std::string& utf8Line);

    // サンプル文字列を指定サイズのRGBAピクセルへ描く（フォントのサムネイル用）。
    // 文字列全体が収まるよう拡大縮小して中央に配置する。
    bool RenderTextPixels(const std::string& utf8Text, std::uint32_t width, std::uint32_t height,
                          const Core::Color& background, const Core::Color& foreground,
                          std::vector<std::uint8_t>& outPixels);

    const std::vector<std::uint8_t>& GetAtlasPixels() const { return m_atlas; }
    int GetAtlasSize() const { return kAtlasSize; }
    // アトラスが更新されていたら true を返し、フラグを下ろす（GPU転送用）。
    bool ConsumeAtlasDirty();

    static constexpr int kAtlasSize = 2048;
    static constexpr float kRasterPixelHeight = 64.0f;

private:
    bool LoadFromMemory(std::vector<std::uint8_t> fontData);
    Glyph RasterizeGlyph(std::uint32_t codepoint);

    std::vector<std::uint8_t> m_fontData;
    void* m_fontInfo = nullptr; // stbtt_fontinfo（実装詳細を隠すため void*）
    bool m_loaded = false;
    float m_scale = 0.0f;       // フォント単位 → size=1 換算
    float m_ascent = 0.0f;
    float m_lineHeight = 1.0f;

    std::vector<std::uint8_t> m_atlas; // RGBA（白 + アルファ）
    std::map<std::uint32_t, Glyph> m_glyphs;
    int m_shelfX = 0;
    int m_shelfY = 0;
    int m_shelfHeight = 0;
    bool m_atlasDirty = false;
    bool m_atlasFullLogged = false;
};

} // namespace MuDX::Engine
