#include "TextRenderer.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace MuDX::Graphics {

namespace {

// 5x7フォントの字形データ。各行は5文字で、'#' が描画ピクセル。
using Glyph = std::array<const char*, 7>;

const std::unordered_map<char, Glyph>& GetGlyphs() {
    static const std::unordered_map<char, Glyph> glyphs = {
        {' ', {"     ", "     ", "     ", "     ", "     ", "     ", "     "}},
        {'0', {" ### ", "#  ##", "# # #", "##  #", "#   #", "#   #", " ### "}},
        {'1', {"  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
        {'2', {" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"}},
        {'3', {"#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### "}},
        {'4', {"   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "}},
        {'5', {"#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "}},
        {'6', {"  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### "}},
        {'7', {"#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   "}},
        {'8', {" ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### "}},
        {'9', {" ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  "}},
        {'A', {" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
        {'B', {"#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### "}},
        {'C', {" ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### "}},
        {'D', {"###  ", "#  # ", "#   #", "#   #", "#   #", "#  # ", "###  "}},
        {'E', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"}},
        {'F', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    "}},
        {'G', {" ### ", "#   #", "#    ", "#  ##", "#   #", "#   #", " ####"}},
        {'H', {"#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
        {'I', {" ### ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
        {'J', {"  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  "}},
        {'K', {"#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #"}},
        {'L', {"#    ", "#    ", "#    ", "#    ", "#    ", "#    ", "#####"}},
        {'M', {"#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"}},
        {'N', {"#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #"}},
        {'O', {" ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
        {'P', {"#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "}},
        {'Q', {" ### ", "#   #", "#   #", "#   #", "# # #", "#  # ", " ## #"}},
        {'R', {"#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #"}},
        {'S', {" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "}},
        {'T', {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "}},
        {'U', {"#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
        {'V', {"#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  "}},
        {'W', {"#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # "}},
        {'X', {"#   #", " # # ", "  #  ", "  #  ", "  #  ", " # # ", "#   #"}},
        {'Y', {"#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  "}},
        {'Z', {"#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####"}},
        {':', {"     ", "  #  ", "  #  ", "     ", "  #  ", "  #  ", "     "}},
        {'.', {"     ", "     ", "     ", "     ", "     ", " ##  ", " ##  "}},
        {'-', {"     ", "     ", "     ", " ### ", "     ", "     ", "     "}},
        {'/', {"    #", "    #", "   # ", "  #  ", " #   ", "#    ", "#    "}},
        {'+', {"     ", "  #  ", "  #  ", " ### ", "  #  ", "  #  ", "     "}},
        {'!', {"  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "     ", "  #  "}},
        {'?', {" ### ", "#   #", "    #", "   # ", "  #  ", "     ", "  #  "}},
        {'\'', {"  #  ", "  #  ", " #   ", "     ", "     ", "     ", "     "}},
    };
    return glyphs;
}

constexpr std::uint32_t kGlyphWidth = 5;
constexpr std::uint32_t kGlyphHeight = 7;
constexpr std::uint32_t kCellWidth = 6;
constexpr std::uint32_t kCellHeight = 8;
constexpr std::uint32_t kAtlasColumns = 16;
constexpr std::uint32_t kTexelScale = 4; // 拡大時にぼやけないよう1ピクセルを4x4で描く

// 文字の並び順（アトラス上の位置はこの順序で決まる）。
const std::string& GetCharset() {
    static const std::string charset = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:.-/+!?'";
    return charset;
}

char ToUpperAscii(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

} // namespace

bool TextRenderer::Initialize(GraphicsDevice& graphics) {
    const std::string& charset = GetCharset();
    const std::uint32_t rows =
        (static_cast<std::uint32_t>(charset.size()) + kAtlasColumns - 1) / kAtlasColumns;
    const std::uint32_t atlasWidth = kAtlasColumns * kCellWidth * kTexelScale;
    const std::uint32_t atlasHeight = rows * kCellHeight * kTexelScale;

    std::vector<std::uint8_t> pixels(static_cast<size_t>(atlasWidth) * atlasHeight * 4, 0);
    const auto& glyphs = GetGlyphs();

    for (std::uint32_t index = 0; index < charset.size(); ++index) {
        const auto it = glyphs.find(charset[index]);
        if (it == glyphs.end()) {
            continue;
        }
        const std::uint32_t cellX = (index % kAtlasColumns) * kCellWidth * kTexelScale;
        const std::uint32_t cellY = (index / kAtlasColumns) * kCellHeight * kTexelScale;

        for (std::uint32_t gy = 0; gy < kGlyphHeight; ++gy) {
            for (std::uint32_t gx = 0; gx < kGlyphWidth; ++gx) {
                if (it->second[gy][gx] != '#') {
                    continue;
                }
                for (std::uint32_t ty = 0; ty < kTexelScale; ++ty) {
                    for (std::uint32_t tx = 0; tx < kTexelScale; ++tx) {
                        const std::uint32_t px = cellX + gx * kTexelScale + tx;
                        const std::uint32_t py = cellY + gy * kTexelScale + ty;
                        std::uint8_t* pixel = &pixels[(py * atlasWidth + px) * 4];
                        pixel[0] = pixel[1] = pixel[2] = pixel[3] = 255;
                    }
                }
            }
        }
    }

    return m_atlas.CreateFromPixels(graphics.GetDevice(), pixels.data(), atlasWidth, atlasHeight);
}

void TextRenderer::DrawText(SpriteBatch& batch, const std::string& text, Core::Vec2 position,
                            float scale, const Core::Color& color) {
    const std::string& charset = GetCharset();
    const float atlasWidth = static_cast<float>(m_atlas.GetWidth());
    const float atlasHeight = static_cast<float>(m_atlas.GetHeight());
    const float cellU = static_cast<float>(kCellWidth * kTexelScale) / atlasWidth;
    const float cellV = static_cast<float>(kCellHeight * kTexelScale) / atlasHeight;
    const float glyphU = static_cast<float>(kGlyphWidth * kTexelScale) / atlasWidth;
    const float glyphV = static_cast<float>(kGlyphHeight * kTexelScale) / atlasHeight;

    float cursorX = position.x;
    for (char raw : text) {
        const char c = ToUpperAscii(raw);
        const size_t index = charset.find(c);
        if (index != std::string::npos) {
            const float u0 = static_cast<float>(index % kAtlasColumns) * cellU;
            const float v0 = static_cast<float>(index / kAtlasColumns) * cellV;
            batch.DrawRegion(m_atlas, {cursorX, position.y},
                             {kGlyphWidth * scale, kGlyphHeight * scale},
                             {u0, v0}, {u0 + glyphU, v0 + glyphV}, color);
        }
        cursorX += kCellWidth * scale;
    }
}

float TextRenderer::MeasureText(const std::string& text, float scale) const {
    return static_cast<float>(text.size()) * kCellWidth * scale;
}

} // namespace MuDX::Graphics
