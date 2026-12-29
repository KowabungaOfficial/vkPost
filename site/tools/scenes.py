#!/usr/bin/env python3
"""The pictures of the website's before/after comparisons: drawn here from shapes and noise (no game's pictures), then
shown by tests/stress_test.cpp's image scenario and saved by vkPost's own screenshots with the effect and without.

usage: scenes.py OUTPUT_DIR    writes NAME.ppm for every scene
"""

import math
import random
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont


def font(size):
    # Pillow's own font (Aileron), so that the pictures are the same everywhere
    return ImageFont.load_default(size=size)


def lerp(a, b, t):
    return tuple(int(round(x + (y - x) * t)) for x, y in zip(a, b))


def vertical_gradient(width, height, stops):
    """stops: (position 0..1, (r, g, b)) in order"""
    image = Image.new("RGB", (width, height))
    pixels = image.load()
    for y in range(height):
        t = y / max(1, height - 1)
        for i in range(len(stops) - 1):
            if stops[i][0] <= t <= stops[i + 1][0]:
                u = (t - stops[i][0]) / max(1e-6, stops[i + 1][0] - stops[i][0])
                color = lerp(stops[i][1], stops[i + 1][1], u)
                break
        for x in range(width):
            pixels[x, y] = color
    return image


def ridge(random_source, width, base, roughness, octaves=5):
    """a mountain ridge: heights for every x"""
    heights = [0.0] * (width + 1)
    for octave in range(octaves):
        step = max(4, width // (4 << octave))
        amplitude = roughness / (1.8 ** octave)
        points = [random_source.uniform(-amplitude, amplitude) for _ in range(width // step + 3)]
        for x in range(width + 1):
            i, f = divmod(x / step, 1.0)
            i = int(i)
            smooth = f * f * (3 - 2 * f)
            heights[x] += points[i] * (1 - smooth) + points[i + 1] * smooth
    return [base + h for h in heights]


def landscape(width=960, height=540):
    """a colorful valley at sunset: for color grading (vivid, cinematic)"""
    scale = 2  # drawn larger and made smaller: smooth edges
    w, h = width * scale, height * scale
    rng = random.Random(7)
    image = vertical_gradient(w, h, [(0.0, (38, 64, 128)), (0.38, (122, 140, 196)), (0.55, (248, 186, 132)), (1.0, (248, 186, 132))])
    draw = ImageDraw.Draw(image)
    # the sun and its glow
    sun = (int(w * 0.68), int(h * 0.47))
    for r in range(int(h * 0.30), 0, -4):
        t = r / (h * 0.30)
        glow = lerp((255, 236, 186), (248, 186, 132), t ** 0.6)
        draw.ellipse([sun[0] - r, sun[1] - r, sun[0] + r, sun[1] + r], fill=glow)
    draw.ellipse([sun[0] - 60, sun[1] - 60, sun[0] + 60, sun[1] + 60], fill=(255, 248, 222))
    # mountains, the farther the bluer
    layers = [
        (0.50, 70, (118, 112, 160)),
        (0.58, 60, (92, 84, 140)),
        (0.66, 50, (60, 92, 96)),
        (0.74, 36, (38, 84, 52)),
    ]
    for base, rough, color in layers:
        heights = ridge(rng, w, h * base, rough * scale)
        draw.polygon([(0, h)] + [(x, heights[x]) for x in range(0, w + 1, 4)] + [(w, h)], fill=color)
    # the lake and the sun in it
    lake_top = int(h * 0.80)
    lake = vertical_gradient(w, h - lake_top, [(0.0, (180, 150, 150)), (1.0, (40, 70, 110))])
    image.paste(lake, (0, lake_top))
    for i in range(40):
        y = lake_top + 6 + i * 6
        half = int(70 * (1 - i / 40)) + rng.randint(0, 30)
        draw.line([(sun[0] - half, y), (sun[0] + half, y)], fill=(255, 226, 170), width=3)
    # pine trees on the near shore, and flowers in the grass
    draw.rectangle([0, int(h * 0.78), w, lake_top], fill=(46, 96, 40))
    for i in range(34):
        x = rng.randint(0, w)
        if abs(x - sun[0]) < 160:
            continue
        tall = rng.randint(90, 220)
        y = int(h * 0.79)
        draw.rectangle([x - 5, y - 20, x + 5, y], fill=(70, 44, 30))
        draw.polygon([(x, y - tall), (x - tall // 3, y - 14), (x + tall // 3, y - 14)], fill=(24, 70 + rng.randint(0, 30), 36))
    for i in range(400):
        x, y = rng.randint(0, w), rng.randint(int(h * 0.782), lake_top)
        draw.ellipse([x - 3, y - 3, x + 3, y + 3], fill=rng.choice([(236, 64, 72), (250, 200, 60), (240, 240, 250), (180, 90, 220)]))
    # clouds
    for i in range(9):
        cx, cy = rng.randint(0, w), rng.randint(int(h * 0.06), int(h * 0.30))
        for j in range(7):
            r = rng.randint(30, 70)
            ox, oy = rng.randint(-120, 120), rng.randint(-20, 20)
            draw.ellipse([cx + ox - r * 2, cy + oy - r, cx + ox + r * 2, cy + oy + r], fill=(236, 214, 220))
    return image.resize((width, height), Image.LANCZOS)


def bricks(width=960, height=540, blurred=True):
    """a wall of bricks with a sign, a tiled floor and small text: fine detail, softened like a game's TAA does it"""
    rng = random.Random(3)
    image = Image.new("RGB", (width, height), (120, 116, 110))
    draw = ImageDraw.Draw(image)
    brick_w, brick_h = 48, 18
    wall_bottom = int(height * 0.70)
    for row in range(wall_bottom // brick_h + 1):
        offset = (row % 2) * brick_w // 2
        for col in range(-1, width // brick_w + 2):
            x, y = col * brick_w + offset, row * brick_h
            shade = rng.randint(-22, 22)
            base = (150 + shade, 74 + shade // 2, 54 + shade // 3)
            draw.rectangle([x + 2, y + 2, x + brick_w - 2, y + brick_h - 2], fill=base)
            for _ in range(10):
                px, py = rng.randint(x + 3, x + brick_w - 3), rng.randint(y + 3, y + brick_h - 3)
                spot = rng.randint(-30, 30)
                draw.point((px, py), fill=(base[0] + spot, base[1] + spot // 2, base[2] + spot // 2))
    # the sign
    draw.rectangle([150, 90, 560, 250], fill=(24, 24, 28), outline=(164, 30, 34), width=6)
    draw.text((180, 110), "vkPost", font=font(78), fill=(240, 240, 240))
    draw.text((184, 205), "post-processing for Vulkan and OpenGL", font=font(20), fill=(200, 200, 200))
    # a notice with small print
    draw.rectangle([640, 70, 880, 330], fill=(232, 228, 214))
    draw.text((656, 82), "NOTICE", font=font(26), fill=(30, 30, 30))
    lines = ["Small text and thin lines", "show what sharpening does:", "the edges of letters, the", "mortar between bricks,", "the joints of the tiles", "and the wires above.", "", "1 2 3 4 5 6 7 8 9 0", "a b c d e f g h i j k l m"]
    for i, line in enumerate(lines):
        draw.text((656, 122 + i * 21), line, font=font(15), fill=(40, 40, 40))
    # wires
    for i in range(3):
        y0 = 30 + i * 14
        draw.line([(0, y0), (width, y0 + 40)], fill=(30, 30, 30), width=1)
    # the tiled floor, in perspective
    draw.rectangle([0, wall_bottom, width, height], fill=(176, 170, 160))
    horizon_x = width / 2
    for i in range(-24, 25):
        x_bottom = horizon_x + i * 70
        x_top = horizon_x + i * 70 * 0.45
        draw.line([(x_top, wall_bottom), (x_bottom, height)], fill=(110, 104, 96), width=2)
    y, gap = wall_bottom, 8.0
    while y < height:
        draw.line([(0, y), (width, y)], fill=(110, 104, 96), width=2)
        y += gap
        gap *= 1.22
    if blurred:
        image = image.filter(ImageFilter.GaussianBlur(1.3))
    return image


def city(width=480, height=270):
    """buildings, wires and a grid at night, drawn without smoothing: the jagged edges anti-aliasing smooths"""
    rng = random.Random(11)
    image = vertical_gradient(width, height, [(0.0, (16, 20, 48)), (0.7, (60, 52, 96)), (1.0, (96, 70, 104))])
    draw = ImageDraw.Draw(image)
    draw.ellipse([360, 30, 400, 70], fill=(236, 232, 210))
    # buildings, a little turned like seen from the side
    for i in range(14):
        x = i * 36 - 10 + rng.randint(-6, 6)
        top = rng.randint(70, 170)
        lean = rng.randint(-10, 10)
        color = (34 + rng.randint(0, 20), 34 + rng.randint(0, 20), 56 + rng.randint(0, 24))
        draw.polygon([(x, height), (x + lean, top), (x + 34 + lean, top + rng.randint(-14, 14)), (x + 34, height)], fill=color)
        for wy in range(top + 10, height - 70, 12):
            for wx in range(x + 5, x + 30, 9):
                if rng.random() < 0.45:
                    draw.rectangle([wx + lean * (height - wy) // height, wy, wx + 3 + lean * (height - wy) // height, wy + 5], fill=(250, 214, 120))
    # wires: thin diagonal lines
    for i in range(4):
        draw.line([(0, 40 + i * 9), (width, 90 + i * 15)], fill=(200, 200, 220), width=1)
    # the street grid in perspective
    draw.polygon([(0, height), (0, 214), (width, 214), (width, height)], fill=(36, 30, 44))
    for i in range(-12, 13):
        draw.line([(width / 2 + i * 8, 214), (width / 2 + i * 60, height)], fill=(220, 90, 120), width=1)
    y, gap = 214.0, 4.0
    while y < height:
        draw.line([(0, int(y)), (width, int(y))], fill=(220, 90, 120), width=1)
        y += gap
        gap *= 1.25
    # a turned sign with text
    sign = Image.new("RGBA", (150, 44), (164, 30, 34, 255))
    ImageDraw.Draw(sign).text((10, 6), "OPEN 24/7", font=font(26), fill=(255, 255, 255, 255))
    sign = sign.rotate(14, expand=True, resample=Image.NEAREST)
    image.paste(sign, (60, 100), sign)
    return image


def sky(width=960, height=540):
    """a smooth sunset sky stored with few steps (like 8-bit video or a game's low precision): the bands debanding hides"""
    image = vertical_gradient(width, height, [(0.0, (14, 30, 66)), (0.55, (70, 70, 120)), (0.85, (190, 110, 90)), (1.0, (226, 150, 96))])
    pixels = image.load()
    cx, cy, radius = width * 0.35, height * 0.86, height * 0.55
    for y in range(height):
        for x in range(width):
            d = math.hypot(x - cx, y - cy) / radius
            glow = max(0.0, 1.0 - d) ** 2
            r, g, b = pixels[x, y]
            r, g, b = r + 60 * glow, g + 40 * glow, b + 20 * glow
            step = 6  # a step of 6 levels: the bands of a strongly compressed picture
            pixels[x, y] = tuple(int(min(255, round(c / step) * step)) for c in (r, g, b))
    draw = ImageDraw.Draw(image)
    # a hill in front, so that it reads as a picture
    rng = random.Random(5)
    heights = ridge(rng, width, height * 0.90, 18)
    draw.polygon([(0, height)] + [(x, heights[x]) for x in range(0, width + 1, 2)] + [(width, height)], fill=(18, 16, 30))
    return image


def chart(width=960, height=540):
    """a map, a chart and lights in red, green, orange and brown: colors that look alike with deuteranopia"""
    image = Image.new("RGB", (width, height), (238, 236, 230))
    draw = ImageDraw.Draw(image)
    reds_greens = [(204, 56, 52), (76, 160, 64), (226, 140, 40), (130, 90, 50), (150, 200, 70), (220, 90, 110)]
    # a map of regions
    rng = random.Random(9)
    draw.rectangle([30, 30, 450, 510], fill=(200, 216, 232))
    for i in range(18):
        cx, cy = rng.randint(60, 420), rng.randint(60, 480)
        points = []
        for k in range(9):
            angle = k / 9 * 2 * math.pi
            r = rng.randint(30, 70)
            points.append((cx + r * math.cos(angle), cy + r * math.sin(angle)))
        draw.polygon(points, fill=reds_greens[i % len(reds_greens)], outline=(60, 60, 60))
    draw.text((40, 40), "Region map", font=font(24), fill=(30, 30, 30))
    # a pie chart
    start = 0
    for i, share in enumerate([30, 22, 18, 16, 14]):
        draw.pieslice([500, 50, 760, 310], start, start + share * 3.6, fill=reds_greens[i], outline=(238, 236, 230), width=3)
        start += share * 3.6
    # the legend
    for i, name in enumerate(["Danger", "Safe", "Warning", "Closed", "Open"]):
        y = 60 + i * 44
        draw.rectangle([790, y, 820, y + 30], fill=reds_greens[i])
        draw.text((832, y + 2), name, font=font(22), fill=(30, 30, 30))
    # traffic lights and status lights
    for i, color in enumerate([(204, 40, 40), (236, 170, 30), (60, 170, 70)]):
        draw.ellipse([520 + i * 90, 380, 590 + i * 90, 450], fill=color, outline=(40, 40, 40), width=4)
    for i in range(10):
        draw.ellipse([520 + i * 40, 480, 548 + i * 40, 508], fill=reds_greens[i % 2])
    return image


def pixel_art(width=320, height=180):
    """a little night scene in big pixels (shown three times larger): stone ruins, gems and a robot, for CRT shaders"""
    rng = random.Random(4)
    image = vertical_gradient(width, height, [(0.0, (18, 14, 52)), (0.7, (60, 36, 104)), (1.0, (60, 36, 104))])
    draw = ImageDraw.Draw(image)
    # stars and the moon
    for _ in range(60):
        x, y = rng.randint(0, width - 1), rng.randint(0, 110)
        draw.point((x, y), fill=rng.choice([(255, 255, 255), (180, 200, 255), (255, 230, 170)]))
    draw.rectangle([250, 18, 273, 41], fill=(240, 228, 190))
    draw.rectangle([258, 24, 263, 29], fill=(214, 200, 160))
    draw.rectangle([254, 33, 257, 36], fill=(214, 200, 160))
    # far towers of a ruin, in silhouette
    for x, w, top in [(20, 18, 70), (52, 12, 92), (196, 22, 60), (232, 14, 88), (290, 16, 76)]:
        draw.rectangle([x, top, x + w, 150], fill=(40, 26, 74))
        for wy in range(top + 8, 140, 14):
            draw.rectangle([x + w // 2 - 1, wy, x + w // 2 + 1, wy + 4], fill=(250, 170, 60))
    # the ground: grass on soil, in tiles of 16
    for x in range(0, width, 16):
        draw.rectangle([x, 150, x + 15, height], fill=(86, 52, 40))
        draw.rectangle([x, 150, x + 15, 154], fill=(70, 190, 110))
        for _ in range(4):
            px, py = x + rng.randint(1, 14), rng.randint(158, height - 2)
            draw.rectangle([px, py, px + 1, py + 1], fill=(120, 80, 60))
    # stone columns and a floating stone platform
    for x in (104, 152):
        draw.rectangle([x, 110, x + 11, 149], fill=(150, 150, 170))
        draw.rectangle([x - 2, 106, x + 13, 110], fill=(190, 190, 206))
        for y in range(114, 148, 8):
            draw.line([(x, y), (x + 11, y)], fill=(110, 110, 130))
    for x in range(176, 240, 16):
        draw.rectangle([x, 100, x + 15, 107], fill=(150, 150, 170))
        draw.line([(x, 100), (x + 15, 100)], fill=(210, 210, 226))
        draw.line([(x + 15, 100), (x + 15, 107)], fill=(90, 90, 110))
    # gems: diamonds in magenta and cyan
    for i, x in enumerate(range(184, 236, 14)):
        color = (236, 72, 196) if i % 2 == 0 else (72, 220, 236)
        draw.polygon([(x, 84), (x + 4, 88), (x, 94), (x - 4, 88)], fill=color, outline=(255, 255, 255))
    # a small robot (an original one): body, eye, antenna, feet
    rx, ry = 60, 122
    draw.rectangle([rx, ry, rx + 15, ry + 22], fill=(196, 200, 212))
    draw.rectangle([rx + 3, ry + 4, rx + 12, ry + 9], fill=(20, 24, 40))
    draw.rectangle([rx + 8, ry + 5, rx + 10, ry + 7], fill=(80, 240, 255))
    draw.line([(rx + 7, ry - 6), (rx + 7, ry)], fill=(140, 140, 150))
    draw.rectangle([rx + 6, ry - 8, rx + 8, ry - 6], fill=(236, 60, 60))
    draw.rectangle([rx, ry + 23, rx + 5, ry + 27], fill=(90, 90, 100))
    draw.rectangle([rx + 10, ry + 23, rx + 15, ry + 27], fill=(90, 90, 100))
    # the line of the score and the gems, at the bottom (the page's labels are at the top)
    draw.text((196, 164), "GEMS 12   TIME 245", font=font(10), fill=(255, 255, 255))
    return image.resize((width * 3, height * 3), Image.NEAREST)


SCENES = {
    "landscape": landscape,
    "bricks": bricks,
    "bricks-sharp": lambda: bricks(blurred=False),
    "city": city,
    "sky": sky,
    "chart": chart,
    "pixels": pixel_art,
}


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    out.mkdir(parents=True, exist_ok=True)
    for name, make in SCENES.items():
        image = make().convert("RGB")
        image.save(out / f"{name}.ppm")
        image.save(out / f"{name}.png")
        print(f"{name}: {image.width}x{image.height}")


if __name__ == "__main__":
    main()
