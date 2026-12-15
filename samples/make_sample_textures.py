# サンプルテクスチャ（PNG）を生成するスクリプト。
# 使い方: python make_sample_textures.py
# 生成された checker_red.png / gradient.png / sprite_circle.png を
# エディタの Project パネルから取り込めます（sprite_circle.png はスプライト用、透過あり）。

import struct
import zlib


def write_png(path, width, height, pixel_fn):
    raw = b""
    for y in range(height):
        raw += b"\x00"
        for x in range(width):
            raw += bytes(pixel_fn(x, y))

    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


write_png(
    "checker_red.png",
    128,
    128,
    lambda x, y: (220, 60, 60, 255) if ((x // 32) + (y // 32)) % 2 == 0 else (240, 240, 240, 255),
)
write_png("gradient.png", 128, 128, lambda x, y: (x * 2, y * 2, 255 - x, 255))


def circle_pixel(x, y):
    # 中心からの距離で円を描き、外側は透明にする（スプライトの透過確認用）。
    dx = x - 63.5
    dy = y - 63.5
    distance = (dx * dx + dy * dy) ** 0.5
    if distance <= 56:
        return (255, 190, 60, 255)
    if distance <= 62:
        return (240, 140, 40, 255)
    return (0, 0, 0, 0)


write_png("sprite_circle.png", 128, 128, circle_pixel)
print("checker_red.png / gradient.png / sprite_circle.png を生成しました")
