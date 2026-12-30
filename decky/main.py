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
import re
import shutil
import stat
import time

import decky

# what the panel may send; preset takes a name, split and timings on or off, set a setting of the game's settings file
COMMANDS = {"toggle", "on", "off", "screenshot", "reload", "split on", "split off", "timings on", "timings off",
            "preset next", "preset previous", "preset default", "save", "reset"}


def control_roots():
    home = decky.DECKY_USER_HOME
    roots = [os.path.join(home, ".cache", "vkPost", "control")]
    # games of Flatpak apps (Flatpak Steam) have their cache folder in the app's folder
    roots += sorted(glob.glob(os.path.join(home, ".var", "app", "*", "cache", "vkPost", "control")))
    return roots


# what is read of a state file (vkPost's are a few hundred bytes) and the most of one name or list shown
STATE_LIMIT = 64 * 1024
NAME_LIMIT = 200
LIST_LIMIT = 100

# the folders are the user's: never wait on a FIFO or follow a link there
OPEN_FLAGS = os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK | os.O_NOFOLLOW


def lock_free(path):
    try:
        fd = os.open(path, OPEN_FLAGS)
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


def read_file(folder, name, limit):
    try:
        fd = os.open(os.path.join(folder, name), OPEN_FLAGS)
    except OSError:
        return None
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            return None
        return os.read(fd, limit)
    except OSError:
        return None
    finally:
        os.close(fd)


# the settings of the effects in use (vkPost's settings file: a tab-separated line per setting), at most this many
SETTINGS_LIMIT = 200
SETTING_TYPES = {"float", "int", "bool", "choice"}


def read_settings(folder, changed):
    data = read_file(folder, "settings", STATE_LIMIT)
    if data is None:
        return []
    settings = []
    for line in data.decode("utf-8", errors="replace").splitlines():
        fields = line.split("\t")
        if len(fields) < 10 or fields[2] not in SETTING_TYPES:
            continue
        try:
            components = int(fields[3])
            values = [float(v) for v in fields[4].split(",")] if fields[2] in ("float", "int") else []
            low, high, step = float(fields[5]), float(fields[6]), float(fields[7])
        except ValueError:
            continue
        if not 1 <= components <= 4 or (values and len(values) != components):
            continue
        settings.append({
            "effect": fields[0][:NAME_LIMIT],
            "key": fields[1][:NAME_LIMIT],
            "type": fields[2],
            "components": components,
            "value": fields[4][:NAME_LIMIT],
            "values": values,
            "min": low,
            "max": high,
            "step": step,
            "label": fields[8][:NAME_LIMIT],
            "choices": [c[:NAME_LIMIT] for c in fields[9].split("|") if c][:LIST_LIMIT],
            "changed": fields[1] in changed,
        })
        if len(settings) >= SETTINGS_LIMIT:
            break
    return settings


def read_state(folder):
    data = read_file(folder, "state", STATE_LIMIT)
    if data is None:
        return None
    state = {}
    for line in data.decode("utf-8", errors="replace").splitlines():
        key, _, value = line.partition("=")
        if key:
            state[key] = value[:STATE_LIMIT]
    return state


def game_info(folder, state):
    def text(key):
        return state.get(key, "")[:NAME_LIMIT]

    def names(key):
        return [name[:NAME_LIMIT] for name in state.get(key, "").split(",") if name][:LIST_LIMIT]

    return {
        "id": os.path.basename(folder),
        "app": text("app"),
        "api": text("api"),
        "effects": state.get("effects") == "on",
        "preset": text("preset"),
        "presets": names("presets"),
        "chain": names("chain"),
        # the effects as the config lists them (a ReShade preset is one of them); None from a vkPost before 1.4.0, which
        # can't add or remove effects either
        "listed": names("listed") if "listed" in state else None,
        "paused": names("paused"),
        "split": state.get("split") == "on",
        "timings": state.get("timings") == "on",
        "version": text("version"),
        "changed": names("changed"),
        "settings": read_settings(folder, set(names("changed"))),
    }


def commands_done(folder):
    state = read_state(folder) or {}
    try:
        return int(state.get("commands", "0"))
    except ValueError:
        return 0


# an effect's name, as in the config: a built-in one, one the config sets, or one of a preset (look/Technique@File.fx)
EFFECT_NAME = re.compile(r"[A-Za-z0-9_.\-/@]{1,200}")
SETTING_KEY = re.compile(r"[A-Za-z0-9_.\-/@]{1,200}")
SETTING_VALUE = re.compile(r"[A-Za-z0-9_.,+\- ]{1,200}")


def valid_command(command):
    if command in COMMANDS:
        return True
    # set KEY=VALUE: a setting of the settings file, a number, numbers or a choice
    if command.startswith("set "):
        key, equals, value = command[len("set "):].partition("=")
        return bool(equals) and bool(SETTING_KEY.fullmatch(key)) and bool(SETTING_VALUE.fullmatch(value)) and " " not in value
    # add or remove EFFECT
    verb, _, effect = command.partition(" ")
    if verb in ("add", "remove"):
        return bool(EFFECT_NAME.fullmatch(effect))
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
