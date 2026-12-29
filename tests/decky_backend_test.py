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
    """As vkPost does it: made under a name starting with "." with its lock taken, then renamed into place."""
    folder = os.path.join(root, name)
    staging = os.path.join(root, ".new-" + name)
    os.makedirs(os.path.join(staging, "commands"))
    with open(os.path.join(staging, "state"), "w") as file:
        file.write(state)
    lock_fd = os.open(os.path.join(staging, "lock"), os.O_RDWR | os.O_CREAT, 0o600)
    if locked:
        fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    os.rename(staging, folder)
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

        # the settings file of a game: a line per setting, the changed ones from the state; broken lines are skipped
        with open(os.path.join(game, "settings"), "w") as file:
            file.write("cas\tcasSharpness\tfloat\t1\t0.6\t0\t3\t0.05\tcasSharpness\t\t\n"
                       "smaa\tsmaaEdgeDetection\tchoice\t1\tluma\t0\t2\t1\tsmaaEdgeDetection\tluma|color|depth\t\n"
                       "Look\tLook.Tint\tfloat\t3\t1,0.5,0.25\t0\t1\t0.01\tTint\t\t\n"
                       "Look\tLook.On\tbool\t1\ton\t0\t1\t1\tOn\t\t\n"
                       "broken\tline\n"
                       "x\ty\tfloat\t2\t1\t0\t1\t0.1\tmismatch\t\t\n")
        with open(os.path.join(game, "state"), "a") as file:
            file.write("changed=casSharpness\n")
        info = {g["id"]: g for g in asyncio.run(plugin.status())}.get("100-vulkan-abcdef", {})
        settings = {s["key"]: s for s in info.get("settings", [])}
        check(set(settings) == {"casSharpness", "smaaEdgeDetection", "Look.Tint", "Look.On"}, "settings: %r" % sorted(settings))
        check(settings.get("casSharpness", {}).get("values") == [0.6] and settings["casSharpness"]["changed"] is True
              and settings["casSharpness"]["max"] == 3.0, "casSharpness: %r" % settings.get("casSharpness"))
        check(settings.get("smaaEdgeDetection", {}).get("choices") == ["luma", "color", "depth"], "choices: %r" % settings.get("smaaEdgeDetection"))
        check(settings.get("Look.Tint", {}).get("values") == [1.0, 0.5, 0.25] and settings["Look.Tint"]["components"] == 3, "vector")
        check(info.get("changed") == ["casSharpness"], "changed: %r" % info.get("changed"))
        for command in ("set casSharpness=0.7", "set Look.Tint=1,0.5,0", "set smaaEdgeDetection=color", "save", "reset"):
            check(backend.valid_command(command), "%s is allowed" % command)
        # the effects as the config lists them: not from an older vkPost, which can't add any
        check(info.get("listed") is None and info.get("paused") == [], "no list of an older vkPost: %r" % info)
        with open(os.path.join(game, "state"), "a") as file:
            file.write("listed=cas,look\npaused=smaa\n")
        info = {g["id"]: g for g in asyncio.run(plugin.status())}.get("100-vulkan-abcdef", {})
        check(info.get("listed") == ["cas", "look"] and info.get("paused") == ["smaa"], "listed and paused: %r" % info)
        for command in ("add cas", "remove cas", "add hud", "remove look/Technique@File.fx", "remove my-look_2"):
            check(backend.valid_command(command), "%s is allowed" % command)
        for command in ("add", "add ", "add a b", "remove a;b", "add $(reboot)", "add a\nreload", "remove " + "x" * 201):
            check(not backend.valid_command(command), "%r is refused" % command)
        for command in ("set casSharpness", "set =1", "set a=b c", "set a=1;reload", "set a=1\nreload", "set a=$(rm -rf /)"):
            check(not backend.valid_command(command), "%r is refused" % command)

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

    odd_folders()
    churn()
    print("decky backend: %s" % ("ok" if failures == 0 else "%d failed" % failures))
    return failures == 0


def odd_folders():
    """Folders that vkPost doesn't make: the backend skips them and never waits on them."""
    with tempfile.TemporaryDirectory() as home:
        plugin = load_backend(home).Plugin()
        root = os.path.join(home, ".cache", "vkPost", "control")
        os.makedirs(root)
        fifo_game, fifo_lock = make_game(root, "1-vulkan-aaaaaa", "")
        os.unlink(os.path.join(fifo_game, "state"))
        os.mkfifo(os.path.join(fifo_game, "state"))
        huge_game, huge_lock = make_game(root, "2-vulkan-bbbbbb", "app=" + "x" * 5000000 + "\npresets=" + "p," * 100000 + "\n")
        binary_game, binary_lock = make_game(root, "3-opengl-cccccc", "")
        with open(os.path.join(binary_game, "state"), "wb") as file:
            file.write(bytes(range(256)) * 20)
        fifo_lock_folder = os.path.join(root, "4-vulkan-dddddd")
        os.makedirs(fifo_lock_folder)
        os.mkfifo(os.path.join(fifo_lock_folder, "lock"))
        with open(os.path.join(root, "a-file"), "w") as file:
            file.write("x")
        os.makedirs(os.path.join(root, "no-lock"))

        start = time.monotonic()
        games = {game["id"]: game for game in asyncio.run(plugin.status())}
        check(time.monotonic() - start < 2, "status waited %.1f s" % (time.monotonic() - start))
        check("1-vulkan-aaaaaa" not in games, "a FIFO as state is skipped")
        huge = games.get("2-vulkan-bbbbbb", {})
        check(len(huge.get("app", "")) == 200 and len(huge.get("presets", [])) == 0, "a huge state is cut: %d" % len(huge.get("app", "")))
        check(set(games) == {"2-vulkan-bbbbbb", "3-opengl-cccccc"}, "games: %r" % sorted(games))
        check(os.path.isdir(os.path.join(root, "no-lock")) and os.path.exists(os.path.join(root, "a-file")),
              "what isn't a game's folder stays")
        start = time.monotonic()
        check(asyncio.run(plugin.send("1-vulkan-aaaaaa", "toggle")) is False, "no command waits on a FIFO")
        check(time.monotonic() - start < 3, "send waited %.1f s" % (time.monotonic() - start))
        for fd in (fifo_lock, huge_lock, binary_lock):
            os.close(fd)


def churn():
    """Games start and stop while the panel asks for their status and sends commands, as fast as it can."""
    with tempfile.TemporaryDirectory() as home:
        plugin = load_backend(home).Plugin()
        root = os.path.join(home, ".cache", "vkPost", "control")
        os.makedirs(root)
        stop = threading.Event()
        removed_while_running = []

        def game_life(number):
            round_number = 0
            while not stop.is_set():
                round_number += 1
                name = "%d-vulkan-%06d" % (number, round_number)
                folder, lock_fd = make_game(root, name, "app=Game%d\napi=vulkan\ncommands=0\n" % number)
                game_stop = threading.Event()
                thread = threading.Thread(target=fake_game, args=(folder, game_stop))
                thread.start()
                time.sleep(0.3 + (number % 4) * 0.1)
                if not os.path.isdir(folder):
                    removed_while_running.append(name)
                game_stop.set()
                thread.join()
                os.close(lock_fd)  # the game is gone: its folder stays until someone cleans up

        threads = [threading.Thread(target=game_life, args=(number,)) for number in range(1, 9)]
        for thread in threads:
            thread.start()

        async def panel():
            asked = taken = 0
            for index in range(80):
                games = await plugin.status()
                if games:
                    asked += 1
                    command = ["toggle", "on", "preset next", "split on", "timings off"][index % 5]
                    if await plugin.send(games[index % len(games)]["id"], command):
                        taken += 1
            print("decky backend churn: %d of %d commands taken" % (taken, asked))
            return asked, taken

        try:
            asked, taken = asyncio.run(panel())
        finally:
            stop.set()
            for thread in threads:
                thread.join()
        check(not removed_while_running, "folders of running games removed: %r" % removed_while_running[:3])
        check(asked > 60 and taken > asked // 2, "commands taken: %d of %d" % (taken, asked))
        check(asyncio.run(plugin.status()) == [] and os.listdir(root) == [], "all gone at the end: %r" % os.listdir(root)[:3])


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
