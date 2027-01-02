# vkPost's settings app, the part without a window: reads and writes vkPost's config files the way vkPost does (src/config.cpp)
# and finds the games it knows. app.py shows it.
#
# Part of vkPost, zlib license (see LICENSE).

import fcntl
import glob
import json
import os
import re
import tempfile

SYSCONFDIR = "/etc"
DATADIR = "/usr/share"


# ---- config text, as src/config.cpp reads and writes it

def parse_line(line):
    """(key, value, where a comment starts or None) of a line of a config; key is "" if the line sets nothing."""
    key, value, in_quotes, equals, comment = [], [], False, False, None
    for index, char in enumerate(line):
        if in_quotes:
            if char == '"':
                in_quotes = False
            else:
                (value if equals else key).append(char)
        elif char == "#":
            comment = index
            break
        elif char == '"':
            in_quotes = True
        elif char == "=" and not equals:
            equals = True
        elif char not in " \t\r":
            (value if equals else key).append(char)
    return ("".join(key) if equals else "", "".join(value), comment)


def section_of(line):
    """The name of the [section] a line starts, or None."""
    text = line.lstrip(" \t\r")
    if not text.startswith("["):
        return None
    close, hash_ = text.find("]"), text.find("#")
    if close < 0 or 0 <= hash_ < close:
        return None
    return "".join(text[1:close].split()) or None


def quoted(value):
    value = value.replace('"', "").replace("\n", "")
    return '"%s"' % value if not value or re.search(r"[ \t#=;]", value) else value


def read_options(text):
    """({option: value} outside of the presets, {preset: {option: value}}) of a config, later lines win."""
    options, presets, current = {}, {}, None
    for line in text.lstrip("\ufeff").split("\n"):
        name = section_of(line)
        if name is not None:
            current = presets.setdefault(name, {})
            continue
        if line.lstrip(" \t\r").startswith("["):
            continue
        key, value, _ = parse_line(line)
        if key and value:
            (options if current is None else current)[key] = value
    return options, presets


def set_options(text, values, section=""):
    """The text of a config with options set, everything else as it is: like setConfigOptionsInText of src/config.cpp."""
    lines = text.split("\n")
    if lines and not lines[-1]:
        lines.pop()
    crlf = bool(lines) and lines[0].endswith("\r")
    ranges, current, begin = [], "", 0
    for index in range(len(lines) + 1):
        header = section_of(lines[index]) if index < len(lines) else "\x01"
        if header is None:
            continue
        if current == section:
            ranges.append((begin, index))
        current, begin = header, index + 1

    def line_for(key, comment=""):
        return "%s = %s%s%s" % (key, quoted(values[key]), "  " + comment if comment else "", "\r" if crlf else "")

    left = list(values)
    done = set()
    for begin, end in ranges:
        for index in range(begin, end):
            key, _, comment = parse_line(lines[index])
            if key in values:
                lines[index] = line_for(key, lines[index][comment:].rstrip("\r") if comment is not None else "")
                done.add(key)
    # options that are only there commented out: the first such line
    for begin, end in ranges:
        for index in range(begin, end):
            stripped = lines[index].lstrip(" \t")
            if stripped.startswith("#"):
                key = parse_line(stripped[1:])[0]
                if key in values and key not in done and " " not in key:
                    lines[index] = line_for(key)
                    done.add(key)
    added = [line_for(key) for key in left if key not in done]
    if added:
        if not ranges:
            if lines and lines[-1] not in ("", "\r"):
                lines.append("\r" if crlf else "")
            lines.append("[%s]%s" % (section, "\r" if crlf else ""))
            lines += added
        else:
            begin, at = ranges[-1]
            while at > begin and lines[at - 1] in ("", "\r"):
                at -= 1
            lines[at:at] = added
    return "".join(line + "\n" for line in lines)


def remove_options(text, keys):
    """The text with the lines that set these options (outside of the presets) commented out."""
    result = []
    in_section = False
    for line in text.split("\n"):
        if section_of(line) is not None:
            in_section = True
        if not in_section and parse_line(line)[0] in keys:
            line = "#" + line
        result.append(line)
    return "\n".join(result)


# ---- effects

def split_effects(value):
    return [name for name in value.split(":") if name and name.lower() != "none"]


def join_effects(names):
    return ":".join(names) or "none"


# corrections for the screen or for eyes, which work on the HUD too and so come after hud
AFTER_HUD = {"colorblind", "autohdr", "hdrtonemap", "screenprofile", "oled"}


def insert_effect(names, name):
    """The effects with one more, where it belongs: before hud, which is for the ones before it (as vkPost's own menu)."""
    names = list(names)
    lower = [n.lower() for n in names]
    at = len(names)
    if name.lower() == "hud":
        while at > 0 and lower[at - 1] in AFTER_HUD:
            at -= 1
    elif name.lower() not in AFTER_HUD and "hud" in lower:
        at = lower.index("hud")
    names.insert(at, name)
    return names


def effect_name_for(path, taken):
    """A name for a shader or preset file in the config: its file name's letters and numbers, not one that is taken."""
    base = "".join(c for c in os.path.splitext(os.path.basename(path))[0].lower() if c.isascii() and c.isalnum()) or "shader"
    taken = {name.lower() for name in taken}
    if base in taken:
        base = "shader" + base
    name, number = base, 2
    while name in taken:
        name, number = "%s%d" % (base, number), number + 1
    return name


class Metadata:
    """The effects and options the app shows (options.json, whose ranges and defaults are vkPost's: a test compares them)."""

    def __init__(self, path=None):
        with open(path or os.path.join(os.path.dirname(os.path.abspath(__file__)), "options.json"), encoding="utf-8") as file:
            data = json.load(file)
        self.effects = data["effects"]
        self.groups = data["groups"]
        self.by_name = {effect["name"]: effect for effect in self.effects}
        self.options = {option["key"]: option for part in self.effects + self.groups for option in part["options"]}

    def effect(self, name, options):
        """The built-in effect a name of the effects means, or None: a name the config sets is the file it is set to."""
        return None if name in options else self.by_name.get(name.lower())


TRUE = {"true", "1", "on", "yes"}
FALSE = {"false", "0", "off", "no"}


def to_python(option, text):
    """The value of an option's text in the config, its default if it isn't one."""
    kind = option["type"]
    if text is None:
        return option["default"]
    if kind == "bool":
        return True if text.lower() in TRUE else False if text.lower() in FALSE else option["default"]
    if kind == "choice":
        return text.lower() if text.lower() in option["choices"] else option["default"]
    if kind in ("int", "float"):
        try:
            number = float(text)
        except ValueError:
            return option["default"]
        if number != number or number in (float("inf"), float("-inf")):
            return option["default"]
        return int(round(number)) if kind == "int" else number
    return text


def to_config(option, value):
    kind = option["type"]
    if kind == "bool":
        return "on" if value else "off"
    if kind == "int":
        return str(int(round(value)))
    if kind == "float":
        return "%.6g" % value
    return str(value)


# ---- files

def read_text(path):
    try:
        # newline="": the line ends stay as they are in the file
        with open(path, encoding="utf-8", errors="surrogateescape", newline="") as file:
            return file.read().lstrip("\ufeff")
    except OSError:
        return ""


def write_text(path, text):
    """Replaces a file in one go (a crash leaves the old or the new one); the file behind a link, not the link."""
    path = os.path.realpath(path)
    folder = os.path.dirname(path)
    os.makedirs(folder, exist_ok=True)
    data = text.encode("utf-8", errors="surrogateescape")
    if os.path.exists(path) and not os.access(folder, os.W_OK):
        with open(path, "wb") as file:
            file.write(data)
        return
    descriptor, temporary = tempfile.mkstemp(prefix=".vkpost-", dir=folder)
    try:
        with os.fdopen(descriptor, "wb") as file:
            file.write(data)
            file.flush()
            os.fsync(file.fileno())
        try:
            os.chmod(temporary, os.stat(path).st_mode & 0o777)
        except OSError:
            os.chmod(temporary, 0o644)
        os.replace(temporary, path)
    except BaseException:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


class Place:
    """Where a group of games has its config and what vkPost remembers of them: the user's folders, or a Flatpak app's."""

    def __init__(self, name, config_home, data_home, cache_home):
        self.name = name  # "" for the user's own
        self.config_home = config_home
        self.data_home = data_home
        self.cache_home = cache_home

    def main_config(self):
        """The config that is used, as vkPost searches it, or None: the user's own ones, then the system's."""
        for path in (os.path.join(self.config_home, "vkPost/vkPost.conf"),
                     os.path.join(self.data_home, "vkPost/vkPost.conf"),
                     os.path.join(self.config_home, "vkBasalt/vkBasalt.conf"),
                     os.path.join(self.data_home, "vkBasalt/vkBasalt.conf"),
                     os.path.join(SYSCONFDIR, "vkPost.conf"),
                     os.path.join(SYSCONFDIR, "vkPost/vkPost.conf"),
                     os.path.join(DATADIR, "vkPost/vkPost.conf"),
                     os.path.join(SYSCONFDIR, "vkBasalt.conf"),
                     os.path.join(SYSCONFDIR, "vkBasalt/vkBasalt.conf"),
                     os.path.join(DATADIR, "vkBasalt/vkBasalt.conf")):
            if os.path.isfile(path):
                return path
        return None

    def own_main_config(self):
        return os.path.join(self.config_home, "vkPost/vkPost.conf")

    def game_config(self, app):
        """The config of one game: the file that is there, in the game's letters or in lower case, else where one goes."""
        folder = os.path.join(self.config_home, "vkPost/apps")
        for name in (app, app.lower()):
            path = os.path.join(folder, name + ".conf")
            if os.path.isfile(path):
                return path
        return os.path.join(folder, app + ".conf")


class ConfigFile:
    """One config being edited: the file's text, what was changed since, and what it falls back to (the main config)."""

    def __init__(self, path, save_path=None, fallback=None):
        self.path = path  # what is read, None for no file yet
        self.save_path = save_path or path
        self.fallback = fallback or {}
        self.load()

    def load(self):
        self.text = read_text(self.path) if self.path else ""
        self.options, self.presets = read_options(self.text)
        self.changes = {}  # option: its new value, None to take it out

    @property
    def changed(self):
        return bool(self.changes)

    def own(self, key):
        """The value this file sets, or None."""
        return self.changes[key] if key in self.changes else self.options.get(key)

    def get(self, key):
        """The value that counts: this file's, else the main config's; None for vkPost's default."""
        value = self.own(key)
        return value if value is not None else self.fallback.get(key)

    def names(self):
        """All options that are set, with their values (a shader's name is one)."""
        merged = dict(self.fallback)
        merged.update(self.options)
        for key, value in self.changes.items():
            if value is None:
                merged.pop(key, None)
                if key in self.fallback:
                    merged[key] = self.fallback[key]
            else:
                merged[key] = value
        return merged

    def set(self, key, value):
        if value == self.options.get(key):
            self.changes.pop(key, None)
        else:
            self.changes[key] = value

    def unset(self, key):
        if key in self.options:
            self.changes[key] = None
        else:
            self.changes.pop(key, None)

    def effects(self):
        value = self.get("effects")
        return split_effects(value if value is not None else "cas")

    def set_effects(self, names):
        self.set("effects", join_effects(names))

    def result(self, text):
        removed = {key for key, value in self.changes.items() if value is None}
        if removed:
            text = remove_options(text, removed)
        values = {key: value for key, value in self.changes.items() if value is not None}
        return set_options(text, values) if values else text

    def save(self):
        """Writes the changes, into the file as it is now (it may have been edited meanwhile). Returns its path."""
        # an empty value can't be written: vkPost reads "key =" as nothing, which is what taking it out does
        for key, value in list(self.changes.items()):
            if value == "":
                self.changes[key] = None
        current = read_text(self.path) if self.path and os.path.isfile(self.path) else self.text if self.path else ""
        target = self.save_path
        # a config of the system's, or one that can't be written: a copy for the user, which is used from then on
        write_text(target, self.result(current))
        self.path = target
        self.load()
        return target


def main_config_file(place):
    used = place.main_config()
    own = place.own_main_config()
    if used and os.access(used, os.W_OK) and not used.startswith((SYSCONFDIR + "/", DATADIR + "/")):
        return ConfigFile(used)
    return ConfigFile(used, own)


def game_config_file(place, app):
    path = place.game_config(app)
    fallback = main_config_file(place).options
    return ConfigFile(path if os.path.isfile(path) else None, path, fallback)


# ---- games

def valid_app_name(name):
    return bool(name) and "/" not in name and "\n" not in name and name not in (".", "..") and not name.startswith(".") and len(name) <= 200


def app_name_of(path):
    """The name vkPost gives a program: its file's name, a Windows program's without .exe."""
    name = os.path.basename(path.rstrip("/"))
    return name[:-4] if name.lower().endswith(".exe") else name


def places(environ=None):
    environ = os.environ if environ is None else environ
    home = environ.get("HOME") or os.path.expanduser("~")
    result = [Place("", environ.get("XDG_CONFIG_HOME") or os.path.join(home, ".config"),
                    environ.get("XDG_DATA_HOME") or os.path.join(home, ".local/share"),
                    environ.get("XDG_CACHE_HOME") or os.path.join(home, ".cache"))]
    names = {"com.valvesoftware.Steam": "Steam (Flatpak)", "net.lutris.Lutris": "Lutris (Flatpak)",
             "com.heroicgameslauncher.hgl": "Heroic (Flatpak)", "com.usebottles.bottles": "Bottles (Flatpak)"}
    for folder in sorted(glob.glob(os.path.join(home, ".var/app/*"))):
        app = os.path.basename(folder)
        # only those vkPost ran in or that have a config of it
        if os.path.isdir(os.path.join(folder, "cache/vkPost")) or os.path.isdir(os.path.join(folder, "config/vkPost")):
            result.append(Place(names.get(app, app + " (Flatpak)"), os.path.join(folder, "config"), os.path.join(folder, "data"),
                                os.path.join(folder, "cache")))
    return result


def read_record(path):
    """What vkPost wrote about a game's last start (src/run_record.cpp): "key=value" lines."""
    record = {}
    for line in read_text(path)[:65536].split("\n"):
        key, equals, value = line.partition("=")
        if equals and key not in record:
            record[key] = value
    return record


def steam_roots(environ=None):
    environ = os.environ if environ is None else environ
    home = environ.get("HOME") or os.path.expanduser("~")
    roots = []
    for path in (".steam/steam", ".steam/root", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/data/Steam",
                 ".var/app/com.valvesoftware.Steam/.local/share/Steam", "snap/steam/common/.local/share/Steam"):
        real = os.path.realpath(os.path.join(home, path))
        if os.path.isdir(os.path.join(real, "steamapps")) and real not in roots:
            roots.append(real)
    return roots


def steam_names(roots):
    """{app id: name} of the installed Steam games."""
    names = {}
    for root in roots:
        libraries = [root] + re.findall(r'^\s*"path"\s*"(.*)"\s*$', read_text(os.path.join(root, "steamapps/libraryfolders.vdf")), re.M)
        for library in libraries:
            for manifest in glob.glob(os.path.join(glob.escape(library), "steamapps/appmanifest_*.acf")):
                name = re.search(r'^\s*"name"\s*"(.*)"\s*$', read_text(manifest), re.M)
                number = re.search(r"appmanifest_(\d+)\.acf$", manifest)
                if name and number:
                    names[number.group(1)] = name.group(1).replace('\\"', '"')
    return names


def steam_icon(roots, app_id):
    """The small square icon of a Steam game in Steam's own cache, or None."""
    if not app_id or not app_id.isdigit():
        return None
    for root in roots:
        cache = os.path.join(root, "appcache/librarycache")
        for path in [os.path.join(cache, app_id + "_icon.jpg")] + sorted(glob.glob(os.path.join(cache, app_id, "*.jpg"))):
            if (path.endswith("_icon.jpg") or re.fullmatch(r"[0-9a-f]{40}\.jpg", os.path.basename(path))) and os.path.isfile(path):
                return path
    return None


def running_apps(place):
    """The names of the games that run with vkPost now (src/remote_control.hpp: their folders' locks are held)."""
    running = set()
    for folder in glob.glob(os.path.join(glob.escape(place.cache_home), "vkPost/control/*")):
        try:
            descriptor = os.open(os.path.join(folder, "lock"), os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK | os.O_NOFOLLOW)
        except OSError:
            continue
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            running.add(read_record(os.path.join(folder, "state")).get("app", ""))
        finally:
            os.close(descriptor)
    running.discard("")
    return running


class Game:
    def __init__(self, place, app):
        self.place = place
        self.app = app
        self.title = app
        self.record = {}
        self.icon = None
        self.configured = False  # it has a config of its own
        self.running = False

    @property
    def last_time(self):
        try:
            return int(self.record.get("time", "0"))
        except ValueError:
            return 0


def find_games(all_places, roots=None):
    """The games vkPost ran in and the ones that have a config: the running ones first, then by when they last ran."""
    roots = steam_roots() if roots is None else roots
    names = steam_names(roots)
    games = []
    for place in all_places:
        found = {}
        for path in glob.glob(os.path.join(glob.escape(place.cache_home), "vkPost/games/*")):
            record = read_record(path)
            app = record.get("app", "")
            if valid_app_name(app):
                game = found.setdefault(app.lower(), Game(place, app))
                game.record = record
        for path in glob.glob(os.path.join(glob.escape(place.config_home), "vkPost/apps/*.conf")):
            app = os.path.basename(path)[:-len(".conf")]
            if valid_app_name(app):
                found.setdefault(app.lower(), Game(place, app)).configured = True
        running = {name.lower() for name in running_apps(place)}
        for key, game in found.items():
            steam = game.record.get("steam", "")
            game.title = names.get(steam, game.app)
            game.icon = steam_icon(roots, steam)
            game.running = key in running
            games.append(game)
    games.sort(key=lambda game: (not game.running, -game.last_time, game.title.lower()))
    return games


def installed_shaders(all_places, options):
    """{file name: path} of the ReShade shaders in the downloaded collections and in reshadeIncludePath."""
    folders = [os.path.join(place.data_home, "vkPost/shaders") for place in all_places]
    folders += [folder.removesuffix("/**") for folder in options.get("reshadeIncludePath", "").split(":") if folder]
    shaders = {}
    for folder in folders:
        for path in glob.iglob(os.path.join(glob.escape(os.path.expanduser(folder)), "**/*.fx"), recursive=True):
            shaders.setdefault(os.path.basename(path), path)
            if len(shaders) >= 2000:
                return shaders
    return dict(sorted(shaders.items(), key=lambda item: item[0].lower()))
