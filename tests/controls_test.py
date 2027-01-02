#!/usr/bin/env python3
# The settings that aren't an effect's, in a Vulkan and an OpenGL game with a window: keys, controller buttons, what is
# shown at the start, messages, screenshots, reloading, the frame rate limit, the performance mode, which games are left
# alone. Each in the config when the game starts, and most of them also changed while it runs, by saving the config and
# with `vkpost set`.
#
# usage: tests/controls_test.py <build-dir> [name...]
# needs: a build with -Dtests=true, vkcube, an X display (DISPLAY), xdotool, ImageMagick, numpy and Pillow

import glob
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

import numpy
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import picture_test  # noqa: E402

# what the games show without colors when vkPost's effects are on
GRAY = "effects=color;colorSaturation=0"
SHADER = """texture back : COLOR; sampler s { Texture = back; };
void v(in uint id : SV_VertexID, out float4 p : SV_Position, out float2 t : TEXCOORD) { t.x = (id == 2) ? 2.0 : 0.0; t.y = (id == 1) ? 2.0 : 0.0; p = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); }
float4 f(float4 p : SV_Position, float2 t : TEXCOORD) : SV_Target { float4 c = tex2D(s, t); return %s; }
technique T { pass { VertexShader = v; PixelShader = f; } }"""
LIBRARY = None  # the one with the controller
TESTS = []


def control(test):
    TESTS.append(test)
    return test


class Game:
    """A game with a window, in a home folder of its own"""

    number = 0

    def __init__(self, runner, api, config, command=None, environment=None, controller=False, home=None, frames=10000000, effects=True):
        Game.number += 1
        self.runner, self.api = runner, api
        self.home = home or os.path.join(runner.work, "games", "%s-%d" % (api, Game.number))
        os.makedirs(os.path.join(self.home, ".config/vkPost"), exist_ok=True)
        self.config = os.path.join(self.home, ".config/vkPost/vkPost.conf")
        if config is not None:
            self.write(config)
        self.environment = dict(os.environ, HOME=self.home, XDG_RUNTIME_DIR=self.home, VKPOST_LOG_LEVEL="info", VKPOST_LOG_FILE=os.path.join(self.home, "vkpost.log"))
        for key in ("ENABLE_VKPOST", "VKPOST_CONFIG", "VKPOST_CONFIG_FILE", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "LANG", "LC_ALL"):
            self.environment.pop(key, None)
        game = dict(self.environment, **(environment or {}))
        preload = []
        self.pipe = None
        if controller:
            folder = os.path.join(self.home, "input")
            os.makedirs(folder)
            os.mkfifo(os.path.join(folder, "event0"))
            game["VKPOST_TEST_CONTROLLER"] = os.path.join(folder, "event0")
            self.pipe = os.open(os.path.join(folder, "event0"), os.O_RDWR | os.O_NONBLOCK)
            preload.append(LIBRARY)
        if api == "vulkan":
            game.update(ENABLE_VKPOST="1", XDG_DATA_HOME=os.path.join(runner.work, "data"))
            self.command = command or ["vkcube", "--c", str(frames)]
        else:
            preload.append(os.path.join(runner.build, "src/libvkpost-gl.so"))
            self.command = command or [os.path.join(runner.build, "tests/vkpost-gl-test-app"), "--frames", str(frames), "--wait-ms", "5", "--size", "500x500",
                                       "--picture", os.path.join(runner.work, "halves.ppm")]
        if preload:
            game["LD_PRELOAD"] = ":".join(preload)
        self.out = os.path.join(self.home, "out")
        with open(self.out, "w", encoding="utf-8") as out:
            self.program = subprocess.Popen(self.command, env=game, stdout=out, stderr=subprocess.STDOUT)
        self.started = time.time()
        if effects:
            self.wait(lambda: self.state(), 30)
            time.sleep(0.3)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        if self.program.poll() is None:
            self.program.terminate()
        self.program.wait(timeout=30)
        if self.pipe is not None:
            os.close(self.pipe)

    def write(self, text):
        with open(self.config + ".new", "w", encoding="utf-8") as file:
            file.write(text.replace(";", "\n") + "\n")
        os.replace(self.config + ".new", self.config)

    def wait(self, what, seconds=5.0):
        end = time.time() + seconds
        while time.time() < end:
            value = what()
            if value:
                return value
            time.sleep(0.05)
        return what()

    def state(self, key=None):
        for file in glob.glob(os.path.join(self.home, ".cache/vkPost/control/*/state")):
            try:
                with open(file, encoding="utf-8") as text:
                    values = dict(line.rstrip("\n").split("=", 1) for line in text if "=" in line)
            except OSError:
                continue
            return values.get(key) if key else values
        return None

    def becomes(self, key, value, seconds=5.0):
        return bool(self.wait(lambda: self.state(key) == value, seconds))

    def log(self):
        text = ""
        for file in (self.out, os.path.join(self.home, "vkpost.log")):
            if os.path.exists(file):
                with open(file, encoding="utf-8", errors="replace") as log:
                    text += log.read()
        return text

    def vkpost(self, *arguments):
        return subprocess.run(["sh", os.path.join(self.runner.build, "src/vkpost"), *arguments], env=self.environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, check=False, timeout=60).stdout

    # (held longer than a frame takes on a busy machine: vkPost looks at the keys once a frame)
    def press(self, *keys, held=0.2):
        for key in keys:
            xdo("keydown", key)
        time.sleep(held)
        for key in reversed(keys):
            xdo("keyup", key)
        time.sleep(0.05)

    def buttons(self, *codes, held=0.2):
        for value in (1, 0):
            for code in codes:
                os.write(self.pipe, struct.pack("llHHi", 0, 0, 1, code, value) + struct.pack("llHHi", 0, 0, 0, 0, 0))
            time.sleep(held)

    def picture(self):
        """what the screen shows at the window"""
        tree = subprocess.run(["xwininfo", "-root", "-children"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, check=False).stdout
        windows = [(int(w) * int(h), window) for window, w, h in re.findall(r"^\s+(0x[0-9a-f]+) .*?(\d+)x(\d+)\+", tree, re.M)]
        png = subprocess.run(["import", "-window", max(windows)[1] if windows else "root", "png:-"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False).stdout
        with Image.open(io.BytesIO(png)) as image:
            return numpy.asarray(image.convert("RGB")).astype(int)

    def colored(self, left=0.0, right=1.0):
        """whether that part of the picture has colors"""
        image = self.picture()
        part = image[:, int(image.shape[1] * left):max(int(image.shape[1] * right), 1)]
        return bool(((part.max(axis=2) - part.min(axis=2)) > 30).mean() > 0.01)

    def texts(self):
        """the corners with text of vkPost's (its white letters), and how high the text is"""
        image = self.picture()
        height, width = image.shape[:2]
        white = image.min(axis=2) > 200
        found = {}
        for vertical, rows in (("top", slice(0, height // 4)), ("bottom", slice(height - height // 4, height))):
            for side, columns in (("left", slice(0, width // 3)), ("right", slice(width - width // 3, width))):
                part = white[rows, columns]
                if part.sum() > 15:
                    lines = numpy.flatnonzero(part.any(axis=1))
                    found[vertical + "-" + side] = int(lines[-1] - lines[0] + 1)
        return found


def xdo(*arguments):
    subprocess.run(["xdotool", *arguments], check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


BTN = dict(A=0x130, B=0x131, X=0x133, Y=0x134, LB=0x136, RB=0x137, Back=0x13A, Start=0x13B)


@control
def keys(runner, api, check):
    """each key, in the config at the start, in one saved while the game runs, and with vkpost set"""
    def actions(game, names, how):
        def flips(option, key, before, after):
            first = game.state(key)
            game.press(names[option])
            check("%s (%s)" % (option, how), first == before and game.becomes(key, after), "%s was %r and is %r" % (key, first, game.state(key)))
            game.press(names[option])
            check("%s again (%s)" % (option, how), game.becomes(key, before), "%s is %r" % (key, game.state(key)))
        flips("toggleKey", "effects", "on", "off")
        flips("splitKey", "split", "off", "on")
        flips("timingsKey", "timings", "off", "on")
        flips("menuKey", "menu", "off", "on")
        flips("presetKey", "preset", "", "warm")
        shots = len(glob.glob(game.home + "/shots/*.png"))
        game.press(names["screenshotKey"])
        check("screenshotKey (%s)" % how, game.wait(lambda: len(glob.glob(game.home + "/shots/*.png")) == shots + 1), "no screenshot")

    def config(names, home="~"):
        return GRAY + ";" + ";".join("%s=%s" % pair for pair in names.items()) + ";screenshotDir=%s/shots;[warm];colorTemperature=0.5" % home
    options = ("toggleKey", "splitKey", "timingsKey", "menuKey", "presetKey", "screenshotKey")
    first, second, third = (dict(zip(options, row)) for row in (("F5", "F6", "F7", "F8", "F9", "F10"), ("F6", "F7", "F8", "F9", "F10", "F5"), ("u", "i", "o", "p", "j", "k")))
    with Game(runner, api, config(first)) as game:
        actions(game, first, "at the start")
        game.write(config(second))
        game.wait(lambda: "config file changed" in game.log())
        time.sleep(0.6)
        actions(game, second, "config saved")
        game.vkpost("set", *("%s=%s" % pair for pair in third.items()))
        time.sleep(0.8)
        actions(game, third, "vkpost set")
        game.vkpost("unset", *third)
        time.sleep(0.8)
        actions(game, second, "vkpost unset")


@control
def combinations(runner, api, check):
    """combinations, keys of their own names, no key"""
    with Game(runner, api, GRAY + ";toggleKey=F9;splitKey=Control_L+F9;menuKey=none") as game:
        game.press("Control_L", "F9")
        check("Control_L+F9", game.becomes("split", "on"), "no before/after view")
        check("F9 alone isn't pressed with Control_L+F9", game.state("effects") == "on", "effects are off")
        game.press("F9")
        check("F9 alone", game.becomes("effects", "off") and game.state("split") == "on", "%r" % game.state())
        game.press("Shift_L", "F9")
        check("F9 with another key held", game.becomes("effects", "on"), "effects are off")
        game.press("End")
        time.sleep(0.3)
        check("menuKey = none", game.state("menu") == "off", "the menu is open")
    # (not Esc and the space bar, which vkcube has itself)
    for name, key in (("home", "Home"), ("PageUp", "Prior"), ("page_down", "Next"), ("Ctrl+F12", "Control_L+F12"), ("Shift+Alt+f3", "Shift_L+Alt_L+F3"),
                      ("Del", "Delete"), ("Backspace", "BackSpace"), ("Enter", "Return"), ("A", "a"), ("PrintScreen", "Print")):
        with Game(runner, api, GRAY + ";menuKey=none;toggleKey=" + name) as game:
            game.press(*key.split("+"))
            check("toggleKey = " + name, game.becomes("effects", "off", 1.5), "effects are on")
    with Game(runner, api, GRAY + ";presetKey=End;[warm];colorTemperature=0.5") as game:
        game.press("End")
        check("presetKey = End, the menu's key unless it is set", game.becomes("preset", "warm") and game.state("menu") == "off", "%r" % game.state())


@control
def hold(runner, api, check):
    with Game(runner, api, GRAY + ";toggleMode=hold;toggleKey=F9") as game:
        check("toggleMode = hold, not held", not game.colored(), "the effects are off")
        xdo("keydown", "F9")
        time.sleep(0.4)
        check("toggleMode = hold, held", game.colored(), "the effects are on")
        xdo("keyup", "F9")
        time.sleep(0.4)
        check("toggleMode = hold, released", not game.colored(), "the effects are off")


@control
def buttons(runner, api, check):
    config = GRAY + ";toggleButton=Back+RB;menuButton=Back+LB;screenshotButton=Back+X;splitButton=Back+Y;presetButton=Back+A;timingsButton=Back+B;reloadButton=Back+Start;screenshotDir=~/shots;[warm];colorTemperature=0.5"
    with Game(runner, api, config, controller=True) as game:
        for option, button, key, value in (("toggleButton", "RB", "effects", "off"), ("splitButton", "Y", "split", "on"), ("timingsButton", "B", "timings", "on"),
                                           ("presetButton", "A", "preset", "warm"), ("menuButton", "LB", "menu", "on")):
            game.buttons(BTN["Back"], BTN[button])
            check(option, game.becomes(key, value), "%s is %r" % (key, game.state(key)))
        game.buttons(BTN["Back"], BTN["LB"])
        check("menuButton again", game.becomes("menu", "off"), "the menu is open")
        game.buttons(BTN["Back"], BTN["X"])
        check("screenshotButton", game.wait(lambda: glob.glob(game.home + "/shots/*.png")), "no screenshot")
        before = game.log().count("config reloaded")
        game.buttons(BTN["Back"], BTN["Start"])
        check("reloadButton", game.wait(lambda: game.log().count("config reloaded") > before), "no reload")


@control
def start(runner, api, check):
    """what is on when the game starts"""
    for option, key, value in (("enableOnLaunch=off", "effects", "off"), ("splitViewOnLaunch=on", "split", "on"), ("showTimings=on", "timings", "on"), ("preset=warm", "preset", "warm")):
        with Game(runner, api, option + ";" + GRAY + ";[warm];colorTemperature=0.5") as game:
            check(option, game.state(key) == value, "%s is %r" % (key, game.state(key)))
            if key == "effects":
                check(option + ", the picture", game.colored(), "it has no colors")
    with Game(runner, api, GRAY + ";osdOnLaunch=on;osdDuration=20") as game:
        check("osdOnLaunch=on", "top-left" in game.texts(), "no text")
    with Game(runner, api, GRAY) as game:
        check("osdOnLaunch=off", not game.texts(), "%r" % game.texts())
        for how, change in (("config saved", lambda text: game.write(GRAY + ";" + text)), ("vkpost set", lambda text: game.vkpost("set", text))):
            change("showTimings=on")
            check("showTimings=on (%s)" % how, game.becomes("timings", "on"), "no times")
            change("showTimings=off")
            check("showTimings=off (%s)" % how, game.becomes("timings", "off"), "times")


@control
def messages(runner, api, check):
    """osd, osdPosition, osdScale, osdDuration"""
    positions = ("top-left", "top-right", "bottom-left", "bottom-right")
    for position in positions + ("TOP-RIGHT", "bottom right", "BottomLeft"):
        with Game(runner, api, GRAY + ";osdOnLaunch=on;osdDuration=20;osdPosition=" + position) as game:
            found = game.texts()
            wanted = {"bottom right": "bottom-right", "BottomLeft": "bottom-left"}.get(position, position.lower())
            check("osdPosition = " + position, list(found) == [wanted], "text at %r" % found)
    with Game(runner, api, GRAY + ";osdDuration=20;toggleKey=F9") as game:
        def shown(text, how):
            if how == "vkpost set":
                game.vkpost("set", *text.split(";"))
            else:
                game.write(GRAY + ";toggleKey=F9;" + text)
            time.sleep(1.2)
            game.press("F9")
            game.press("F9")
            time.sleep(0.3)
            return game.texts()
        for how in ("config saved", "vkpost set"):
            for position in positions[1:]:
                found = shown("osdDuration=20;osdPosition=" + position, how)
                check("osdPosition = %s (%s)" % (position, how), list(found) == [position], "text at %r" % found)
            small = shown("osdDuration=20;osdPosition=top-left;osdScale=1", how)
            large = shown("osdDuration=20;osdPosition=top-left;osdScale=3", how)
            check("osdScale (%s)" % how, 0 < small.get("top-left", 0) * 2 <= large.get("top-left", 0), "1: %r, 3: %r" % (small, large))
            check("osd = off (%s)" % how, not shown("osd=off", how), "text")
            check("osd = on (%s)" % how, shown("osd=on;osdDuration=20", how), "no text")
            found = shown("osdDuration=0.4;osd=on", how)
            time.sleep(0.8)
            check("osdDuration = 0.4 (%s)" % how, not game.texts(), "still there")
        game.vkpost("reset")


@control
def split(runner, api, check):
    black = "effects=color;colorBrightness=-1"  # (where the effects are)
    for position in (0.25, 0.75):
        with Game(runner, api, black + ";osd=off;splitViewOnLaunch=on;splitPosition=%s" % position) as game:
            def right(where):
                image = game.picture()
                line  = int(image.shape[1] * where)
                upper = image[:image.shape[0] // 2]  # (each side has its name at the bottom)
                return upper[:, :line - 8].max(axis=(0, 2)).min() > 30 and upper[:, line + 8:].max() < 8
            check("splitPosition = %s" % position, game.wait(lambda: right(position), 4), "the line isn't there")
            other = 1 - position
            game.vkpost("set", "splitPosition=%s" % other)
            check("splitPosition = %s (vkpost set)" % other, game.wait(lambda: right(other), 4), "the line isn't there")
            game.vkpost("reset")
            check("splitPosition = %s (vkpost reset)" % position, game.wait(lambda: right(position), 4), "the line isn't there")
            game.write(black + ";osd=off;splitPosition=%s" % other)
            check("splitPosition = %s (config saved)" % other, game.wait(lambda: right(other), 4), "the line isn't there")


@control
def screenshots(runner, api, check):
    def files(game, folder):
        return sorted(os.path.basename(f) for f in glob.glob(os.path.join(game.home, folder, "*")))
    with Game(runner, api, GRAY + ";screenshotDir=~/my shots/a;screenshotAtFrame=20:40;screenshotOriginal=on".replace("~/my shots/a", '"~/my shots/a"')) as game:
        game.wait(lambda: len(files(game, "my shots/a")) >= 4)
        time.sleep(0.3)
        names = files(game, "my shots/a")
        check("screenshotDir, screenshotAtFrame, screenshotOriginal", len(names) == 4 and sum("_original" in n for n in names) == 2, "%r" % names)
        game.vkpost("set", "screenshotOriginal=off", "screenshotDir=" + os.path.join(game.home, "other"))
        time.sleep(0.8)
        game.vkpost("screenshot")
        check("screenshotDir, screenshotOriginal = off (vkpost set)", game.wait(lambda: len(files(game, "other")) == 1), "%r" % files(game, "other"))
    with Game(runner, api, GRAY) as game:
        game.vkpost("screenshot")
        check("the default folder", game.wait(lambda: len(files(game, "Pictures/vkPost")) == 1), "%r" % game.log()[-300:])


@control
def reload(runner, api, check):
    with Game(runner, api, GRAY + ";reloadOnConfigChange=off;reloadKey=F10") as game:
        game.write("effects=none;reloadOnConfigChange=off;reloadKey=F10")
        time.sleep(1.5)
        check("reloadOnConfigChange = off", not game.colored(), "the new config is used")
        game.press("F10")
        check("reloadKey", game.wait(game.colored), "the old config is used")
        game.write(GRAY + ";reloadKey=F10")
        game.press("F10")
        check("reloadOnConfigChange = on again", game.wait(lambda: not game.colored()), "the old config is used")
        time.sleep(0.6)
        game.write("effects=none")
        check("reloadOnConfigChange = on", game.wait(game.colored), "the old config is used")
    for on in ("on", "off"):
        shader = os.path.join(runner.work, "%s-%s.fx" % (api, on))

        def source(text):
            with open(shader, "w", encoding="utf-8") as file:
                file.write(SHADER % text)
        source("float4(c.ggg, 1.0)")
        with Game(runner, api, "effects=mine;mine=%s;reloadOnShaderChange=%s" % (shader, on)) as game:
            check("a shader (reloadOnShaderChange = %s)" % on, not game.colored(), "it does nothing: " + game.log()[-300:])
            time.sleep(1.1)
            source("c")
            changed = game.wait(game.colored, 5 if on == "on" else 2)
            check("reloadOnShaderChange = " + on, bool(changed) == (on == "on"), "the shader %s read again" % ("was" if changed else "wasn't"))


@control
def limits(runner, api, check):
    counts = os.path.join(runner.work, "frames")

    def count():
        with open(counts, encoding="utf-8") as file:
            return int(file.read() or 0)

    def rate(seconds=1.5):
        first, begin = count(), time.time()
        time.sleep(seconds)
        return (count() - first) / (time.time() - begin)
    # (a Vulkan program without a window, whose frame rate nothing else limits)
    command = None if api == "opengl" else [os.path.join(runner.build, "tests/vkpost-stress-test"), "image", os.path.join(runner.work, "halves.ppm"), "10000000"]
    for method in ("late", "early"):
        with Game(runner, api, GRAY + ";fpsLimit=40;fpsLimitMethod=" + method, command=command, environment={"VKPOST_TEST_FRAME_COUNT": counts}) as game:
            time.sleep(0.5)
            found = rate()
            check("fpsLimit = 40, %s" % method, abs(found - 40) < 4, "%.1f" % found)
            game.vkpost("set", "fpsLimit=20")
            time.sleep(0.3)
            found = rate()
            check("fpsLimit = 20 (vkpost set), %s" % method, abs(found - 20) < 3, "%.1f" % found)
            game.vkpost("unset", "fpsLimit")
            time.sleep(0.8)
            found = rate()
            check("vkpost unset fpsLimit, %s" % method, abs(found - 40) < 4, "%.1f" % found)
            game.write(GRAY + ";fpsLimit=29.5")
            time.sleep(1.2)
            found = rate(3)
            check("fpsLimit = 29.5 (config saved), %s" % method, abs(found - 29.5) < 2, "%.1f" % found)
            game.write(GRAY)
            time.sleep(1.2)
            found = rate()
            check("no fpsLimit (config saved), %s" % method, found > 45, "%.1f" % found)
            game.vkpost("set", "fpsLimit=59.94")
            time.sleep(0.5)
            check("vkpost settings: fpsLimit = 59.94", "59.94" in game.vkpost("settings"), [line for line in game.vkpost("settings").splitlines() if "fpsLimit" in line])


@control
def background(runner, api, check):
    """fpsLimitBackground: another limit while another program has the keyboard focus, none before the game had it"""
    counts = os.path.join(runner.work, "background-frames")
    other = None

    def rate(seconds=2.0):
        with open(counts, encoding="utf-8") as file:
            first, begin = int(file.read() or 0), time.time()
        time.sleep(seconds)
        with open(counts, encoding="utf-8") as file:
            return (int(file.read() or 0) - first) / (time.time() - begin)

    def windows(but=()):
        found = subprocess.run(["xdotool", "search", "--onlyvisible", "--maxdepth", "1", "--name", ""], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, check=False)
        return [w for w in found.stdout.split() if w not in but]
    before = windows()

    def said(game, text):
        with open(os.path.join(game.home, "vkpost.log"), encoding="utf-8", errors="replace") as file:
            return file.read().count(text)
    with Game(runner, api, GRAY + ";fpsLimitBackground=5", environment={"VKPOST_TEST_FRAME_COUNT": counts}) as game:
        mine = game.wait(lambda: windows(before))
        check("the game's window is found", mine, "xdotool sees none")
        other = subprocess.Popen([os.path.join(runner.build, "tests/vkpost-gl-test-app"), "--frames", "10000000", "--size", "100x100", "--wait-ms", "20"],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            theirs = game.wait(lambda: windows(before + mine))
            check("the other window is there", theirs, "xdotool sees none")
            xdo("windowfocus", "--sync", theirs[0])
            time.sleep(1)
            check("no limit before the game had the focus", said(game, "in the background") == 0, "it is limited")
            xdo("windowfocus", "--sync", mine[0])
            time.sleep(0.5)
            xdo("windowfocus", "--sync", theirs[0])
            check("another window has the focus", game.wait(lambda: said(game, "in the background") == 1), "%d times" % said(game, "in the background"))
            if api == "opengl":
                found = rate()
                check("fpsLimitBackground = 5", abs(found - 5) < 1.5, "%.1f" % found)
            xdo("windowfocus", "--sync", mine[0])
            check("the game has the focus again", game.wait(lambda: said(game, "in the foreground") == 1), "%d times" % said(game, "in the foreground"))
            if api == "opengl":
                found = rate()
                check("no limit in the foreground", found > 25, "%.1f" % found)
            game.vkpost("set", "fpsLimitBackground=0")
            time.sleep(0.3)
            xdo("windowfocus", "--sync", theirs[0])
            time.sleep(1)
            check("fpsLimitBackground = 0 (vkpost set)", said(game, "in the background") == 1, "%d times" % said(game, "in the background"))
            if api == "opengl":
                found = rate()
                check("no limit in the background with fpsLimitBackground = 0", found > 25, "%.1f" % found)
        finally:
            other.terminate()
            other.wait(timeout=30)


@control
def beam(runner, api, check):
    """the CRT beam's gamma: the gray of vkcube's background (0.2) in the part of the picture that is lit, half of it in each
    of two frames with twice the light: 0.2 * 2 ^ (1 / gamma)"""
    if api != "vulkan":
        return

    def gray(game):
        return max(int(game.picture()[8, 8].max()) for _ in range(12))
    with Game(runner, api, "effects=none;osd=off;crtBeam=on;crtBeamFrames=2;crtBeamGamma=1") as game:
        check("crtBeamGamma = 1", abs(gray(game) - 102) < 6, gray(game))
        game.vkpost("set", "crtBeamGamma=3")
        check("crtBeamGamma = 3 (vkpost set)", game.wait(lambda: abs(gray(game) - 64) < 6), gray(game))
        game.write("effects=none;osd=off;crtBeam=on;crtBeamFrames=2;crtBeamGamma=1.5")
        game.vkpost("reset")
        check("crtBeamGamma = 1.5 (config saved)", game.wait(lambda: abs(gray(game) - 81) < 6), gray(game))


@control
def upscaling(runner, api, check):
    """upscaling in OpenGL: the kinds and the sharpness while the game runs, the split view, screenshots, effects off"""
    if api != "opengl":
        return
    detail = os.path.join(runner.work, "detail.ppm")
    if not os.path.exists(detail):
        noise = Image.fromarray((numpy.random.default_rng(5).integers(0, 2, (100, 100, 3)) * 160 + 40).astype(numpy.uint8).repeat(8, 0).repeat(8, 1))
        noise.resize((1000, 1000), Image.Resampling.BICUBIC).save(detail)
    # a game that fills the screen that it sees, half as wide and high as the real one
    width, height = (int(n) // 2 for n in subprocess.run(["xdotool", "getdisplaygeometry"], stdout=subprocess.PIPE, text=True, check=True).stdout.split())
    command = [os.path.join(runner.build, "tests/vkpost-gl-test-app"), "--frames", "10000000", "--wait-ms", "5", "--size", "%dx%d" % (width, height), "--picture", detail]

    def game(config, **more):
        return Game(runner, api, config, command=command, **more)

    def steady(playing):
        last = playing.picture()
        for _ in range(20):
            time.sleep(0.1)
            now = playing.picture()
            if now.shape == last.shape and abs(now - last).max() < 2:
                break
            last = now
        return now

    def contrast(image):
        return abs(numpy.diff(image, axis=1)).mean()

    def changes(playing, before, how):
        check(how, playing.wait(lambda: abs(playing.picture() - before).max() > 12, 15), "the picture is the same")
        return steady(playing)
    config = "effects=none;osd=off;upscale=%s;renderScale=0.5"
    plain = {}
    for kind in ("bilinear", "integer", "sharp", "nis", "fsr", "temporal"):
        with game(config % kind) as playing:
            plain[kind] = steady(playing)
            check("upscale = %s: the window" % kind, plain[kind].shape == (2 * height, 2 * width, 3), plain[kind].shape)
            check("upscale = %s: no errors" % kind, "vkPost err" not in playing.log(), playing.log()[-400:])
    for a, b in (("bilinear", "integer"), ("bilinear", "sharp"), ("bilinear", "nis"), ("bilinear", "fsr"), ("nis", "fsr")): # (sharp and integer are the same at twice the size)
        check("%s and %s are different" % (a, b), abs(plain[a] - plain[b]).max() > 8, "the same")
    check("fsr is sharper than bilinear", contrast(plain["fsr"]) > contrast(plain["bilinear"]) * 1.02, (contrast(plain["fsr"]), contrast(plain["bilinear"])))

    with game(config % "fsr") as playing:
        before = steady(playing)
        playing.vkpost("set", "upscaleSharpness=1")
        sharp = changes(playing, before, "upscaleSharpness = 1 (vkpost set)")
        check("it is sharper", contrast(sharp) > contrast(before), (contrast(sharp), contrast(before)))
        playing.vkpost("unset", "upscaleSharpness")
        check("upscaleSharpness (vkpost unset)", playing.wait(lambda: abs(playing.picture() - before).max() < 3, 15), "another picture")
        for kind in ("nis", "integer", "sharp", "bilinear"):
            playing.vkpost("set", "upscale=" + kind)
            check("upscale = %s (vkpost set)" % kind, playing.wait(lambda: abs(playing.picture() - plain[kind]).max() < 3, 15), "not the picture of a start with it")
        playing.vkpost("set", "upscale=off")
        time.sleep(0.5)
        check("upscale = off while the game runs: bilinear, and a message", abs(playing.picture() - plain["bilinear"]).max() < 3 and "from the next start of the game on" in playing.log(),
              playing.log()[-300:])
        playing.write(config % "fsr")
        playing.vkpost("reset")
        check("upscale = fsr (config saved)", playing.wait(lambda: abs(playing.picture() - before).max() < 3, 15), "another picture")
        said = playing.log().count("from the next start")
        playing.vkpost("set", "renderScale=0.7")
        check("renderScale: a message that it's from the next start on", playing.wait(lambda: playing.log().count("from the next start") > said), playing.log()[-300:])
        check("no errors", "vkPost err" not in playing.log(), [line for line in playing.log().splitlines() if "vkPost err" in line][:3])

    # effects, the split view and screenshots with it
    shots = ";screenshotDir=~/shots;screenshotOriginal=on"
    with game("effects=color;colorSaturation=0;osd=off;upscale=sharp;renderScale=0.5" + shots) as playing:
        gray = steady(playing)
        check("an effect with upscaling", (gray.max(axis=2) - gray.min(axis=2)).max() < 4, "it has colors")
        playing.vkpost("split")
        half = steady(playing)

        def colors(part):
            return bool((part.max(axis=2) - part.min(axis=2)).max() > 60)
        left, right = (slice(0, height), slice(0, width - 10)), (slice(0, height), slice(width + 10, 2 * width))
        check("the split view", colors(half[left]) != colors(half[right]), (colors(half[left]), colors(half[right])))
        game_side = left if colors(half[left]) else right
        side, whole = half[game_side], plain["sharp"][game_side]
        check("the game's side is upscaled like without effects", abs(side - whole).max() < 4, abs(side - whole).max())
        playing.vkpost("split")
        check("without the split view", playing.wait(lambda: abs(playing.picture() - gray).max() < 3, 15), "another picture")
        playing.vkpost("screenshot")

        def files():
            return sorted(glob.glob(os.path.join(playing.home, "shots", "*")))
        playing.wait(lambda: len(files()) == 2, 10)
        time.sleep(0.5)
        check("two screenshots", len(files()) == 2, files())
        for file in files():
            with Image.open(file) as image:
                saved = numpy.asarray(image.convert("RGB")).astype(int)
            should = plain["sharp"] if "_original" in file else gray
            check("the screenshot %s effects" % ("without" if "_original" in file else "with"), saved.shape == should.shape and abs(saved - should).max() < 4,
                  (saved.shape, abs(saved - should).max() if saved.shape == should.shape else ""))
        playing.vkpost("off")
        check("effects off (vkpost off)", playing.wait(lambda: abs(playing.picture() - plain["sharp"]).max() < 3, 15), "another picture")
        playing.vkpost("on")
        check("effects on (vkpost on)", playing.wait(lambda: abs(playing.picture() - gray).max() < 3, 15), "another picture")

    # the text at the top left is as large as without upscaling: it's drawn on the window's pixels
    heights = []
    for upscale in ("", ";upscale=fsr;renderScale=0.5"):
        size = "%dx%d" % ((width, height) if upscale else (2 * width, 2 * height))
        with Game(runner, api, GRAY + ";osdOnLaunch=on;osdDuration=20" + upscale, command=command[:5] + ["--size", size, "--picture", os.path.join(runner.work, "halves.ppm")]) as playing:
            heights.append(playing.wait(lambda: playing.texts().get("top-left"), 5))
    check("the text is as large as without upscaling", heights[0] and heights[0] == heights[1], heights)


@control
def performance(runner, api, check):
    config = "effects=smaa:cas:grain;performanceTarget=990"
    with Game(runner, api, config) as game:
        check("performanceTarget = 990", game.wait(lambda: game.state("paused"), 10), "nothing is left out")
        game.write(config + ";performanceKeep=smaa:cas:grain")
        check("performanceKeep = all of them (config saved)", game.becomes("paused", "", 5), "%r are left out" % game.state("paused"))
        game.write(config + ";performanceKeep=CAS")
        check("performanceKeep = cas (config saved)", game.wait(lambda: "cas" not in (game.state("paused") or "cas") and "smaa" in game.state("paused"), 10), "%r are left out" % game.state("paused"))
        game.vkpost("set", "performanceTarget=0")
        check("performanceTarget = 0 (vkpost set)", game.becomes("paused", "", 5), "%r are left out" % game.state("paused"))


@control
def alone(runner, api, check):
    """games that are left alone, and games without the control folder"""
    name = "vkcube" if api == "vulkan" else "vkpost-gl-test-app"
    for config in ("bypass=on", "bypassApps=" + name, "bypassApps=steam:" + name.upper(), "bypassApps=%s.exe:steam" % name):
        with Game(runner, api, GRAY + ";" + config, effects=False) as game:
            time.sleep(1.5)
            check(config, game.colored() and not game.state(), "it has the effects")
    with Game(runner, api, GRAY + ";bypassApps=another") as game:
        check("bypassApps = another", not game.colored(), "it has no effects")
    with Game(runner, api, GRAY + ";remoteControl=off", effects=False) as game:
        time.sleep(1.5)
        check("remoteControl = off", not game.colored() and not game.state(), "%r" % game.state())
        game.write(GRAY)
        check("remoteControl = on (config saved)", game.wait(game.state), "no folder")
        game.write(GRAY + ";remoteControl=off")
        check("remoteControl = off (config saved)", game.wait(lambda: not game.state()), "the folder is there")
    shader = os.path.join(runner.work, api + ".fx")
    with open(shader, "w", encoding="utf-8") as file:
        file.write(SHADER % "c")
    for value, wanted in (("on", True), ("off", False)):
        with Game(runner, api, "effects=mine;mine=%s;shaderCache=%s" % (shader, value)) as game:
            time.sleep(0.5)
        files = [f for f in glob.glob(game.home + "/.cache/vkPost/**", recursive=True) if os.path.isfile(f) and "/vkPost/control/" not in f and "/vkPost/games" not in f]
        # (a Vulkan driver may have nothing to keep, but the folder is there)
        there = bool(files) if api == "opengl" else os.path.isdir(game.home + "/.cache/vkPost/vulkan")
        check("shaderCache = " + value, there == wanted, "%r" % files)
        check("shaderCache = %s, the effects" % value, "could not be loaded" not in game.log(), "they don't load")


@control
def order(runner, api, check):
    """which of several places for a setting wins: vkpost set, the preset, VKPOST_CONFIG, the game's own config, the config"""
    name = "vkcube" if api == "vulkan" else "vkpost-gl-test-app"
    home = os.path.join(runner.work, "order-" + api)
    os.makedirs(home + "/.config/vkPost/apps")
    with open(home + "/.config/vkPost/apps/%s.conf" % name, "w", encoding="utf-8") as file:
        file.write("casSharpness = 0.2\ncasDenoise = 0.2\ncasAntiHalo = 0.2\n")
    with Game(runner, api, "effects=cas;casSharpness=0.1;casDenoise=0.1;casAntiHalo=0.1;casLumaOnly=on;preset=p;[p];casAntiHalo=0.4", home=home,
              environment={"VKPOST_CONFIG": "casAntiHalo=0.3;casDenoise=0.3"}) as game:
        def value(key):
            for line in game.vkpost("settings").splitlines():
                if line.split()[:1] == [key]:
                    return line.split()[2] if line.split()[1] == "=" else line.split()[1]
            return None
        found = {key: value(key) for key in ("casSharpness", "casDenoise", "casAntiHalo", "casLumaOnly")}
        check("config < the game's config < VKPOST_CONFIG < preset", found == {"casSharpness": "0.2", "casDenoise": "0.3", "casAntiHalo": "0.4", "casLumaOnly": "on"}, "%r" % found)
        game.vkpost("set", "casAntiHalo=0.5")
        check("vkpost set wins", game.wait(lambda: value("casAntiHalo") == "0.5"), value("casAntiHalo"))


@control
def language(runner, api, check):
    for code, text in (("de", "Effekte aus"), ("fr", "effets"), ("es", "efectos"), ("it", "effetti"), ("pt", "efeitos"), ("en", "effects off"), ("DE", "Effekte aus")):
        with Game(runner, api, GRAY + ";language=" + code) as game:
            game.press("Home")
            check("language = " + code, game.wait(lambda: text.lower() in game.log().lower(), 2), "no %r in the log" % text)
    with Game(runner, api, GRAY + ";language=auto", environment={"LANG": "de_AT.UTF-8"}) as game:
        game.press("Home")
        check("language = auto, LANG=de_AT.UTF-8", game.wait(lambda: "Effekte aus" in game.log(), 2), "not German")


def main():
    global LIBRARY
    build, wanted = os.path.abspath(sys.argv[1]), sys.argv[2:]
    LIBRARY = os.environ.get("VKPOST_TEST_CONTROLLER_LIBRARY") or os.path.join(build, "tests/libvkpost-test-controller.so")
    work = tempfile.mkdtemp(prefix="vkpost-controls-")
    runner = picture_test.Runner(build, work)
    Image.fromarray(numpy.array([[[204, 51, 51]], [[51, 51, 204]]], numpy.uint8).repeat(250, axis=0).repeat(500, axis=1)).save(os.path.join(work, "halves.ppm"))
    counts = [0, 0]
    for test in TESTS:
        if wanted and test.__name__ not in wanted:
            continue
        for api in ("vulkan", "opengl"):
            if os.environ.get("APIS") and api not in os.environ["APIS"]:
                continue

            def check(name, fine, otherwise):
                counts[0 if fine else 1] += 1
                print("%s  %s: %s%s" % ("PASS" if fine else "FAIL", api, name, "" if fine else ": %s" % (otherwise,)), flush=True)
            try:
                test(runner, api, check)
            except (OSError, subprocess.SubprocessError, ValueError, TypeError) as error:
                check(test.__name__, False, repr(error))
    print("%d passed, %d failed" % tuple(counts))
    if counts[1]:
        print("homes and logs: " + work)
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if counts[1] else 0


if __name__ == "__main__":
    sys.exit(main())
