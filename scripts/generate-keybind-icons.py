"""Generate the two original keycaps used by the keyboard binding picker."""

from pathlib import Path

from PIL import Image, ImageDraw


SIZE = 80
SCALE = 4
INK = (34, 33, 33, 255)


def keycap():
    icon = Image.new("RGBA", (SIZE * SCALE, SIZE * SCALE))
    draw = ImageDraw.Draw(icon)
    draw.rounded_rectangle((9 * SCALE, 13 * SCALE, 71 * SCALE, 72 * SCALE),
                           radius=9 * SCALE, fill=(24, 24, 24, 153))
    draw.rounded_rectangle((10 * SCALE, 10 * SCALE, 70 * SCALE, 67 * SCALE),
                           radius=8 * SCALE, fill=(207, 204, 204, 255),
                           outline=(157, 154, 154, 255), width=SCALE)
    draw.rounded_rectangle((12 * SCALE, 12 * SCALE, 68 * SCALE, 64 * SCALE),
                           radius=6 * SCALE, fill=(218, 214, 214, 255))
    return icon, draw


def tilde_key():
    icon, draw = keycap()
    points = [(24, 42), (28, 36), (32, 34), (36, 35), (43, 40),
              (47, 42), (51, 41), (56, 35)]
    draw.line([(x * SCALE, y * SCALE) for x, y in points],
              fill=INK, width=5 * SCALE, joint="curve")
    for x, y in (points[0], points[-1]):
        draw.ellipse(((x - 2) * SCALE, (y - 2) * SCALE,
                      (x + 2) * SCALE, (y + 2) * SCALE), fill=INK)
    return icon.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


def menu_key():
    icon, draw = keycap()
    draw.rounded_rectangle((23 * SCALE, 24 * SCALE, 55 * SCALE, 48 * SCALE),
                           radius=3 * SCALE, outline=INK, width=3 * SCALE)
    for y in (31, 37, 43):
        draw.line((28 * SCALE, y * SCALE, 48 * SCALE, y * SCALE),
                  fill=INK, width=2 * SCALE)
    pointer = [(43, 38), (59, 50), (52, 51), (56, 57), (52, 59), (48, 52), (43, 56)]
    draw.polygon([(x * SCALE, y * SCALE) for x, y in pointer], fill=INK,
                 outline=(218, 214, 214, 255), width=SCALE)
    return icon.resize((SIZE, SIZE), Image.Resampling.LANCZOS)


if __name__ == "__main__":
    atlas = Image.new("RGBA", (164, SIZE))
    atlas.paste(tilde_key(), (0, 0))
    atlas.paste(menu_key(), (84, 0))
    root = Path(__file__).resolve().parents[1]
    atlas.save(root / "src/resources/textures/cmm_keyboard_icons.webp", lossless=True)
