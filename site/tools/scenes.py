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


TAA_BLUR = 0.75  # pixels: about what a game's temporal anti-aliasing softens a picture by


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


def ruins(width=480, height=270, blur=TAA_BLUR):
    """a mossy stone wall with ivy, a carved sign across the middle and a gravel path, softened by blur pixels (like a
    game's own TAA does it): fine detail everywhere, so that both sides of the page's divider have the same kind of it"""
    scale = 3  # drawn larger and made smaller, like a game with good anti-aliasing
    w, h = width * scale, height * scale
    rng = random.Random(21)
    image = Image.new("RGB", (w, h), (58, 56, 52))
    draw = ImageDraw.Draw(image)
    # the wall: stones in uneven rows, lit from the top left, with speckles, cracks and moss
    y = 0
    wall_bottom = int(h * 0.80)
    while y < wall_bottom:
        row = rng.randint(60, 78)
        x = -rng.randint(0, 90)
        while x < w:
            stone = rng.randint(96, 168)
            shade = rng.randint(-20, 22)
            base = (134 + shade, 128 + shade, 116 + shade)
            box = [x + 4, y + 4, x + stone - 4, y + row - 4]
            draw.rounded_rectangle(box, radius=11, fill=base)
            draw.line([(box[0] + 9, box[1] + 2), (box[2] - 9, box[1] + 2)], fill=lerp(base, (255, 250, 235), 0.35), width=4)
            draw.line([(box[0] + 9, box[3] - 2), (box[2] - 9, box[3] - 2)], fill=lerp(base, (20, 20, 24), 0.45), width=4)
            for _ in range(stone * row // 70):
                px, py = rng.randint(box[0] + 5, box[2] - 5), rng.randint(box[1] + 5, box[3] - 5)
                r = rng.choice([1, 2, 2, 3])
                spot = lerp(base, rng.choice([(30, 30, 32), (235, 230, 215)]), rng.uniform(0.15, 0.5))
                draw.ellipse([px - r, py - r, px + r, py + r], fill=spot)
            if rng.random() < 0.45:
                cx, cy = rng.randint(box[0] + 12, box[2] - 12), box[1] + 4
                while cy < box[3] - 6:
                    nx, ny = cx + rng.randint(-9, 9), cy + rng.randint(5, 11)
                    draw.line([(cx, cy), (nx, ny)], fill=(48, 46, 44), width=2)
                    cx, cy = nx, ny
            x += stone
        y += row
    # the path: gravel, smaller toward the wall
    draw.rectangle([0, wall_bottom, w, h], fill=(92, 80, 64))
    for i in range(5200):
        t = i / 5200
        py = wall_bottom + (h - wall_bottom) * t
        px = rng.randint(0, w)
        r = 2 + 5 * t
        tone = rng.randint(-34, 44)
        color = (122 + tone, 110 + tone, 92 + tone)
        draw.ellipse([px - r * 1.4, py - r, px + r * 1.4, py + r], fill=color, outline=lerp(color, (20, 18, 16), 0.5))
    # grass along the wall
    for _ in range(1500):
        px, tall = rng.randint(0, w), rng.randint(14, 46)
        lean = rng.randint(-12, 12)
        green = rng.randint(-24, 34)
        draw.line([(px, wall_bottom + 10), (px + lean, wall_bottom + 10 - tall)], fill=(70 + green, 116 + green, 48 + green // 2), width=2)
    # ivy hanging from the top, all along the wall
    for _ in range(34):
        x, y = rng.randint(0, w), 0
        length = rng.randint(50, 190)
        while y < length:
            nx, ny = x + rng.randint(-7, 7), y + rng.randint(7, 13)
            draw.line([(x, y), (nx, ny)], fill=(52, 66, 34), width=3)
            for side in (-1, 1):
                green = rng.randint(-22, 34)
                lx, ly = nx + side * rng.randint(5, 13), ny + rng.randint(-4, 6)
                leaf = (66 + green, 122 + green, 52 + green // 2)
                draw.polygon([(lx - 8, ly), (lx, ly - 7), (lx + 8, ly), (lx, ly + 9)], fill=leaf)
                draw.line([(lx - 6, ly), (lx + 6, ly)], fill=lerp(leaf, (235, 245, 200), 0.45), width=1)
            x, y = nx, ny
    # the sign: planks with their grain, and carved text over the whole width of it
    left, right, top, bottom = int(w * 0.14), int(w * 0.86), int(h * 0.29), int(h * 0.71)
    draw.rectangle([left + 8, top + 10, right + 8, bottom + 10], fill=(38, 36, 34))
    plank = (bottom - top) // 4
    for i in range(4):
        y0 = top + i * plank
        tone = rng.randint(-8, 8)
        wood = (112 + tone, 78 + tone, 48 + tone)
        draw.rectangle([left, y0, right, y0 + plank - 3], fill=wood)
        for _ in range(26):
            gy, gx = rng.randint(y0 + 3, y0 + plank - 7), rng.randint(left, right - 60)
            line = [(gx + k * 24, gy + rng.randint(-1, 1)) for k in range(rng.randint(3, 14))]
            line = [p for p in line if p[0] <= right] or [(left, gy), (left + 9, gy)]
            draw.line(line, fill=lerp(wood, rng.choice([(40, 24, 12), (190, 150, 104)]), 0.45), width=2)
        for nail in (left + 15, right - 15):
            draw.ellipse([nail - 5, y0 + plank // 2 - 5, nail + 5, y0 + plank // 2 + 5], fill=(46, 44, 46), outline=(160, 156, 150))

    def carved(y, text, size):
        face = font(size)
        x = (left + right) / 2 - draw.textlength(text, font=face) / 2
        draw.text((x + 2, y + 3), text, font=face, fill=(48, 30, 18))
        draw.text((x, y), text, font=face, fill=(240, 228, 200))

    carved(top + 12, "THE OLD NORTH ROAD", 74)
    carved(top + 122, "Millbrook 3 miles   ·   Stonegate 7 miles   ·   Harbour 12 miles", 34)
    carved(top + 182, "Mind the loose stones after rain. Keep to the path,", 32)
    carved(top + 230, "close the gate behind you and leave the ivy be.", 32)
    # two ropes from the sign to the top
    for x in (left + 60, right - 60):
        draw.line([(x, 0), (x, top)], fill=(170, 146, 104), width=6)
        for y in range(0, top, 9):
            draw.line([(x - 3, y + 5), (x + 3, y)], fill=(96, 78, 50), width=2)
    image = image.resize((width, height), Image.LANCZOS)
    return image.filter(ImageFilter.GaussianBlur(blur)) if blur else image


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
            step = 10  # a step of 10 levels: the bands of a strongly compressed picture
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
    "ruins": ruins,
    "ruins-sharp": lambda: ruins(blur=0),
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
