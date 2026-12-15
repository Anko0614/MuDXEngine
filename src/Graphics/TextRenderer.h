#pragma once

#include <string>

#include "../Core/Math.h"
#include "GraphicsDevice.h"
#include "SpriteBatch.h"
#include "Texture.h"

namespace MuDX::Graphics {

// 5x7ビットマップフォントによる文字描画。
// フォント画像はコードから生成するので外部ファイルは不要。
// 対応文字: 英大文字、数字、空白と一部の記号。小文字は大文字に変換して描く。
class TextRenderer {
public:
    bool Initialize(GraphicsDevice& graphics);

    // scale はフォント1ピクセルあたりの画面ピクセル数。
    void DrawText(SpriteBatch& batch, const std::string& text, Core::Vec2 position,
                  float scale, const Core::Color& color = {1.0f, 1.0f, 1.0f, 1.0f});
    float MeasureText(const std::string& text, float scale) const;

private:
    Texture m_atlas;
};

} // namespace MuDX::Graphics
