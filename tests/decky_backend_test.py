#!/usr/bin/env python3
# Tests of the Decky plugin's backend (decky/main.py) without Decky: a stand-in for the decky module, a home folder in
# /tmp and game folders as vkPost makes them. With --live, the backend controls a game that runs (tests/run-gl-tests.sh
# starts the OpenGL test program with XDG_CACHE_HOME=<home>/.cache):
#   decky_backend_test.py                       the tests
#   decky_backend_test.py --live <home> <command>...   sends the commands to the running game, prints its status after each
import asyncio
import fcntl
import importlib.util
import logging
import os
import sys
import tempfile
import threading
import time
import types

sys.dont_write_bytecode = True  # no __pycache__ in decky/

SRC_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load_backend(home):
    decky = types.ModuleType("decky")
    decky.DECKY_USER_HOME = home
    decky.logger = logging.getLogger("decky-test")
    sys.modules["decky"] = decky
    spec = importlib.util.spec_from_file_location("vkpost_decky_main", os.path.join(SRC_DIR, "decky", "main.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


failures = 0


def check(condition, text):
    global failures
    if not condition:
        failures += 1
        print("FAIL  " + text)


def make_game(root, name, state, locked=True):
    folder = os.path.join(root, name)
    os.makedirs(os.path.join(folder, "commands"))
    with open(os.path.join(folder, "state"), "w") as file:
        file.write(state)
    lock_fd = os.open(os.path.join(folder, "lock"), os.O_RDWR | os.O_CREAT, 0o600)
    if locked:
        fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    return folder, lock_fd


def fake_game(folder, stop):
    """Does what vkPost does with the commands: takes them, counts them, and says so in the state file."""
    done = 0
    while not stop.is_set():
        commands = os.path.join(folder, "commands")
        for name in sorted(os.listdir(commands)):
            if name.startswith("."):
                continue
            with open(os.path.join(commands, name)) as file:
                command = file.read().strip()
            os.unlink(os.path.join(commands, name))
            done += 1
            effects = "off" if command == "off" else "on"
            with open(os.path.join(folder, ".state"), "w") as file:
                file.write("app=Game\napi=vulkan\neffects=%s\nlast=%s\ncommands=%d\n" % (effects, command, done))
            os.rename(os.path.join(folder, ".state"), os.path.join(folder, "state"))
        time.sleep(0.02)


def tests():
    with tempfile.TemporaryDirectory() as home:
        backend = load_backend(home)
        plugin = backend.Plugin()
        root = os.path.join(home, ".cache", "vkPost", "control")
        flatpak_root = os.path.join(home, ".var", "app", "com.valvesoftware.Steam", "cache", "vkPost", "control")
        os.makedirs(root)
        os.makedirs(flatpak_root)

        check(asyncio.run(plugin.status()) == [], "no games at first")

        game, game_lock = make_game(root, "100-vulkan-abcdef",
                                    "pid=100\napp=vkcube\napi=vulkan\neffects=on\npreset=warm\npresets=warm,Cold One\n"
                                    "chain=cas,smaa\nsplit=off\ntimings=on\nversion=0.9.0\ncommands=0\n")
        flatpak_game, flatpak_lock = make_game(flatpak_root, "7-opengl-123456", "app=Other\napi=opengl\neffects=off\n")
        gone, gone_lock = make_game(root, "5-vulkan-000000", "app=Gone\n", locked=False)
        os.makedirs(os.path.join(root, ".hidden"))

        games = asyncio.run(plugin.status())
        check(len(games) == 2, "two games: %r" % games)
        by_id = {game_info["id"]: game_info for game_info in games}
        info = by_id.get("100-vulkan-abcdef", {})
        check(info.get("app") == "vkcube" and info.get("api") == "vulkan" and info.get("effects") is True, "state: %r" % info)
        check(info.get("preset") == "warm" and info.get("presets") == ["warm", "Cold One"], "presets: %r" % info)
        check(info.get("chain") == ["cas", "smaa"] and info.get("split") is False and info.get("timings") is True, "rest: %r" % info)
        other = by_id.get("7-opengl-123456", {})
        check(other.get("app") == "Other" and other.get("effects") is False and other.get("presets") == [], "flatpak game: %r" % other)
        check(not os.path.exists(gone), "the folder of a game that is gone is removed")
        os.close(gone_lock)

        # commands: only known ones, to a game that runs; the game takes them and the backend waits for that
        check(asyncio.run(plugin.send("100-vulkan-abcdef", "rm -rf /")) is False, "unknown command refused")
        check(asyncio.run(plugin.send("100-vulkan-abcdef", "preset a\nreload")) is False, "line break refused")
        check(asyncio.run(plugin.send("nope", "toggle")) is False, "unknown game")
        check(os.listdir(os.path.join(game, "commands")) == [], "nothing was written for refused commands")

        stop = threading.Event()
        thread = threading.Thread(target=fake_game, args=(game, stop))
        thread.start()
        try:
            check(asyncio.run(plugin.send("100-vulkan-abcdef", "off")) is True, "off taken")
            after = {g["id"]: g for g in asyncio.run(plugin.status())}.get("100-vulkan-abcdef", {})
            check(after.get("effects") is False, "effects off after: %r" % after)
            check(asyncio.run(plugin.send("100-vulkan-abcdef", "preset Cold One")) is True, "preset by name taken")
            with open(os.path.join(game, "state")) as file:
                check("last=preset Cold One\n" in file.read(), "the game got the preset's name")
        finally:
            stop.set()
            thread.join()

        # a game that doesn't take it (paused): False after the wait, the command stays for it
        check(asyncio.run(plugin.send("7-opengl-123456", "toggle")) is False, "a game that doesn't draw")
        check(len([n for n in os.listdir(os.path.join(flatpak_game, "commands")) if not n.startswith(".")]) == 1,
              "the command waits in its folder")
        os.close(game_lock)
        os.close(flatpak_lock)
        check(asyncio.run(plugin.status()) == [], "no games after they ended")

    print("decky backend: %s" % ("ok" if failures == 0 else "%d failed" % failures))
    return failures == 0


def live(home, commands):
    plugin = load_backend(home).Plugin()
    games = asyncio.run(plugin.status())
    if not games:
        print("no games")
        return False
    ok = True
    for command in commands:
        ok = asyncio.run(plugin.send(games[0]["id"], command)) and ok
        games = asyncio.run(plugin.status())
        print(command + ": " + repr(games[0] if games else None))
    return ok


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--live":
        sys.exit(0 if live(sys.argv[2], sys.argv[3:]) else 1)
    sys.exit(0 if tests() else 1)
