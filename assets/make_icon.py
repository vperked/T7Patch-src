"""Generates assets/t7patch.ico (and a preview PNG) for the T7 Patch executables.

    python assets/make_icon.py

The mark is a stitched "patch" on a dark tile with a glowing amber T7, in the
same palette as the settings window (gui/theme.h). Large sizes carry the full
detail; 16-32 px get a simplified render (no stitching, bolder letters) so they
stay legible in the taskbar and title bar.

Needs Pillow and the Segoe UI Black font that ships with Windows.
"""

import math
import struct
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = Path(__file__).resolve().parent
MASTER = 1024
SIZES = (16, 24, 32, 48, 64, 128, 256)
BMP_UP_TO = 48          # smaller entries are stored as BMP, larger as PNG

# Palette (gui/theme.h).
TILE_TOP = (0x25, 0x29, 0x32)
TILE_BOTTOM = (0x0B, 0x0D, 0x11)
AMBER_HI = (0xFF, 0xC9, 0x5A)
AMBER_LO = (0xE5, 0x8A, 0x10)
AMBER = (0xF0, 0xA8, 0x30)

FONT_CANDIDATES = (r"C:\Windows\Fonts\seguibl.ttf", r"C:\Windows\Fonts\segoeuib.ttf")


def load_font(size):
    for path in FONT_CANDIDATES:
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    sys.exit("No Segoe UI font found; install one of: " + ", ".join(FONT_CANDIDATES))


def vertical_gradient(size, top, bottom):
    column = Image.new("RGB", (1, size))
    for y in range(size):
        t = y / (size - 1)
        column.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)))
    return column.resize((size, size))


def rounded_mask(size, inset, radius):
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        (inset, inset, size - 1 - inset, size - 1 - inset), radius, fill=255)
    return mask


def rounded_rect_points(size, inset, radius, step):
    """Points along a rounded rectangle's outline, `step` pixels apart."""
    lo, hi = inset, size - 1 - inset
    r = radius
    segments = [  # (kind, data) walked clockwise from the top-left corner's end
        ("line", (lo + r, lo), (hi - r, lo)),
        ("arc", (hi - r, lo + r), -90, 0),
        ("line", (hi, lo + r), (hi, hi - r)),
        ("arc", (hi - r, hi - r), 0, 90),
        ("line", (hi - r, hi), (lo + r, hi)),
        ("arc", (lo + r, hi - r), 90, 180),
        ("line", (lo, hi - r), (lo, lo + r)),
        ("arc", (lo + r, lo + r), 180, 270),
    ]
    points = []
    for seg in segments:
        if seg[0] == "line":
            (x0, y0), (x1, y1) = seg[1], seg[2]
            length = math.hypot(x1 - x0, y1 - y0)
            n = max(1, int(length / step))
            points += [(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n) for i in range(n)]
        else:
            (cx, cy), a0, a1 = seg[1], seg[2], seg[3]
            length = math.radians(a1 - a0) * r
            n = max(1, int(length / step))
            points += [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
                        cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n)))
                       for i in range(n)]
    return points


def stitches(size, color):
    """A dashed 'sewn patch' border, as an RGBA layer."""
    layer = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(layer)
    step, dash, gap, width = 4, 44, 30, 15
    points = rounded_rect_points(size, inset=78, radius=168, step=step)
    period = (dash + gap) // step
    on = dash // step
    for i in range(0, len(points) - on, period):
        run = points[i:i + on + 1]
        draw.line(run, fill=color + (215,), width=width, joint="curve")
        for x, y in (run[0], run[-1]):  # round caps
            draw.ellipse((x - width / 2, y - width / 2, x + width / 2, y + width / 2),
                         fill=color + (215,))
    return layer


def render(detail):
    """One 1024px master. `detail` False gives the simplified small-size mark."""
    size = MASTER
    tile = vertical_gradient(size, TILE_TOP, TILE_BOTTOM).convert("RGBA")
    mask = rounded_mask(size, inset=0, radius=232)

    # Soft amber glow behind the letters.
    glow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(glow).ellipse((150, 230, size - 150, size - 150), fill=AMBER + (70,))
    tile.alpha_composite(glow.filter(ImageFilter.GaussianBlur(120)))

    # Top edge highlight, so the tile reads as a raised surface.
    edge = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(edge).rounded_rectangle((0, 0, size - 1, size - 1), 232,
                                           outline=(255, 255, 255, 34), width=6)
    tile.alpha_composite(edge)

    if detail:
        tile.alpha_composite(stitches(size, AMBER))

    # The T7 mark.
    font = load_font(610 if detail else 720)
    text = "T7"
    left, top, right, bottom = font.getbbox(text)
    tx = (size - (right - left)) // 2 - left
    ty = (size - (bottom - top)) // 2 - top + (6 if detail else 0)
    letters = Image.new("L", (size, size), 0)
    ImageDraw.Draw(letters).text((tx, ty), text, font=font, fill=255)

    shadow = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    shadow.putalpha(letters.filter(ImageFilter.GaussianBlur(14)).point(lambda v: v * 150 // 255))
    tile.alpha_composite(ImageChops.offset(shadow, 0, 16))

    halo = Image.new("RGBA", (size, size), AMBER + (0,))
    halo.putalpha(letters.filter(ImageFilter.GaussianBlur(34)).point(lambda v: v * 120 // 255))
    tile.alpha_composite(halo)

    fill = vertical_gradient(size, AMBER_HI, AMBER_LO).convert("RGBA")
    fill.putalpha(letters)
    tile.alpha_composite(fill)

    # Clip everything to the rounded tile.
    tile.putalpha(ImageChops.multiply(tile.getchannel("A"), mask))
    return tile


def bmp_entry(image):
    """A 32-bit ICO image entry (DIB: BGRA bottom-up rows plus an AND mask)."""
    w, h = image.size
    pixels = image.convert("RGBA").tobytes()
    rows = [pixels[y * w * 4:(y + 1) * w * 4] for y in range(h)]
    bgra = b"".join(
        b"".join(bytes((p[i + 2], p[i + 1], p[i], p[i + 3])) for i in range(0, len(p), 4))
        for p in reversed(rows))
    header = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    and_mask = bytes(((w + 31) // 32) * 4 * h)
    return header + bgra + and_mask


def png_entry(image):
    import io
    buffer = io.BytesIO()
    image.save(buffer, "PNG", optimize=True)
    return buffer.getvalue()


def write_ico(path, images):
    entries = [(img.size[0], bmp_entry(img) if img.size[0] <= BMP_UP_TO else png_entry(img))
               for img in images]
    out = bytearray(struct.pack("<HHH", 0, 1, len(entries)))
    offset = 6 + 16 * len(entries)
    for size, data in entries:
        out += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, data in entries:
        out += data
    path.write_bytes(bytes(out))


def main():
    full, simple = render(True), render(False)
    images = [(full if s > 32 else simple).resize((s, s), Image.LANCZOS) for s in SIZES]
    write_ico(HERE / "t7patch.ico", images)
    full.resize((512, 512), Image.LANCZOS).save(HERE / "t7patch-preview.png")
    print("wrote", HERE / "t7patch.ico", f"({len(SIZES)} sizes: {', '.join(map(str, SIZES))})")


if __name__ == "__main__":
    main()
