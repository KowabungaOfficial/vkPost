#!/usr/bin/env python3
# The frames that vkPost shows between an OpenGL game's (frameGeneration, bfi, crtBeam): a program moves a picture by 8 pixels
# with every frame, and every picture that gets to the screen is looked at: a generated one has to be half way between two of
# the game's, a black one black, and the CRT beam's together as bright as the game's. With GLX and EGL, core and compatibility
# profiles and OpenGL ES, with upscaling, and changed while the program runs.
#
# usage: tests/gl_frames_test.py <build-dir> [name...]
# needs: a build with -Dtests=true, Xvfb (a screen of its own, without shared memory: Mesa's software renderer gives each picture
# to libX11 or libxcb then, where tests/gl/overlay.c sees it), numpy and Pillow

import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

import numpy
from PIL import Image, ImageFilter

WIDTH, HEIGHT, STEP = 320, 240, 8


class Runner:
    def __init__(self, build, work):
        self.build, self.work = build, work
        numbers = numpy.random.default_rng(3).integers(0, 2, (15, 80, 3)) * 200 + 30
        wide = Image.fromarray(numbers.astype(numpy.uint8).repeat(16, 0).repeat(16, 1)).filter(ImageFilter.GaussianBlur(1.5))
        self.picture = os.path.join(work, "wide.ppm")
        wide.save(self.picture)
        self.wide = numpy.asarray(wide).astype(float)

    def run(self, name, config, frames=12, extra=(), environment=None, moving=STEP):
        folder = os.path.join(self.work, name)
        os.makedirs(folder)
        preload = [os.environ.get("SANITIZER_PRELOAD"), os.path.join(self.build, "src/libvkpost-gl.so"), os.path.join(self.build, "tests/libvkpost-gl-overlay.so")]
        environment = dict(os.environ, LD_PRELOAD=":".join(filter(None, preload)), OVERLAY_SAVE=folder, OVERLAY_CALLS="next", VKPOST_CONFIG_FILE="/dev/null",
                           XDG_CACHE_HOME=os.path.join(self.work, "cache"), VKPOST_LOG_LEVEL="info", VKPOST_CRASH_GUARD="0", VKPOST_CONFIG="osd=off;" + config, **(environment or {}))
        command = [os.path.join(self.build, "tests/vkpost-gl-test-app"), "--frames", str(frames), "--size", "%dx%d" % (WIDTH, HEIGHT), "--picture", self.picture,
                   "--moving", str(moving), "--debug", *extra]
        # (stopped after a while: what goes wrong mustn't fill the disk)
        result = subprocess.run(["timeout", "-k", "5", "60", *command], env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        log = result.stdout.decode(errors="replace")
        pictures = []
        for file in sorted(glob.glob(os.path.join(folder, "*.ppm"))):
            with Image.open(file) as image:
                picture = numpy.asarray(image).astype(float)
            # (Mesa's have more rows, full blocks) With upscaling the window fills the screen, twice as large as the game's picture
            if "upscale=" in config and picture.shape[1] == 2 * WIDTH:
                picture = picture[:2 * HEIGHT].reshape(HEIGHT, 2, WIDTH, 2, 3).mean((1, 3))
            pictures.append(picture[:HEIGHT])
        problems = re.findall(r"vkPost err.*|GL DEBUG ERROR.*|state changed.*|gl errors: [1-9].*|AddressSanitizer.*|runtime error.*", log)[:3]
        if result.returncode:
            problems.append("ended with %d" % result.returncode)
        if pictures and any(p.shape != (HEIGHT, WIDTH, 3) for p in pictures):
            problems.append("pictures of another size")
            pictures = []
        shutil.rmtree(folder)
        return pictures, problems, log

    def position(self, picture):
        """how far the picture has moved, and how well that fits; None: it's black"""
        if picture.max() < 8:
            return None, 0.0
        part = picture[20:220, 40:280]
        fits = [(numpy.abs(part - self.wide[20:220, 40 + shift:280 + shift]).mean(), shift) for shift in range(0, 14 * STEP)]
        apart, shift = min(fits)
        return shift, apart


def expected(frames, config):
    """the position of each picture that is shown"""
    shown = []
    for frame in range(frames):
        at = frame * STEP
        if "bfi=on" in config:
            shown += [at] + [None] * (3 if "bfiFrames=3" in config else 1)
        elif "frameGeneration" in config:
            times = {"on": 2, "3": 3, "4": 4}[re.search(r"frameGeneration=(\w+)", config).group(1)]
            # (nothing to go by before the second frame)
            shown += [at - STEP + STEP * k / times if frame else at for k in range(1, times)] + [at]
        else:
            shown.append(at)
    return shown


def screen():
    """an X server for these tests"""
    for number in range(130, 160):
        if os.path.exists("/tmp/.X11-unix/X%d" % number):
            continue
        server = subprocess.Popen(["Xvfb", ":%d" % number, "-noreset", "-screen", "0", "640x480x24", "+extension", "GLX", "-extension", "MIT-SHM"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            if os.path.exists("/tmp/.X11-unix/X%d" % number) or server.poll() is not None:
                break
            time.sleep(0.1)
        if server.poll() is None:
            os.environ["DISPLAY"] = ":%d" % number
            return server
    sys.exit("no X server")


def main():
    build, wanted = os.path.abspath(sys.argv[1]), sys.argv[2:]
    work = tempfile.mkdtemp(prefix="vkpost-gl-frames-")
    runner = Runner(build, work)
    server = screen()
    try:
        return tests(runner, wanted)
    finally:
        server.terminate()
        server.wait(timeout=30)
        shutil.rmtree(work, ignore_errors=True)


def tests(runner, wanted):
    passed, failed = 0, []
    es = ("--api", "egl", "--profile", "es")
    gray = "effects=color;colorSaturation=1;"
    upscaled = ";upscale=bilinear;renderScale=0.5"
    cases = [("plain", "", (), 1.0)]
    for api, extra in (("glx", ()), ("egl", ("--api", "egl")), ("es", es), ("compatibility", ("--profile", "compat")), ("dlsym", ("--load", "dlsym")), ("multisampled", ("--api", "egl", "--samples", "4"))):
        cases += [("%s-%s" % (api, name), config, extra, 3.0) for name, config in (("black", "bfi=on"), ("generated", "frameGeneration=on"))]
    cases += [("black-3", "bfi=on;bfiFrames=3", (), 3.0), ("generated-3", "frameGeneration=3", (), 4.0), ("generated-4", "frameGeneration=4", (), 4.0)]
    cases += [("upscaled-" + name, config + upscaled, extra, 6.0) for name, config, extra in (("plain", "", ()), ("black", "bfi=on", ()), ("generated", "frameGeneration=on", ()),
                                                                                               ("egl-generated", "frameGeneration=3", ("--api", "egl")))]
    for name, config, extra, most in cases:
        if wanted and not any(w in name for w in wanted):
            continue
        pictures, problems, _log = runner.run(name, gray + config, 12, extra)
        positions, should = [runner.position(p) for p in pictures], expected(12, config)
        # (the first frame takes long, everything is set up in it: then the second one doesn't wait for a picture between them)
        late = range(0, len(should) // 12 * 2) if "frameGeneration" in config else ()
        if len(positions) != len(should):
            problems.append("%d pictures instead of %d" % (len(positions), len(should)))
        else:
            wrong = [(i, p, s) for i, ((p, _apart), s) in enumerate(zip(positions, should))
                     if ((p is None) != (s is None) or (s is not None and abs(p - s) > 1)) and not (i in late and p in (0, STEP))]
            if wrong:
                problems.append("picture %d is at %s instead of %s (%d are wrong)" % (*wrong[0], len(wrong)))
        worst = max((apart for p, apart in positions if p is not None), default=0.0)
        if worst > most:
            problems.append("a picture is %.1f off" % worst)
        report(name, problems, failed)
        passed += not problems

    # the beam: the light of its pictures together is that of the game's
    for name, config, extra, count in (("beam", "crtBeam=on", (), 2), ("beam-4", "crtBeam=on;crtBeamFrames=4", (), 4), ("beam-es", "crtBeam=on;crtBeamFrames=3", es, 3)):
        if wanted and not any(w in name for w in wanted):
            continue
        pictures, problems, _log = runner.run(name, gray + config, 6, extra, moving=0)
        if len(pictures) != 6 * count:
            problems.append("%d pictures instead of %d" % (len(pictures), 6 * count))
        else:
            light = sum((p / 255.0) ** 2.2 for p in pictures[-count:]) / count
            game = (runner.wide[:HEIGHT, :WIDTH] / 255.0) ** 2.2
            apart = numpy.abs(light - game).max()
            if apart > 0.02:
                problems.append("its light is up to %.3f off" % apart)
            if numpy.abs(pictures[-1] - pictures[-2]).max() < 60:
                problems.append("all of its pictures are the same")
        report(name, problems, failed)
        passed += not problems
    print("%d passed, %d failed: %s" % (passed, len(failed), " ".join(failed)))
    return 1 if failed else 0


def report(name, problems, failed):
    if problems:
        failed.append(name)
        print("FAIL  %s: %s" % (name, "; ".join(problems)), flush=True)
    else:
        print("PASS  " + name, flush=True)


if __name__ == "__main__":
    sys.exit(main())
