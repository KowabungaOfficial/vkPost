#!/usr/bin/env python3
# Every effect on a picture, in a Vulkan and in an OpenGL program: each one has to do something, do the same in both, and
# do what it is for. The built-in effects, and with RESHADE_SHADERS and RETROARCH_SLANG_SHADERS every shader of the
# collections there.
#
# usage: tests/picture_test.py <build-dir> [name...] [--keep DIR]     (a build with -Dtests=true, an X display; numpy and Pillow)
#   name: only the cases whose name contains one of these; --keep: leaves the pictures in DIR
#   RESHADE_SHADERS=/a:/b   collections of ReShade shaders (.fx), as for tests/run-runtime-tests.sh

import glob
import json
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

import numpy
from PIL import Image

WIDTH, HEIGHT = 480, 270
HERE = os.path.dirname(os.path.abspath(__file__))


def picture():
    """Something of everything that effects look for: a sky in few shades, bricks, letters, thin lines, edges, noise, colors."""
    y, x = numpy.mgrid[0:HEIGHT, 0:WIDTH].astype(float)
    image = numpy.zeros((HEIGHT, WIDTH, 3))
    # a dark sky in steps of two levels, which is what debanding is for
    sky = 40 + 30 * y / HEIGHT
    image[:] = (numpy.floor(sky / 2) * 2)[..., None] * numpy.array([0.8, 0.9, 1.3])
    # a hill with a slanted edge, bricks and a little noise
    noise = numpy.random.default_rng(7).normal(0, 5, (HEIGHT, WIDTH))
    hill = y > 130 + 0.21 * (x - 60)
    bricks = numpy.where(((y // 9) % 2 * 9 + x) % 18 < 2, 60, 130) - numpy.where(y % 9 < 1.5, 60, 0)
    for channel, factor in enumerate((1.0, 0.72, 0.5)):
        image[..., channel] = numpy.where(hill, bricks * factor + noise, image[..., channel])
    # colors, from pale to strong, and grays from black to white
    for index in range(8):
        hue = index / 8 * 2 * numpy.pi
        color = numpy.array([127 + 110 * numpy.cos(hue + shift) for shift in (0, 2.09, 4.19)])
        for row, amount in enumerate((1.0, 0.4)):
            image[200 + row * 14:213 + row * 14, 20 + index * 20:38 + index * 20] = 127 + (color - 127) * amount
        image[228:241, 20 + index * 20:38 + index * 20] = index * 255 / 7
    # thin lines of all directions, a bright disc and letter-like strokes
    for angle in range(0, 180, 15):
        length = numpy.arange(0, 40, 0.25)
        image[(60 + length * numpy.sin(numpy.radians(angle))).astype(int) % HEIGHT,
              (250 + length * numpy.cos(numpy.radians(angle)) * 2).astype(int) % WIDTH] = 220
    image[(x - 400) ** 2 + (y - 50) ** 2 < 26 ** 2] = (250, 240, 200)
    for index in range(14):
        image[20:32, 20 + index * 9:22 + index * 9] = 235
        image[20 + index % 3 * 5:22 + index % 3 * 5, 20 + index * 9:27 + index * 9] = 235
    return numpy.clip(numpy.rint(image), 0, 255).astype(numpy.uint8)


def luma(image):
    return image.astype(float) @ numpy.array([0.2126, 0.7152, 0.0722])


def detail(image):
    """How much neighbors differ."""
    y = luma(image)
    return numpy.abs(numpy.diff(y, axis=1)).mean() + numpy.abs(numpy.diff(y, axis=0)).mean()


def saturation(image):
    return (image.max(axis=2).astype(float) - image.min(axis=2)).mean()


def corner(image):
    return luma(image[:20, -20:]).mean() + luma(image[-20:, -20:]).mean()


def steps(image):
    """The steps of the sky: rows that differ from the one above by more than one level at once."""
    column = image[60:120, 330:350].astype(float).mean(axis=1)
    return numpy.abs(numpy.diff(column, axis=0)).max()


def jagged(image):
    """The edge of the disc: how many of its pixels are neither the disc's nor the sky's color."""
    part = luma(image[20:82, 370:432])
    return ((part > 80) & (part < 215)).sum()


# name, config, what it does to the picture (before, after)
BUILTIN = [
    ("cas", "effects=cas;casSharpness=1", lambda a, b: detail(b) > 1.15 * detail(a)),
    ("cas-strong", "effects=cas;casSharpness=2.5;casAntiHalo=0.5;casLumaOnly=on;casDenoise=0.3", lambda a, b: detail(b) > 1.2 * detail(a)),
    ("rcas", "effects=rcas;rcasSharpness=1", lambda a, b: detail(b) > 1.1 * detail(a)),
    ("rcas-denoise", "effects=rcas;rcasSharpness=1;rcasDenoise=on", lambda a, b: detail(b) > 1.03 * detail(a)),
    ("nis", "effects=nis;nisSharpness=1", lambda a, b: detail(b) > 1.1 * detail(a)),
    ("dls", "effects=dls;dlsSharpness=1;dlsDenoise=0.1", lambda a, b: detail(b) > 1.03 * detail(a)),
    ("fxaa", "effects=fxaa;fxaaQualitySubpix=1", lambda a, b: jagged(b) > jagged(a) + 30 and detail(b) < detail(a)),
    ("smaa", "effects=smaa", lambda a, b: jagged(b) > jagged(a) + 30),
    ("smaa-color", "effects=smaa;smaaEdgeDetection=color", lambda a, b: jagged(b) > jagged(a) + 30),
    ("cmaa2", "effects=cmaa2;cmaa2Quality=ultra", lambda a, b: jagged(b) > jagged(a) + 30),
    ("taa", "effects=taa;taaSharpen=1", None),  # on a still picture only its sharpening shows
    ("deband", "effects=deband;debandThreshold=4;debandRange=24", lambda a, b: steps(a) > 1.5 and steps(b) < 0.75 * steps(a)),
    ("color-saturation", "effects=color;colorSaturation=0", lambda a, b: saturation(b) < 1),
    ("color-vibrance", "effects=color;colorVibrance=1", lambda a, b: saturation(b) > 1.1 * saturation(a)),
    ("color-brightness", "effects=color;colorBrightness=0.2;colorContrast=1.2;colorGamma=1.2", lambda a, b: luma(b).mean() > luma(a).mean() + 15),
    ("color-temperature", "effects=color;colorTemperature=1", lambda a, b: b[..., 0].mean() - b[..., 2].mean() > a[..., 0].mean() - a[..., 2].mean() + 5),
    ("color-tint", "effects=color;colorTint=1", lambda a, b: b[..., 1].mean() < a[..., 1].mean() - 3),
    ("lut", "effects=lut;lutFile=@invert.cube;lutDither=off", lambda a, b: numpy.abs(255 - a.astype(int) - b).max() <= 2),
    ("lut-trilinear", "effects=lut;lutFile=@invert.cube;lutInterpolation=trilinear;lutStrength=0.5", lambda a, b: numpy.abs(127.5 - b).max() <= 2),
    ("grain", "effects=grain;grainIntensity=1;grainColored=on", lambda a, b: detail(b) > 1.2 * detail(a) and abs(luma(b).mean() - luma(a).mean()) < 3),
    ("vignette", "effects=vignette;vignetteStrength=1;vignetteRadius=0.3", lambda a, b: corner(b) < 0.5 * corner(a) and numpy.abs(a[125:145, 230:250].astype(int) - b[125:145, 230:250]).max() <= 2),
    ("colorblind-protanopia", "effects=colorblind;colorblindType=protanopia", None),
    ("colorblind-deuteranopia", "effects=colorblind;colorblindType=deuteranopia;colorblindMode=simulate", None),
    ("colorblind-tritanopia", "effects=colorblind;colorblindType=tritanopia", None),
    ("colorblind-achromatopsia", "effects=colorblind;colorblindType=achromatopsia;colorblindMode=simulate", lambda a, b: saturation(b) < 1),
    ("hdrtonemap", "effects=hdrtonemap;hdrSaturation=2", None),
    ("hud", "effects=color:hud;colorSaturation=0;hudAreas=0,0,50,100", lambda a, b: numpy.array_equal(a[:, :220], b[:, :220]) and saturation(b[:, 260:]) < 1),
    ("oled", "effects=oled;oledDelay=1;oledDimming=0.5", lambda a, b: 0.65 < luma(b).mean() / luma(a).mean() < 0.8),
    ("screenprofile", "effects=none;screenProfile=@invert.cube", lambda a, b: numpy.abs(255 - a.astype(int) - b).max() <= 3),
    ("chain", "effects=deband:cmaa2:cas:color:lut:vignette:grain:hud:colorblind;lutFile=@invert.cube;colorVibrance=0.5", None),
]
# what ReShade shaders may count on (tests/shaders/fx)
FX = "effects=fx;fx=%FX%/"
BUILTIN += [
    ("reshade-only-textures", FX + "OnlyTextures.fx", None),
    ("reshade-only-textures-then", "effects=fx:color;colorSaturation=0;fx=%FX%/OnlyTextures.fx", lambda a, b: saturation(b) < 1),
    ("reshade-part-of-screen", FX + "PartOfScreen.fx", lambda a, b: numpy.array_equal(a[136:], b[136:]) and numpy.array_equal(a[:, 121:359], b[:, 121:359])
     and (b[:134, :119] == (255, 0, 0)).all() and (b[:134, 361:] == (0, 255, 0)).all()),
    ("reshade-keeps-result", FX + "KeepsResult.fx", lambda a, b: numpy.abs(b.astype(int) - 128).max() <= 1),
    ("reshade-keeps-result-2", FX + "KeepsResult.fx;reshadeDefines=PASSES=2", lambda a, b: numpy.abs(b.astype(int) - 128).max() <= 1),
    ("reshade-keeps-result-3", FX + "KeepsResult.fx;reshadeDefines=PASSES=3", lambda a, b: numpy.abs(b.astype(int) - 128).max() <= 1),
    ("reshade-keeps-result-then", "effects=fx:cas;fx=%FX%/KeepsResult.fx", lambda a, b: numpy.abs(b.astype(int) - 128).max() <= 1),
    ("reshade-no-depth", FX + "NoDepth.fx", lambda a, b: (b == (0, 0, 255)).all()),
    ("reshade-only-red", FX + "OnlyRed.fx", lambda a, b: numpy.array_equal(a[..., 1:], b[..., 1:]) and numpy.abs(b[..., 0].astype(int) - 128).max() <= 1),
    ("reshade-many-mips", FX + "ManyMips.fx", lambda a, b: b.max(axis=(0, 1)).tolist() == b.min(axis=(0, 1)).tolist() and numpy.abs(b[0, 0] - a.mean(axis=(0, 1))).max() < 12),
    ("reshade-original", "effects=color:fx;colorSaturation=0;fx=%FX%/Original.fx", None),
]
# chains of any of them in any order (always the same ones), with ReShade shaders between them
CHAINED = ("cas", "rcas", "nis", "dls", "fxaa", "smaa", "cmaa2", "taa", "deband", "color", "lut", "grain", "vignette", "colorblind", "hdrtonemap", "hud", "oled",
           "parts", "red", "textures", "mips")
for number in range(20):
    chain = random.Random(number).sample(CHAINED, 3 + number % 5)
    BUILTIN.append(("chain-%d-%s" % (number, "-".join(chain)), "effects=" + ":".join(chain) + ";lutFile=@invert.cube;colorVibrance=0.5;casSharpness=0.8;"
                    "parts=%FX%/PartOfScreen.fx;red=%FX%/OnlyRed.fx;textures=%FX%/OnlyTextures.fx;mips=%FX%/ManyMips.fx", None))
# (hdrtonemap is for HDR pictures, an SDR one it leaves as it is)
# effects that do something after a while: how many frames, and how long one of them is for the shaders, in milliseconds
TIMED = {"oled": (80, 250)}
UNCHANGED = {"hdrtonemap", "reshade-only-textures", "reshade-original"}


class Runner:
    def __init__(self, build, work, scale=1):
        self.build = os.path.abspath(build)
        self.work = work
        self.picture = os.path.join(work, "picture.ppm")
        os.makedirs(work, exist_ok=True)
        self.original = picture().repeat(scale, axis=0).repeat(scale, axis=1)
        Image.fromarray(self.original).save(self.picture)
        Image.fromarray(self.original).save(os.path.join(work, "original.png"))
        # the layer from the build, for these programs only
        layers = os.path.join(work, "data/vulkan/implicit_layer.d")
        os.makedirs(layers)
        with open(os.path.join(self.build, "config/vkPost.json"), encoding="utf-8") as file:
            manifest = json.load(file)
        manifest["layer"]["library_path"] = os.path.join(self.build, "src/libvkpost.so")
        with open(os.path.join(layers, "vkPost.json"), "w", encoding="utf-8") as file:
            json.dump(manifest, file)
        with open(os.path.join(work, "invert.cube"), "w", encoding="utf-8") as file:
            file.write("LUT_3D_SIZE 2\n" + "".join("%d %d %d\n" % (1 - r, 1 - g, 1 - b) for b in (0, 1) for g in (0, 1) for r in (0, 1)))
        open(os.path.join(work, "empty.conf"), "w", encoding="utf-8").close()

    def run(self, api, name, config, frames=10, frame_ms=16):
        """(the picture with the effects, or None; what vkPost said)"""
        shots = os.path.join(self.work, "shots", api, re.sub(r"[^A-Za-z0-9._-]", "_", name))
        shutil.rmtree(shots, ignore_errors=True)
        os.makedirs(shots)
        environment = dict(os.environ, VKPOST_CONFIG_FILE=os.path.join(self.work, "empty.conf"), VKPOST_LOG_LEVEL="warn",
                           XDG_CONFIG_HOME=self.work, VKPOST_TEST_FRAME_MS=str(frame_ms), XDG_CACHE_HOME=os.path.join(self.work, "cache"),
                           VKPOST_CONFIG=config.replace("@", self.work + "/").replace("%FX%", os.path.join(HERE, "shaders/fx")) + ";osd=off;remoteControl=off;screenshotAtFrame=%d;screenshotDir=%s" % (frames, shots))
        environment.pop("ENABLE_VKPOST", None)
        if api == "vulkan":
            environment.update(ENABLE_VKPOST="1", XDG_DATA_HOME=os.path.join(self.work, "data"), VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation")
            command = [os.path.join(self.build, "tests/vkpost-stress-test"), "image", self.picture, str(frames + 4)]
        else:
            # (with a sanitizer build its runtime has to come first)
            environment.update(LD_PRELOAD=":".join(filter(None, (os.environ.get("SANITIZER_PRELOAD"), os.path.join(self.build, "src/libvkpost-gl.so")))))
            command = [os.path.join(self.build, "tests/vkpost-gl-test-app"), "--frames", str(frames + 4), "--size", "%dx%d" % self.original.shape[1::-1],
                       "--picture", self.picture, "--debug"]
        try:
            result = subprocess.run(command, env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300, check=False)
        except subprocess.TimeoutExpired:
            return None, "it takes more than 5 minutes"
        log = result.stdout.decode(errors="replace")
        said = sorted(set(re.findall(r"vkPost err.*|VUID-[\w-]+|SYNC-HAZARD[\w-]*|GL DEBUG ERROR.*", log)))
        if result.returncode:
            said.append("ended with %d" % result.returncode)
        files = sorted(glob.glob(os.path.join(shots, "*.png")))
        return numpy.asarray(Image.open(files[0]).convert("RGB")) if files else None, "; ".join(said)[:600]


def main():
    arguments = sys.argv[1:]
    keep = None
    if "--keep" in arguments:
        at = arguments.index("--keep")
        keep = arguments[at + 1]
        del arguments[at:at + 2]
    build, wanted = arguments[0], arguments[1:]
    work = keep or tempfile.mkdtemp(prefix="vkpost-pictures-")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    runner = Runner(build, work)
    # RetroArch's shaders draw scanlines and masks, of which nothing is left in a small picture (CRT-Royale's is black then)
    large = Runner(build, os.path.join(work, "large"), 3)
    cases = [(name, config, does, name in UNCHANGED) for name, config, does in BUILTIN]
    excluded = set()
    for file in ("reshade-excluded.txt", "reshade-expected-skips.txt"):
        with open(os.path.join(HERE, file), encoding="utf-8") as lines:
            excluded |= {line.strip() for line in lines if line.strip() and not line.startswith("#")}
    collections = [c for c in os.environ.get("RESHADE_SHADERS", "").split(":") if c]
    paths = ":".join(c + "/**" for c in collections)
    shaders = [(os.path.basename(c.rstrip("/")) + "/" + os.path.basename(f), "effects=shader;shader=%s;reshadeTexturePath=%s;reshadeIncludePath=%s" % (f, paths, paths), None, None)
               for c in collections for f in sorted(glob.glob(os.path.join(c, "**/*.fx"), recursive=True)) if os.path.basename(f) not in excluded]
    slang = os.environ.get("RETROARCH_SLANG_SHADERS", "")
    presets = [("retroarch/" + p, "effects=crt;crt=%s;retroarchShaderPath=%s" % (p, slang), None, None)
               for p in ("crt/crt-royale.slangp", "crt/crt-lottes.slangp", "crt/zfast-crt.slangp", "crt/crt-geom.slangp", "ntsc/ntsc-256px-svideo.slangp")
               if slang and os.path.isfile(os.path.join(slang, p))]
    passed, failed, notes = 0, [], []
    for name, config, does, unchanged in cases + shaders + presets:
        if wanted and not any(w in name for w in wanted):
            continue
        problems = []
        results = {}
        run = large if name.startswith("retroarch/") else runner
        for api in ("vulkan", "opengl"):
            image, said = run.run(api, name, config, *TIMED.get(name, ()))
            if said:
                problems.append("%s: %s" % (api, said))
            if image is None or image.shape != run.original.shape:
                problems.append("%s: no picture" % api)
                continue
            results[api] = image
            changed = numpy.abs(image.astype(int) - run.original).max()
            if unchanged is not None:  # a built-in effect
                if does and not does(run.original, image):
                    problems.append("%s: it doesn't do what it is for (changed by up to %d)" % (api, changed))
                if unchanged != (changed <= 1):
                    problems.append("%s: changed by up to %d" % (api, changed))
            else:
                if changed == 0:
                    # (many do nothing until they are set up, or without a depth buffer)
                    notes.append("%s (%s) leaves the picture as it is" % (name, api))
                if image.max() - image.min() <= 2 and run is large:
                    problems.append("%s: one color: %s" % (api, image[0, 0]))
                elif image.max() - image.min() <= 2:
                    notes.append("%s (%s) is one color: %s" % (name, api, image[0, 0]))
        if len(results) == 2:
            apart = numpy.abs(results["vulkan"].astype(int) - results["opengl"])
            share = (apart.max(axis=2) > 3).mean()
            # a few pixels where the way an effect goes hangs on a tiny difference; other people's shaders make noise from
            # sin() or gather at the middle of a pixel, which hang on the last bits everywhere, and several sharpening effects
            # in a chain make much of a rounding difference before them
            # (this one's waveform fills up over time, as long as the frames took: how far it is differs from run to run)
            if name.endswith("lilium__hdr_and_sdr_analysis.fx"):
                share = share if apart.max() > 64 or share > 0.25 else 0.0
            if share > (0.002 if unchanged is not None and not name.startswith("chain-") else 0.02):
                problems.append("Vulkan and OpenGL differ by up to %d, %.2f on average, in %.1f%% of the pixels" % (apart.max(), apart.mean(), 100 * share))
        if problems:
            failed.append(name)
            print("FAIL  %s: %s" % (name, "; ".join(problems)), flush=True)
        else:
            passed += 1
            print("PASS  " + name, flush=True)
    for note in notes:
        print("NOTE  " + note)
    print("%d passed, %d failed: %s" % (passed, len(failed), " ".join(failed)))
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
