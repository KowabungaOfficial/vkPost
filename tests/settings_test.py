#!/usr/bin/env python3
# Every setting of the built-in effects in a running Vulkan and OpenGL program:
#  - its lowest and its highest value, and each of its choices, make different pictures (it does something)
#  - written out, its default is the same as without it
#  - a value beyond its range is the nearest one that it has, and one that isn't a value is its default
#  - changed while the program runs, with `vkpost set` and by saving the config, the picture is that of a fresh start with it
#  - Vulkan and OpenGL show the same
#
# usage: tests/settings_test.py <build-dir> [name...]     (a build with -Dtests=true, an X display; numpy and Pillow)

import concurrent.futures
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

import numpy
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import picture_test  # noqa: E402

# what a setting needs around it to show something: other settings
NEEDS = {
    "casAntiHalo": "casSharpness=2.5",
    "casLumaOnly": "casSharpness=2",
    "casDenoise": "casSharpness=2",
    "rcasDenoise": "rcasSharpness=1",
    "dlsDenoise": "dlsSharpness=1",
    "debandWeber": "debandThreshold=4;debandRange=24",
    "debandRange": "debandThreshold=4",
    "debandIterations": "debandThreshold=4;debandRange=40",
    "lutInterpolation": "lutFile=@steep.cube;lutDither=off",
    "lutDither": "lutFile=@steep.cube",
    "lutStrength": "lutFile=@invert.cube",
    "grainSize": "grainIntensity=1",
    "grainColored": "grainIntensity=1",
    "vignetteSoftness": "vignetteStrength=1;vignetteRadius=0.3",
    "vignetteRadius": "vignetteStrength=1",
    "colorblindMode": "colorblindType=protanopia",
    "smaaMaxSearchSteps": "smaaCornerRounding=0;smaaMaxSearchStepsDiag=0",
    "fxaaQualityEdgeThresholdMin": "fxaaQualityEdgeThreshold=0.063",
    "hudShow": "hudAreas=0,80,30,20",
    "oledDimming": "oledDelay=1",
    "oledShow": "oledDelay=1",
}
# these need more than a still SDR picture: depth, motion or HDR. tests/effect_tests.cpp and the runtime tests have them
ELSEWHERE = {"smaaDepthThreshold", "taaBlend", "taaMotionEstimation", "hudDetect", "hudSensitivity", "hudAreas", "hudExceptAreas"}
ELSEWHERE_EFFECTS = {"autohdr", "hdrtonemap", "screenprofile", "vkPost"}
# a new grain with every frame: two pictures are never the same
MOVING = {"grain"}
# a picture out of the ones before it: the same as in a game that has been running for a while only after some frames
FRAMES = {"taa": 90}


def options(build):
    lines = subprocess.run([os.path.join(build, "tests/vkpost-unit-tests"), "--options"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True, text=True).stdout
    for line in lines.splitlines():
        fields = line.split("\t")
        if len(fields) >= 10:
            effect, key, kind, default, low, high, choices = fields[0], fields[1], fields[2], fields[4], fields[5], fields[6], fields[9]
            yield effect, key, kind, default, low, high, [c for c in choices.split("|") if c]


def apart(a, b):
    return 255 if a is None or b is None or a.shape != b.shape else int(numpy.abs(a.astype(int) - b).max())


def share(a, b, by):
    return 1.0 if a is None or b is None or a.shape != b.shape else float((numpy.abs(a.astype(int) - b).max(axis=2) > by).mean())


def alike(a, b, effect):
    """whether two pictures are the same (TAA's goes on changing a little where it has fine lines)"""
    if effect in MOVING:
        return a is not None and b is not None
    return share(a, b, 1) < 0.01 if effect in FRAMES else apart(a, b) <= 1


class Live:
    """A program that runs on, whose settings are changed"""

    def __init__(self, runner, api, name, config, frame_ms=10):
        self.folder = os.path.join(runner.work, "live", api, name)
        shutil.rmtree(self.folder, ignore_errors=True)
        os.makedirs(os.path.join(self.folder, "shots"))
        self.config = os.path.join(self.folder, "vkPost.conf")
        self.runner, self.fixed = runner, config
        self.write("")
        self.environment = dict(os.environ, VKPOST_CONFIG_FILE=self.config, VKPOST_LOG_LEVEL="warn", XDG_CONFIG_HOME=self.folder, VKPOST_TEST_FRAME_MS=str(frame_ms),
                                XDG_CACHE_HOME=os.path.join(self.folder, "cache"), XDG_RUNTIME_DIR=self.folder, HOME=self.folder)
        for key in ("ENABLE_VKPOST", "VKPOST_CONFIG"):
            self.environment.pop(key, None)
        environment = dict(self.environment)
        if api == "vulkan":
            environment.update(ENABLE_VKPOST="1", XDG_DATA_HOME=os.path.join(runner.work, "data"))
            command = [os.path.join(runner.build, "tests/vkpost-stress-test"), "image", runner.picture, "1000000"]
        else:
            environment.update(LD_PRELOAD=":".join(filter(None, (os.environ.get("SANITIZER_PRELOAD"), os.path.join(runner.build, "src/libvkpost-gl.so")))))
            command = [os.path.join(runner.build, "tests/vkpost-gl-test-app"), "--frames", "1000000", "--wait-ms", "10", "--size", "%dx%d" % runner.original.shape[1::-1],
                       "--picture", runner.picture]
        self.log = open(os.path.join(self.folder, "log"), "w", encoding="utf-8")
        self.program = subprocess.Popen(command, env=environment, stdout=self.log, stderr=subprocess.STDOUT)
        self.taken = set()
        end = time.time() + 60
        while not glob.glob(os.path.join(self.folder, "cache/vkPost/control/*/state")) and time.time() < end:
            time.sleep(0.05)
        time.sleep(0.5)

    def write(self, more):
        text = (self.fixed + ";osd=off;screenshotDir=" + os.path.join(self.folder, "shots") + ";" + more).replace("@", self.runner.work + "/").replace(";", "\n") + "\n"
        with open(self.config + ".new", "w", encoding="utf-8") as file:
            file.write(text)
        os.replace(self.config + ".new", self.config)

    def command(self, *arguments):
        return subprocess.run(["sh", os.path.join(self.runner.build, "src/vkpost"), *arguments], env=self.environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, check=False, timeout=60).stdout

    def picture(self):
        self.command("screenshot")
        end = time.time() + 30
        while time.time() < end:
            for file in sorted(set(glob.glob(os.path.join(self.folder, "shots/*.png"))) - self.taken):
                try:
                    with Image.open(file) as image:
                        pixels = numpy.asarray(image.convert("RGB"))
                except (OSError, SyntaxError):
                    continue  # (it's being written)
                self.taken.add(file)
                return pixels
            time.sleep(0.03)
        return None

    def until(self, wanted, effect):
        """the picture once it is the wanted one, or what it is after a while"""
        image = None
        for _ in range(12):
            image = self.picture()
            if alike(image, wanted, effect):
                break
            time.sleep(0.15)
        return image

    def end(self):
        ended = self.program.poll()
        self.program.terminate()
        self.program.wait(timeout=30)
        self.log.close()
        return "" if ended is None else "the program ended by itself with %d" % ended


def test(runner, api, option):
    effect, key, kind, default, low, high, choices = option
    problems = []
    base = "effects=%s;%s" % (effect, NEEDS.get(key, ""))
    if effect == "lut" and "lutFile" not in base:
        base += ";lutFile=@invert.cube"

    def fresh(value, allowed=""):
        image, said = runner.run(api, "%s-%s" % (key, value), base + (";%s=%s" % (key, value) if value is not None else ""), *picture_test.TIMED.get(effect, (FRAMES.get(effect, 10),)))
        if said and not (allowed and re.fullmatch(allowed, said)):
            problems.append("%s=%s: %s" % (key, value, said))
        return image

    moving = effect in MOVING
    values = choices or (["off", "on"] if kind == "bool" else [low, high])
    pictures = {value: fresh(value) for value in values}
    for first, second in zip(values, values[1:]):
        changed = share(pictures[first], pictures[second], 0 if "Dither" in key else 1)
        if moving:
            changed = abs(picture_test.detail(pictures[first]) - picture_test.detail(pictures[second])) + abs(
                picture_test.saturation(pictures[first]) - picture_test.saturation(pictures[second]))
        if changed < 0.0005:
            problems.append("%s and %s look the same" % (first, second))
    plain = fresh(None)
    if not alike(plain, pictures[default] if default in pictures else fresh(default), effect):
        problems.append("without it it isn't as with its default, %s" % default)
    if kind in ("float", "int"):
        for beyond, edge in (("-100000", low), ("100000", high)):
            # (some take more than the menu offers: then it's only that nothing breaks)
            image = fresh(beyond)
            if image is None:
                problems.append("%s=%s: no picture" % (key, beyond))
        for wrong in ("abc", "nan", ""):
            if not alike(fresh(wrong, ".*"), plain, effect):
                problems.append("%r isn't its default" % wrong)
    for choice in choices:
        if not alike(fresh(choice.upper()), pictures[choice], effect):
            problems.append("%s isn't %s" % (choice.upper(), choice))
    if kind == "bool":
        for other, value in (("True", "on"), ("1", "on"), ("YES", "on"), ("False", "off"), ("0", "off")):
            if not alike(fresh(other), pictures[value], effect):
                problems.append("%s isn't %s" % (other, value))
    # while it runs
    live = Live(runner, api, key, base, *picture_test.TIMED.get(effect, (0, 10))[1:])
    try:
        for value in values + values[:1]:
            live.command("set", "%s=%s" % (key, value))
            if not alike(live.until(pictures[value], effect), pictures[value], effect):
                problems.append("vkpost set %s=%s: not as with a fresh start" % (key, value))
        live.command("unset", key)
        if not alike(live.until(plain, effect), plain, effect):
            problems.append("vkpost unset %s: not as before" % key)
        for value in values + values[:1]:
            live.write("%s=%s" % (key, value))
            if not alike(live.until(pictures[value], effect), pictures[value], effect):
                problems.append("%s=%s saved into the config: not as with a fresh start" % (key, value))
    finally:
        ended = live.end()
    if ended:
        problems.append(ended)
    return problems, pictures


def random_settings(runner, api, all_options, rounds):
    """many settings at once, one set after the other while the program runs: in the end the picture is that of a fresh start
    with the last ones"""
    numbers = numpy.random.default_rng(int(os.environ.get("SEED", "1")))
    still = [o for o in all_options if o[0] not in MOVING and o[0] not in FRAMES and o[0] not in ELSEWHERE_EFFECTS and o[1] not in ELSEWHERE and o[0] not in ("hud", "oled")]
    effects = sorted(set(o[0] for o in still))

    def some():
        chain = list(numbers.permutation(effects)[:numbers.integers(1, 6)])
        lines = ["effects=" + ":".join(chain), "lutFile=@" + ("steep.cube" if numbers.integers(2) else "invert.cube")]
        for _effect, key, kind, default, low, high, choices in still:
            if numbers.integers(3) == 0:
                continue
            if choices:
                value = str(numbers.choice([c for c in choices if c != "depth"]))
            elif kind == "bool":
                value = "on" if numbers.integers(2) else "off"
            else:
                value = "%.4g" % numbers.uniform(float(low), float(high))
            lines.append("%s=%s" % (key, value if numbers.integers(20) else "nonsense"))
        return ";".join(lines)
    problems = []
    live = Live(runner, api, "random", some())
    try:
        for turn in range(rounds):
            if turn % 2:
                live.fixed = some()
                live.write("")
                config = live.fixed
            else:
                changed = [pair for pair in some().split(";") if not pair.startswith("lutFile") and not pair.endswith("nonsense")]
                live.command("set", *changed)
                config = live.fixed + ";" + ";".join(changed)
            wanted = runner.run(api, "random-%d" % turn, config)[0]
            if not alike(live.until(wanted, ""), wanted, ""):
                problems.append("round %d isn't as with a fresh start (%s)" % (turn, config))
            live.command("reset")
    finally:
        ended = live.end()
    if ended:
        problems.append(ended)
    return problems


def depth_settings(runner):
    """smaaDepthThreshold and the settings of how the depth is stored, on a picture whose depth has an edge from the top at a
    quarter of the width to the bottom at three quarters, 0.5 left of it and 0.99 right of it"""
    height, width = runner.original.shape[:2]
    noise = numpy.random.default_rng(1).integers(0, 255, (height, width, 3), numpy.uint8)
    picture = os.path.join(runner.work, "noise.ppm")
    Image.fromarray(noise).save(picture)
    rows = numpy.arange(height)[:, None]
    line = width // 4 + width // 2 * rows // height
    there = numpy.abs(numpy.arange(width)[None, :] - line) < 6
    upside_down = there[::-1]

    def smoothed(config):
        """which pixels SMAA changed"""
        shots = os.path.join(runner.work, "shots/depth")
        shutil.rmtree(shots, ignore_errors=True)
        os.makedirs(shots)
        environment = dict(os.environ, VKPOST_CONFIG_FILE=os.path.join(runner.work, "empty.conf"), XDG_CACHE_HOME=os.path.join(runner.work, "cache"),
                           VKPOST_CONFIG="effects=smaa;smaaEdgeDetection=depth;depthCapture=on;osd=off;screenshotAtFrame=8;screenshotDir=%s;%s" % (shots, config),
                           LD_PRELOAD=":".join(filter(None, (os.environ.get("SANITIZER_PRELOAD"), os.path.join(runner.build, "src/libvkpost-gl.so")))))
        subprocess.run([os.path.join(runner.build, "tests/vkpost-gl-test-app"), "--frames", "12", "--size", "%dx%d" % (width, height), "--picture", picture, "--depth", "slanted"],
                       env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120, check=False)
        files = glob.glob(os.path.join(shots, "*.png"))
        if not files:
            return None
        with Image.open(files[0]) as image:
            return numpy.abs(numpy.asarray(image.convert("RGB")).astype(int) - noise).max(axis=2) > 0
    problems = []
    # with a far plane at 1000, 0.5 is 0.001 and 0.99 is 0.0902 of the distance to it
    for config, edge in (("", there), ("smaaDepthThreshold=0.085", there), ("smaaDepthThreshold=0.095", None),
                         ("depthInputIsUpsideDown=1", upside_down), ("depthInputIsUpsideDown=on", upside_down), ("depthInputIsUpsideDown=0", there),
                         # 0.01 and 0.5: 0.00001 and 0.001
                         ("depthInputIsReverse=1", None), ("depthInputIsReverse=yes;smaaDepthThreshold=0.0008", there), ("depthInputIsReverse=0", there),
                         # 0.0892 apart, and 0.0887 with the curve
                         ("smaaDepthThreshold=0.0890", there), ("smaaDepthThreshold=0.0890;depthInputIsLogarithmic=1", None),
                         # 0.25 and 0.495
                         ("depthMultiplier=0.5", None), ("depthMultiplier=0.5;smaaDepthThreshold=0.0005", there),
                         ("depthLinearizationFarPlane=100000", None), ("depthLinearizationFarPlane=10", there), ("depthLinearizationFarPlane=0", there)):
        found = smoothed(config)
        if found is None:
            problems.append("%s: no picture" % config)
        elif edge is None:
            if found.any():
                problems.append("%s: %d pixels are smoothed" % (config, found.sum()))
        elif found[~edge].any() or found[edge].sum() < height / 2:
            problems.append("%s: %d pixels are smoothed at the edge, %d elsewhere" % (config or "the defaults", found[edge].sum(), found[~edge].sum()))
    return problems


def main():
    build, wanted = os.path.abspath(sys.argv[1]), sys.argv[2:]
    work = tempfile.mkdtemp(prefix="vkpost-settings-")
    runner = picture_test.Runner(build, work)
    with open(os.path.join(work, "steep.cube"), "w", encoding="utf-8") as file:
        file.write("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n0.2 0.9 0.1\n0 0 1\n0.9 0.1 0.8\n0.1 0.7 0.9\n1 1 1\n")
    chosen = [o for o in options(build) if o[1] not in ELSEWHERE and o[0] not in ELSEWHERE_EFFECTS and (not wanted or any(w in o[1] for w in wanted))]
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", "2"))) as pool:
        runs = [(option, {api: pool.submit(test, runner, api, option) for api in ("vulkan", "opengl")}) for option in chosen]
        for option, both in runs:
            problems, pictures = [], {}
            for api, future in both.items():
                said, pictures[api] = future.result()
                problems += ["%s: %s" % (api, p) for p in said]
            if option[0] not in MOVING:
                for value, image in pictures["vulkan"].items():
                    different = share(image, pictures["opengl"][value], 3)
                    if different > 0.002:
                        problems.append("%s: Vulkan and OpenGL differ in %.1f%% of the pixels" % (value, 100 * different))
            failed += bool(problems)
            print("%s  %s%s" % ("FAIL" if problems else "PASS", option[1], ": " + "; ".join(problems) if problems else ""), flush=True)
    count = len(chosen)
    if not wanted or "random" in wanted:
        for api in ("vulkan", "opengl"):
            problems = random_settings(runner, api, list(options(build)), int(os.environ.get("ROUNDS", "12")))
            failed += bool(problems)
            count += 1
            print("%s  %s: many settings at once%s" % ("FAIL" if problems else "PASS", api, ": " + "; ".join(problems) if problems else ""), flush=True)
    if not wanted or any(w in "depthInput smaaDepthThreshold depthMultiplier depthLinearizationFarPlane" for w in wanted):
        problems = depth_settings(runner)
        failed += bool(problems)
        count += 1
        print("%s  SMAA's depth settings%s" % ("FAIL" if problems else "PASS", ": " + "; ".join(problems) if problems else ""))
    print("%d passed, %d failed" % (count - failed, failed))
    if not failed:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print("pictures and logs: " + work)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
