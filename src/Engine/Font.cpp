#include "Font.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "../Core/Log.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"

namespace MuDX::Engine {

namespace {

// UTF-8をコードポイント列へ変換する。不正なバイト列は読み飛ばす。
std::vector<std::uint32_t> DecodeUtf8(const std::string& text) {
    std::vector<std::uint32_t> result;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if (byte < 0x80) {
            result.push_back(byte);
            ++i;
            continue;
        }
        int length = 0;
        std::uint32_t codepoint = 0;
        if ((byte & 0xE0) == 0xC0) {
            length = 2;
            codepoint = byte & 0x1F;
        } else if ((byte & 0xF0) == 0xE0) {
            length = 3;
            codepoint = byte & 0x0F;
        } else if ((byte & 0xF8) == 0xF0) {
            length = 4;
            codepoint = byte & 0x07;
        } else {
            ++i;
            continue;
        }
        if (i + static_cast<std::size_t>(length) > text.size()) {
            break;
        }
        bool valid = true;
        for (int j = 1; j < length; ++j) {
            const auto next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            codepoint = (codepoint << 6) | (next & 0x3F);
        }
        if (valid) {
            result.push_back(codepoint);
        }
        i += static_cast<std::size_t>(length);
    }
    return result;
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t pos = text.find('\n', start);
        if (pos == std::string::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    return lines;
}

} // namespace

Font::~Font() {
    delete static_cast<stbtt_fontinfo*>(m_fontInfo);
}

bool Font::LoadFromFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        Core::LogError("Font file not found");
        return false;
    }
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(stream)),
                                   std::istreambuf_iterator<char>());
    return LoadFromMemory(std::move(data));
}

bool Font::LoadDefault() {
    // OS標準フォント（日本語対応を優先）。TTCは先頭フォントを使う。
#if defined(_WIN32)
    const std::filesystem::path candidates[] = {
        L"C:\\Windows\\Fonts\\meiryo.ttc",
        L"C:\\Windows\\Fonts\\YuGothM.ttc",
        L"C:\\Windows\\Fonts\\msgothic.ttc",
        L"C:\\Windows\\Fonts\\arial.ttf",
    };
#else
    const std::filesystem::path candidates[] = {
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
    };
#endif
    for (const std::filesystem::path& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::exists(candidate, error) && LoadFromFile(candidate)) {
            return true;
        }
    }
    Core::LogError("No default font found; text will not render");
    return false;
}

bool Font::LoadFromMemory(std::vector<std::uint8_t> fontData) {
    m_fontData = std::move(fontData);
    auto* info = new stbtt_fontinfo();
    const int offset = stbtt_GetFontOffsetForIndex(m_fontData.data(), 0);
    if (offset < 0 || !stbtt_InitFont(info, m_fontData.data(), offset)) {
        Core::LogError("Font initialization failed");
        delete info;
        return false;
    }
    delete static_cast<stbtt_fontinfo*>(m_fontInfo);
    m_fontInfo = info;

    // size=1 のときにラスタライズ高さ（64px）ぶんになるよう換算する。
    m_scale = stbtt_ScaleForPixelHeight(info, kRasterPixelHeight) / kRasterPixelHeight;
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbtt_GetFontVMetrics(info, &ascent, &descent, &lineGap);
    m_ascent = static_cast<float>(ascent) * m_scale;
    m_lineHeight = static_cast<float>(ascent - descent + lineGap) * m_scale;

    m_atlas.assign(static_cast<std::size_t>(kAtlasSize) * kAtlasSize * 4, 0);
    m_glyphs.clear();
    m_shelfX = 0;
    m_shelfY = 0;
    m_shelfHeight = 0;
    m_atlasDirty = true;
    m_atlasFullLogged = false;
    m_loaded = true;
    return true;
}

Font::Glyph Font::RasterizeGlyph(std::uint32_t codepoint) {
    Glyph glyph;
    if (!m_loaded) {
        return glyph;
    }
    auto* info = static_cast<stbtt_fontinfo*>(m_fontInfo);
    const float scale = stbtt_ScaleForPixelHeight(info, kRasterPixelHeight);

    int glyphIndex = stbtt_FindGlyphIndex(info, static_cast<int>(codepoint));
    if (glyphIndex == 0 && codepoint != '?') {
        // フォントにない文字は '?' で代替する。
        glyphIndex = stbtt_FindGlyphIndex(info, '?');
        if (glyphIndex == 0) {
            int advance = 0;
            stbtt_GetCodepointHMetrics(info, ' ', &advance, nullptr);
            glyph.advance = static_cast<float>(advance) * m_scale;
            return glyph;
        }
    }

    int advance = 0;
    stbtt_GetGlyphHMetrics(info, glyphIndex, &advance, nullptr);
    glyph.advance = static_cast<float>(advance) * m_scale;

    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetGlyphBitmapBox(info, glyphIndex, scale, scale, &x0, &y0, &x1, &y1);
    const int width = x1 - x0;
    const int height = y1 - y0;
    if (width <= 0 || height <= 0) {
        return glyph; // 空白など
    }
    // アトラスより大きいグリフは配置できない。幅の検査がないと棚の行を
    // 越えて書き込み、アトラス末尾を超える場合があるため、ここで止める。
    if (width > kAtlasSize || height > kAtlasSize) {
        if (!m_atlasFullLogged) {
            Core::LogError("Font glyph is larger than the atlas; it will not render");
            m_atlasFullLogged = true;
        }
        return glyph;
    }

    // シェルフ方式でアトラスへ配置する（1pxのパディング付き）。
    constexpr int kPadding = 1;
    if (m_shelfX + width + kPadding > kAtlasSize) {
        m_shelfX = 0;
        m_shelfY += m_shelfHeight + kPadding;
        m_shelfHeight = 0;
    }
    if (m_shelfY + height + kPadding > kAtlasSize) {
        if (!m_atlasFullLogged) {
            Core::LogError("Font atlas is full; some glyphs will not render");
            m_atlasFullLogged = true;
        }
        return glyph;
    }
    const int atlasX = m_shelfX;
    const int atlasY = m_shelfY;
    m_shelfX += width + kPadding;
    m_shelfHeight = std::max(m_shelfHeight, height);

    std::vector<std::uint8_t> bitmap(static_cast<std::size_t>(width) * height, 0);
    stbtt_MakeGlyphBitmap(info, bitmap.data(), width, height, width, scale, scale, glyphIndex);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::uint8_t alpha = bitmap[static_cast<std::size_t>(y) * width + x];
            std::uint8_t* pixel =
                &m_atlas[(static_cast<std::size_t>(atlasY + y) * kAtlasSize + (atlasX + x)) * 4];
            pixel[0] = 255;
            pixel[1] = 255;
            pixel[2] = 255;
            pixel[3] = alpha;
        }
    }
    m_atlasDirty = true;

    const float inv = 1.0f / kRasterPixelHeight;
    glyph.u0 = static_cast<float>(atlasX) / kAtlasSize;
    glyph.v0 = static_cast<float>(atlasY) / kAtlasSize;
    glyph.u1 = static_cast<float>(atlasX + width) / kAtlasSize;
    glyph.v1 = static_cast<float>(atlasY + height) / kAtlasSize;
    // stbttのビットマップ座標は y が下向き（y0 が上端で負になりうる）。
    glyph.x0 = static_cast<float>(x0) * inv;
    glyph.x1 = static_cast<float>(x1) * inv;
    glyph.y1 = -static_cast<float>(y0) * inv; // 上端
    glyph.y0 = -static_cast<float>(y1) * inv; // 下端
    glyph.hasBitmap = true;
    return glyph;
}

const Font::Glyph& Font::GetGlyph(std::uint32_t codepoint) {
    auto it = m_glyphs.find(codepoint);
    if (it == m_glyphs.end()) {
        it = m_glyphs.emplace(codepoint, RasterizeGlyph(codepoint)).first;
    }
    return it->second;
}

float Font::GetKerning(std::uint32_t left, std::uint32_t right) const {
    if (!m_loaded) {
        return 0.0f;
    }
    auto* info = static_cast<stbtt_fontinfo*>(m_fontInfo);
    const int kern = stbtt_GetCodepointKernAdvance(info, static_cast<int>(left),
                                                   static_cast<int>(right));
    return static_cast<float>(kern) * m_scale;
}

float Font::MeasureLineWidth(const std::string& utf8Line) {
    const std::vector<std::uint32_t> codepoints = DecodeUtf8(utf8Line);
    float width = 0.0f;
    std::uint32_t previous = 0;
    for (std::uint32_t codepoint : codepoints) {
        if (codepoint == '\r') {
            continue;
        }
        if (previous != 0) {
            width += GetKerning(previous, codepoint);
        }
        width += GetGlyph(codepoint).advance;
        previous = codepoint;
    }
    return width;
}

std::vector<Font::Quad> Font::LayoutText(const std::string& utf8Text, float size,
                                         Alignment alignment) {
    std::vector<Quad> quads;
    if (!m_loaded || !std::isfinite(size) || size <= 0.0f) {
        return quads;
    }
    const std::vector<std::string> lines = SplitLines(utf8Text);
    for (std::size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const std::vector<std::uint32_t> codepoints = DecodeUtf8(lines[lineIndex]);
        const float lineWidth = MeasureLineWidth(lines[lineIndex]) * size;
        float penX = 0.0f;
        if (alignment == Alignment::Center) {
            penX = -lineWidth * 0.5f;
        } else if (alignment == Alignment::Right) {
            penX = -lineWidth;
        }
        // 1行目の上端が y=0。ベースラインは上端から ascent ぶん下。
        const float baselineY =
            -(m_ascent + static_cast<float>(lineIndex) * m_lineHeight) * size;
        std::uint32_t previous = 0;
        for (std::uint32_t codepoint : codepoints) {
            if (codepoint == '\r') {
                continue;
            }
            if (previous != 0) {
                penX += GetKerning(previous, codepoint) * size;
            }
            const Glyph& glyph = GetGlyph(codepoint);
            if (glyph.hasBitmap) {
                Quad quad;
                quad.x0 = penX + glyph.x0 * size;
                quad.x1 = penX + glyph.x1 * size;
                quad.y0 = baselineY + glyph.y0 * size;
                quad.y1 = baselineY + glyph.y1 * size;
                quad.u0 = glyph.u0;
                quad.v0 = glyph.v0;
                quad.u1 = glyph.u1;
                quad.v1 = glyph.v1;
                quads.push_back(quad);
            }
            penX += glyph.advance * size;
            previous = codepoint;
        }
    }
    return quads;
}

bool Font::RenderTextPixels(const std::string& utf8Text, std::uint32_t width,
                            std::uint32_t height, const Core::Color& background,
                            const Core::Color& foreground,
                            std::vector<std::uint8_t>& outPixels) {
    outPixels.clear();
    if (!m_loaded || width == 0 || height == 0) {
        return false;
    }
    const std::vector<Quad> quads = LayoutText(utf8Text, 1.0f, Alignment::Center);
    if (quads.empty()) {
        return false;
    }

    // 文字列全体の範囲を求め、余白を残して画像へ収まる倍率にする。
    float minX = quads.front().x0;
    float maxX = quads.front().x1;
    float minY = quads.front().y0;
    float maxY = quads.front().y1;
    for (const Quad& quad : quads) {
        minX = std::min(minX, quad.x0);
        maxX = std::max(maxX, quad.x1);
        minY = std::min(minY, quad.y0);
        maxY = std::max(maxY, quad.y1);
    }
    const float textWidth = maxX - minX;
    const float textHeight = maxY - minY;
    if (textWidth <= 0.0f || textHeight <= 0.0f) {
        return false;
    }
    const float padding = std::min(static_cast<float>(width), static_cast<float>(height)) * 0.08f;
    const float scale = std::min((static_cast<float>(width) - padding * 2.0f) / textWidth,
                                 (static_cast<float>(height) - padding * 2.0f) / textHeight);
    const float offsetX = (static_cast<float>(width) - textWidth * scale) * 0.5f;
    const float offsetY = (static_cast<float>(height) - textHeight * scale) * 0.5f;

    // アトラスのアルファを双線形で取り出す（縮小時のギザつきを抑える）。
    const auto sampleAlpha = [this](float u, float v) {
        const float atlasX = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(kAtlasSize - 1);
        const float atlasY = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(kAtlasSize - 1);
        const int x0 = static_cast<int>(atlasX);
        const int y0 = static_cast<int>(atlasY);
        const int x1 = std::min(x0 + 1, kAtlasSize - 1);
        const int y1 = std::min(y0 + 1, kAtlasSize - 1);
        const float fx = atlasX - static_cast<float>(x0);
        const float fy = atlasY - static_cast<float>(y0);
        const auto alphaAt = [this](int x, int y) {
            const std::size_t index =
                (static_cast<std::size_t>(y) * kAtlasSize + static_cast<std::size_t>(x)) * 4 + 3;
            return static_cast<float>(m_atlas[index]) / 255.0f;
        };
        const float top = alphaAt(x0, y0) * (1.0f - fx) + alphaAt(x1, y0) * fx;
        const float bottom = alphaAt(x0, y1) * (1.0f - fx) + alphaAt(x1, y1) * fx;
        return top * (1.0f - fy) + bottom * fy;
    };
    const auto toByte = [](float value) {
        return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };

    outPixels.assign(static_cast<std::size_t>(width) * height * 4, 0);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            // 画像座標（左上原点、y下向き）をテキスト座標（y上向き）へ戻す。
            const float textX = minX + (static_cast<float>(x) + 0.5f - offsetX) / scale;
            const float textY = maxY - (static_cast<float>(y) + 0.5f - offsetY) / scale;
            float alpha = 0.0f;
            for (const Quad& quad : quads) {
                if (textX < quad.x0 || textX > quad.x1 || textY < quad.y0 || textY > quad.y1) {
                    continue;
                }
                const float u = quad.u0 + (textX - quad.x0) / (quad.x1 - quad.x0) *
                                              (quad.u1 - quad.u0);
                // テキストの上端（y1）がアトラスの上端（v0）に対応する。
                const float v = quad.v0 + (quad.y1 - textY) / (quad.y1 - quad.y0) *
                                              (quad.v1 - quad.v0);
                alpha = std::max(alpha, sampleAlpha(u, v));
            }
            std::uint8_t* pixel =
                &outPixels[(static_cast<std::size_t>(y) * width + x) * 4];
            pixel[0] = toByte(foreground.r * alpha + background.r * (1.0f - alpha));
            pixel[1] = toByte(foreground.g * alpha + background.g * (1.0f - alpha));
            pixel[2] = toByte(foreground.b * alpha + background.b * (1.0f - alpha));
            pixel[3] = 255;
        }
    }
    return true;
}

bool Font::ConsumeAtlasDirty() {
    const bool dirty = m_atlasDirty;
    m_atlasDirty = false;
    return dirty;
}

} // namespace MuDX::Engine
