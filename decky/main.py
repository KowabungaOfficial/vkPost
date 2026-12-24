# vkPost's Decky plugin, the backend: finds the games that run with vkPost and gives them commands, the same way the
# `vkpost` command does (see src/remote_control.hpp in vkPost): each game has a folder in
# <cache folder>/vkPost/control/<pid>-<api>-<random>/ with
#   state      "key=value" lines: app, api, effects, preset, presets, chain, split, timings, commands
#   lock       locked while the game runs; a folder whose lock is free belongs to a game that is gone
#   commands/  one file per command, written under a name starting with "." and renamed
import asyncio
import fcntl
import glob
import os
import shutil
import time

import decky

# what the panel may send; preset takes a name, split and timings on or off
COMMANDS = {"toggle", "on", "off", "screenshot", "reload", "split on", "split off", "timings on", "timings off",
            "preset next", "preset previous", "preset default"}


def control_roots():
    home = decky.DECKY_USER_HOME
    roots = [os.path.join(home, ".cache", "vkPost", "control")]
    # games of Flatpak apps (Flatpak Steam) have their cache folder in the app's folder
    roots += sorted(glob.glob(os.path.join(home, ".var", "app", "*", "cache", "vkPost", "control")))
    return roots


def lock_free(path):
    try:
        fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC)
    except FileNotFoundError:
        return True
    except OSError:
        return False
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except OSError:
        return False
    finally:
        os.close(fd)


def live_folders():
    """The folders of the games that run; those of games that are gone are removed."""
    folders = []
    for root in control_roots():
        try:
            entries = sorted(os.listdir(root))
        except OSError:
            continue
        for entry in entries:
            folder = os.path.join(root, entry)
            lock = os.path.join(folder, "lock")
            if entry.startswith(".") or not os.path.isfile(lock):
                continue
            if lock_free(lock):
                shutil.rmtree(folder, ignore_errors=True)
                continue
            folders.append(folder)
    return folders


def read_state(folder):
    state = {}
    try:
        with open(os.path.join(folder, "state"), encoding="utf-8", errors="replace") as file:
            for line in file:
                key, _, value = line.rstrip("\n").partition("=")
                if key:
                    state[key] = value
    except OSError:
        return None
    return state


def game_info(folder, state):
    def names(key):
        return [name for name in state.get(key, "").split(",") if name]

    return {
        "id": os.path.basename(folder),
        "app": state.get("app", ""),
        "api": state.get("api", ""),
        "effects": state.get("effects") == "on",
        "preset": state.get("preset", ""),
        "presets": names("presets"),
        "chain": names("chain"),
        "split": state.get("split") == "on",
        "timings": state.get("timings") == "on",
        "version": state.get("version", ""),
    }


def commands_done(folder):
    state = read_state(folder) or {}
    try:
        return int(state.get("commands", "0"))
    except ValueError:
        return 0


def valid_command(command):
    if command in COMMANDS:
        return True
    # a preset by name, as the config has it ([name]: no line breaks, not too long)
    if command.startswith("preset ") and len(command) <= 200 and "\n" not in command and "\r" not in command:
        return bool(command[len("preset "):].strip())
    return False


def put_command(folder, command):
    """Puts the command into the game's folder; returns the number of commands it had done before, or None."""
    commands = os.path.join(folder, "commands")
    before = commands_done(folder)
    temporary = os.path.join(commands, ".decky-%d" % os.getpid())
    try:
        with open(temporary, "w", encoding="utf-8") as file:
            file.write(command + "\n")
        os.rename(temporary, os.path.join(commands, "%019d-decky" % time.time_ns()))
    except OSError:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        return None
    return before


class Plugin:
    async def status(self):
        """The games that run with vkPost and what they show."""
        games = []
        for folder in live_folders():
            state = read_state(folder)
            if state is not None:
                games.append(game_info(folder, state))
        return games

    async def send(self, game_id, command):
        """Gives one game (its id from status) a command; waits until it did it (2 s at most). True if it did."""
        if not valid_command(command):
            decky.logger.warning("not a vkPost command: %r", command)
            return False
        folder = next((f for f in live_folders() if os.path.basename(f) == game_id), None)
        if folder is None:
            return False
        before = put_command(folder, command)
        if before is None:
            return False
        for _ in range(40):
            if commands_done(folder) > before:
                return True
            await asyncio.sleep(0.05)
        return False

    async def _main(self):
        decky.logger.info("vkPost plugin: looking for games in %s", ", ".join(control_roots()))

    async def _unload(self):
        pass

    async def _uninstall(self):
        pass
