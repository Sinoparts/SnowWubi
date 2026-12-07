#!/usr/bin/env python3
"""生成雪翼五笔的输入法图标 assets/snowwubi.ico（多尺寸，PNG 压缩条目）。

为什么要自己拼 ICO 容器：PIL 存 ICO 是把一张母版缩到各尺寸，16px 那档
必然糊。这里对每个尺寸单独按"该尺寸该有多粗"重新画一遍，再手写 ICO
目录（Vista 之后支持 PNG 条目），小尺寸才认得出来。

图标编进 SnowWubiTSF.dll 作为资源，CTF LanguageProfile 的 IconFile 指向它。

运行：python assets/make_icon.py
"""
from PIL import Image, ImageDraw
import io
import math
import os
import struct

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "snowwubi.ico")
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SS = 8  # 超采样倍数


def rounded_bg(size: int) -> Image.Image:
    w = size * SS
    img = Image.new("RGBA", (w, w), (0, 0, 0, 0))
    r = int(w * 0.22)

    grad = Image.new("RGBA", (w, w))
    gd = ImageDraw.Draw(grad)
    top = (64, 138, 232)
    bottom = (18, 44, 104)
    for y in range(w):
        t = y / max(1, w - 1)
        gd.line([(0, y), (w, y)],
                fill=tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))

    mask = Image.new("L", (w, w), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, w - 1, w - 1], radius=r, fill=255)
    img.paste(grad, (0, 0), mask)
    return img.resize((size, size), Image.LANCZOS)


def draw_flake(size: int) -> Image.Image:
    """按尺寸挑合适的笔画粗细与分叉层数，缩下来才不糊。"""
    w = size * SS
    layer = Image.new("RGBA", (w, w), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)

    if size <= 24:
        # 小尺寸只留六根主枝，任何分叉都会糊成一团
        stroke_ratio, branch_ratio = 0.19, 0.55
        pairs_fn = lambda: []
        arm = 0.34
    elif size <= 48:
        stroke_ratio, branch_ratio = 0.135, 0.55
        pairs_fn = lambda: [(0.66, 0.26)]
        arm = 0.35
    else:
        stroke_ratio, branch_ratio = 0.088, 0.50
        pairs_fn = lambda: [(0.58, 0.24), (0.80, 0.15)]
        arm = 0.365

    cx = cy = w / 2.0
    reach = w * arm
    stroke = max(2, int(round(w * stroke_ratio)))
    white = (255, 255, 255, 255)
    pairs = pairs_fn()

    for i in range(6):
        a = math.radians(60 * i)
        d.line([(cx, cy), (cx + reach * math.cos(a), cy + reach * math.sin(a))],
               fill=white, width=stroke)
        for f, blen in pairs:
            bx, by = cx + reach * f * math.cos(a), cy + reach * f * math.sin(a)
            for s in (-1, 1):
                ba = a + s * math.radians(58)
                d.line([(bx, by),
                        (bx + reach * blen * math.cos(ba), by + reach * blen * math.sin(ba))],
                       fill=white, width=max(2, int(round(stroke * branch_ratio))))

    r = stroke * 0.62
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=white)
    return layer.resize((size, size), Image.LANCZOS)


def build(size: int) -> Image.Image:
    img = rounded_bg(size)
    img.alpha_composite(draw_flake(size))
    return img


def write_ico(path: str, frames: dict) -> None:
    blobs = []
    for s in SIZES:
        buf = io.BytesIO()
        frames[s].save(buf, format="PNG", optimize=True)
        blobs.append(buf.getvalue())

    header = struct.pack("<HHH", 0, 1, len(SIZES))
    offset = 6 + 16 * len(SIZES)
    entries = b""
    for s, blob in zip(SIZES, blobs):
        dim = 0 if s >= 256 else s
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    with open(path, "wb") as f:
        f.write(header + entries + b"".join(blobs))


def main() -> None:
    write_ico(OUT, {s: build(s) for s in SIZES})
    print("wrote", OUT, os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
