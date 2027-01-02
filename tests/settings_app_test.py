#!/usr/bin/env python3
# Tests of the settings app (app/): what it reads and writes, compared with vkPost's own code, and the window itself where
# GTK 4, libadwaita and a display are there.
#
# usage: tests/settings_app_test.py [build-dir] [--window]
#   build-dir: for vkpost-unit-tests (-Dtests=true), which knows vkPost's options and writes configs as vkPost does
#   --window: fail instead of skipping the window's tests when GTK or a display is missing

import fcntl
import os
import random
import shutil
import stat
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.join(HERE, "..", "app")
sys.dont_write_bytecode = True
sys.path.insert(0, APP)

import core  # noqa: E402

failures = []
checks = 0


def check(condition, what):
    global checks
    checks += 1
    if not condition:
        failures.append(what)
        print("FAIL  " + what)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as file:
        file.write(text)


def read(path):
    with open(path, encoding="utf-8", newline="") as file:
        return file.read()


def options_test(unit_tests):
    """options.json has vkPost's effects, options, ranges and defaults."""
    metadata = core.Metadata()
    lines = subprocess.run([unit_tests, "--options"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True, text=True).stdout.splitlines()
    effects, options = [], {}
    for line in lines:
        fields = line.split("\t")
        if fields[0] == "effect" and len(fields) == 2:
            effects.append(fields[1])
        elif len(fields) >= 10:
            options[fields[1]] = fields
    # screenprofile isn't added by hand: it is there with a screenProfile
    check(set(effects) - {"screenprofile"} == set(metadata.by_name), "the built-in effects: %s" % sorted(set(effects) ^ set(metadata.by_name)))
    # only for the picture on the screen now, in the game's menu
    missing = set(options) - set(metadata.options) - {"hdrCalibration"}
    check(not missing, "options that the app doesn't have: %s" % sorted(missing))
    for key, fields in options.items():
        option = metadata.options.get(key)
        if option is None:
            continue
        kind, value, low, high, step, choices = fields[2], fields[4], fields[5], fields[6], fields[7], fields[9]
        check(option["type"] == kind, "%s is a %s" % (key, kind))
        if kind in ("int", "float"):
            check((option["min"], option["max"], option["step"], option["default"]) == (float(low), float(high), float(step), float(value)),
                  "%s: %s to %s, step %s, default %s" % (key, low, high, step, value))
        elif kind == "bool":
            check(option["default"] == (value == "on"), "%s is %s by default" % (key, value))
        else:
            check(option["choices"] == choices.split("|") and option["default"] == value and len(option["names"]) == len(option["choices"]),
                  "%s: %s, default %s" % (key, choices, value))
    for effect in metadata.effects:
        for option in effect["options"]:
            check(option["key"] not in options or options[option["key"]][0] == effect["name"], "%s is of %s" % (option["key"], effect["name"]))
    # every option of the app is one that vkPost reads
    sources = "".join(read(os.path.join(HERE, "../src", name)) for name in os.listdir(os.path.join(HERE, "../src")) if name.endswith(".cpp"))
    for key in metadata.options:
        check('"%s"' % key in sources, "vkPost reads " + key)


def writing_test(unit_tests):
    """The app writes a config exactly as vkPost's menu does, for configs of all shapes."""
    def vkpost(text, section, values):
        return subprocess.run([unit_tests, "--set-options", section] + ["%s=%s" % pair for pair in values.items()], input=text.encode(),
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True).stdout.decode()

    pieces = ["effects = cas", "casSharpness = 0.4 # how sharp", "#lutDither = on", "  # lutDither = off", "", "[sharp]", "[ sharp ]", "[soft]", "[]", "[broken",
              "lutFile = \"/my luts/a#b.cube\"", "k=", "= 3", "casSharpness=1", "\tgrainSize\t=\t2\t", "# a comment = with words", "#casSharpness", "x = a = b",
              "\"quoted key\" = 1", "[a] # b", "#[sharp]"]
    generator = random.Random(1)
    cases = [("", "", {"casSharpness": "0.5"}), ("effects = cas\r\n", "new", {"lutFile": "/my luts/a.cube"}),
             ("[a]\nk = 1\n[b]\n[a]\nk = 2\n", "a", {"k": "5", "n": "1"}), ("x = 1\n[]\nk = 1\n", "", {"k": "5"})]
    for _ in range(300):
        end = generator.choice(["\n", "\n", "\r\n"])
        text = end.join(generator.choice(pieces) for _ in range(generator.randrange(12))) + generator.choice(["", end])
        keys = generator.sample(["casSharpness", "lutDither", "grainSize", "lutFile", "k", "x", "new"], generator.randrange(1, 4))
        cases.append((text, generator.choice(["", "", "", "sharp", "other"]),
                      {key: generator.choice(["0.6", "on", "/a b/c.cube", "a#b", "smaa:cas"]) for key in keys}))
    for text, section, values in cases:
        ours, theirs = core.set_options(text, values, section), vkpost(text, section, values)
        check(ours == theirs, "written differently: %r, [%s] %r: %r instead of %r" % (text, section, values, ours, theirs))
        read_back = core.read_options(ours)
        check(all((read_back[1].get(section, {}) if section else read_back[0]).get(key) == value for key, value in values.items()),
              "read back: %r" % ours)


def core_test():
    # reading: later lines win, presets apart, what isn't an option is left out
    options, presets = core.read_options("\ufeffeffects = cas:smaa # two\ncasSharpness=0.5\ncasSharpness = 0.6\nempty =\n[warm]\ncolorTemperature = 0.3\n[]\nx = 1\n")
    check(options == {"effects": "cas:smaa", "casSharpness": "0.6"} and presets == {"warm": {"colorTemperature": "0.3", "x": "1"}}, "reading: %r %r" % (options, presets))
    check(core.remove_options("a = 1\n b = 2 # c\n[s]\na = 3\n", {"a", "b"}) == "#a = 1\n# b = 2 # c\n[s]\na = 3\n", "taken out by a # in front")

    # effects: hud comes after what it is for, corrections for the screen after it
    check(core.insert_effect(["cas", "hud"], "grain") == ["cas", "grain", "hud"], "a new effect before hud")
    check(core.insert_effect(["cas", "colorblind"], "hud") == ["cas", "hud", "colorblind"], "hud before colorblind")
    check(core.insert_effect(["cas", "hud"], "oled") == ["cas", "hud", "oled"], "oled after hud")
    check(core.insert_effect(["cas", "hud"], "colorblind") == ["cas", "hud", "colorblind"], "colorblind after hud")
    check(core.insert_effect([], "cas") == ["cas"], "the first effect")
    check(core.split_effects("none") == [] and core.join_effects([]) == "none", "no effects")
    check(core.effect_name_for("/a/Film Grain 2.fx", ["cas"]) == "filmgrain2", "a shader's name")
    check(core.effect_name_for("/a/CAS.fx", ["cas"]) == "shadercas" and core.effect_name_for("X.fx", ["x", "shaderx"]) == "shaderx2", "names that are taken")

    # values: what isn't one is the default
    metadata = core.Metadata()
    sharpness, quality, luma = (metadata.options[key] for key in ("casSharpness", "cmaa2Quality", "casLumaOnly"))
    check(core.to_python(sharpness, "0.6") == 0.6 and core.to_python(sharpness, "nan") == 0.4 and core.to_python(sharpness, "0.5x") == 0.4, "numbers")
    check(core.to_python(quality, "ULTRA") == "ultra" and core.to_python(quality, "best") == "high", "choices")
    check(core.to_python(luma, "yes") is True and core.to_python(luma, "maybe") is False and core.to_config(luma, True) == "on", "switches")
    check(core.to_config(sharpness, 0.1 + 0.2) == "0.3", "no float noise")
    check(core.app_name_of("/games/Cyberpunk2077.exe") == "Cyberpunk2077" and core.app_name_of("/usr/bin/vkcube") == "vkcube", "a program's name")
    check(not any(core.valid_app_name(name) for name in ("", "..", "a/b", ".x", "a\nb")), "names that aren't a program's")

    with tempfile.TemporaryDirectory() as home:
        environ = {"HOME": home}
        config = os.path.join(home, ".config/vkPost/vkPost.conf")
        etc = os.path.join(home, "etc")
        core.SYSCONFDIR, core.DATADIR = etc, os.path.join(home, "usr/share")
        place = core.places(environ)[0]

        # nothing yet: saving makes the config
        page = core.main_config_file(place)
        check(page.effects() == ["cas"] and not page.changed, "cas without a config")
        page.set_effects(["smaa", "cas"])
        page.set("casSharpness", "0.8")
        check(page.changed and page.save() == config and read(config) == "effects = smaa:cas\ncasSharpness = 0.8\n", "the first save: %r" % read(config))
        check(not page.changed and page.get("casSharpness") == "0.8", "saved")
        os.unlink(config)

        # the system's config isn't written: the user gets a copy with the changes
        write(os.path.join(etc, "vkPost.conf"), "# the package's\neffects = cas\n#casSharpness = 0.4\n")
        page = core.main_config_file(place)
        page.set("casSharpness", "1")
        check(page.path != page.save_path, "a copy will be made")
        page.save()
        check(read(config) == "# the package's\neffects = cas\ncasSharpness = 1\n" and "#casSharpness" in read(os.path.join(etc, "vkPost.conf")), "the copy: %r" % read(config))

        # comments, order, presets and what was edited meanwhile stay; the mode of the file and a link too
        write(config, "# mine\neffects = cas   # sharper\ngrainSize = 2\n\n[warm]\ncasSharpness = 3\n")
        os.chmod(config, 0o600)
        real = os.path.join(home, "dotfiles/vkPost.conf")
        os.makedirs(os.path.dirname(real))
        shutil.move(config, real)
        os.symlink(real, config)
        page = core.main_config_file(place)
        page.set("casSharpness", "0.5")
        page.unset("grainSize")
        write(real, read(real).replace("# mine", "# mine, edited"))
        page.save()
        check(read(real) == "# mine, edited\neffects = cas  # sharper\ncasSharpness = 0.5\n#grainSize = 2\n\n[warm]\ncasSharpness = 3\n"
              or read(real) == "# mine, edited\neffects = cas   # sharper\n#grainSize = 2\ncasSharpness = 0.5\n\n[warm]\ncasSharpness = 3\n", "kept: %r" % read(real))
        check(os.path.islink(config) and stat.S_IMODE(os.stat(real).st_mode) == 0o600, "the link and the mode stay")
        check([name for name in os.listdir(os.path.dirname(real))] == ["vkPost.conf"], "no temporary files left")
        # back to what it was is no change
        page.set("casSharpness", "0.7")
        page.set("casSharpness", "0.5")
        check(not page.changed, "no change")

        # a game: its own file, with the main config behind it
        game = core.game_config_file(place, "Cyberpunk2077")
        check(game.get("casSharpness") == "0.5" and game.own("casSharpness") is None and game.effects() == ["cas"], "a game follows the main config")
        game.set("casSharpness", "1.2")
        game.set("splitKey", "")
        check(game.save().endswith("apps/Cyberpunk2077.conf") and read(game.path) == "casSharpness = 1.2\n", "a game's own file has what is different")
        check(core.game_config_file(place, "Cyberpunk2077").get("casSharpness") == "1.2", "and that counts")
        write(os.path.join(home, ".config/vkPost/apps/doom.conf"), "effects = none\n")
        check(core.game_config_file(place, "DOOM").effects() == [], "a game's file in lower case")
        game.unset("casSharpness")
        game.save()
        check(read(game.path) == "#casSharpness = 1.2\n" and game.get("casSharpness") == "0.5", "back to the main config's")

        # games: from vkPost's records and the configs, in a Flatpak too, with Steam's names; the running ones first
        now = int(time.time())
        write(os.path.join(home, ".cache/vkPost/games/Cyberpunk2077"), "app=Cyberpunk2077\napi=vulkan\ntime=%d\nsteam=1091500\n" % (now - 1000))
        write(os.path.join(home, ".cache/vkPost/games/old"), "app=old\ntime=5\n")
        write(os.path.join(home, ".cache/vkPost/games/broken"), "app=../../x\ntime=what\n")
        flatpak = os.path.join(home, ".var/app/com.valvesoftware.Steam")
        write(os.path.join(flatpak, "cache/vkPost/games/hl2_linux"), "app=hl2_linux\ntime=%d\n" % now)
        steam = os.path.join(home, ".local/share/Steam")
        write(os.path.join(steam, "steamapps/libraryfolders.vdf"), '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s/library [2]"\n\t}\n}\n' % home)
        write(os.path.join(home, "library [2]/steamapps/appmanifest_1091500.acf"), '"AppState"\n{\n\t"name"\t\t"Cyberpunk 2077"\n}\n')
        icon = os.path.join(steam, "appcache/librarycache/1091500/%s.jpg" % ("a" * 40))
        write(icon, "jpg")
        control = os.path.join(home, ".cache/vkPost/control/7-vulkan-abc")
        write(os.path.join(control, "state"), "app=old\n")
        write(os.path.join(control, "lock"), "")
        places = core.places(environ)
        check([p.name for p in places] == ["", "Steam (Flatpak)"], "places: %r" % [p.name for p in places])
        with open(os.path.join(control, "lock")) as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            games = core.find_games(places, core.steam_roots(environ))
        check([game.title for game in games] == ["old", "hl2_linux", "Cyberpunk 2077", "doom"], "games: %r" % [game.title for game in games])
        check(games[0].running and not games[1].running and games[2].icon == icon and games[2].configured and games[1].place.name == "Steam (Flatpak)", "what is known of them")
        check(not any(game.running for game in core.find_games(places, [])), "nothing runs once the lock is free")

        shader = os.path.join(home, ".local/share/vkPost/shaders/SweetFX/Shaders/Vibrance.fx")
        write(shader, "")
        write(os.path.join(home, "mine/Look.fx"), "")
        found = core.installed_shaders([place], {"reshadeIncludePath": os.path.join(home, "mine/**") + ":" + os.path.join(home, "none")})
        check(list(found) == ["Look.fx", "Vibrance.fx"] and found["Vibrance.fx"] == shader, "shaders: %r" % found)

        # a folder that can't be written says so, nothing is lost
        if os.getuid() != 0:
            folder = os.path.join(home, ".config/vkPost/apps")
            os.chmod(folder, 0o500)
            broken = core.game_config_file(place, "new")
            broken.set("casSharpness", "1")
            try:
                broken.save()
                check(False, "a folder that can't be written")
            except OSError:
                check(broken.changed, "the changes stay after a failed save")
            os.chmod(folder, 0o700)


def window_test():
    """The window with a few games: what its controls write."""
    with tempfile.TemporaryDirectory() as home:
        config = os.path.join(home, ".config/vkPost/vkPost.conf")
        write(config, "effects = cas:curves\ncurves = Curves.fx\ncasSharpness = 0.6\n\n[warm]\ncolorTemperature = 0.3\n")
        write(os.path.join(home, ".cache/vkPost/games/doom"), "app=doom\napi=vulkan\nbits=32\ntime=%d\n" % int(time.time()))
        write(os.path.join(home, ".local/share/vkPost/shaders/SweetFX/Shaders/Vibrance.fx"), "")
        os.environ["HOME"] = home
        for name in ("XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME"):
            os.environ.pop(name, None)
        import app
        from gi.repository import Adw, GLib, Gtk
        application = app.Application()
        application.register(None)
        window = app.Window(application, "")
        window.present()

        def settle(seconds=0.3):
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                while GLib.MainContext.default().iteration(False):
                    pass
                time.sleep(0.01)

        def widgets(parent, kind):
            child = parent.get_first_child()
            while child:
                if isinstance(child, kind):
                    yield child
                yield from widgets(child, kind)
                child = child.get_next_sibling()

        def row(title):
            return next((r for r in widgets(window.page, Adw.PreferencesRow) if r.get_title() == title), None)

        def button(parent, tooltip):
            return next((b for b in widgets(parent, Gtk.Button) if b.get_tooltip_text() == tooltip), None)
        settle()
        check(window.page.game is None and window.page.config.effects() == ["cas", "curves"], "the settings of all games first")
        check([r.game.app for r in window.rows() if r.game] == ["doom"], "the game is in the list")
        check(not window.save_button.get_sensitive(), "nothing to save")
        check(row("curves") is not None and row("curves").get_subtitle() == "Curves.fx" and row("Sharpening") is not None, "the effects are shown")
        check(row("Preset at the start") is not None, "the config's presets")

        # a slider, a number typed, a switch, a list
        slider = next(widgets(row("Sharpness"), Gtk.Scale))
        slider.emit("change-value", Gtk.ScrollType.JUMP, 0.8213)
        check(window.page.config.get("casSharpness") == "0.8" and window.save_button.get_sensitive(), "a slider: %r" % window.page.config.changes)
        entry = next(widgets(row("Frame rate limit"), Gtk.Entry))
        check(entry.get_text() == "No limit", "no limit: %r" % entry.get_text())
        entry.set_text("144")
        entry.emit("activate")
        check(window.page.config.get("fpsLimit") == "144" and entry.get_text() == "144 fps", "a number: %r %r" % (window.page.config.changes, entry.get_text()))
        entry.set_text("fast")
        entry.emit("activate")
        check(window.page.config.get("fpsLimit") == "144" and entry.get_text() == "144 fps", "what isn't a number is ignored")
        entry.set_text("59.94")
        entry.emit("activate")
        check(window.page.config.get("fpsLimit") == "59.94" and entry.get_text() == "59.94 fps", "a number between two steps: %r %r" % (window.page.config.changes, entry.get_text()))
        entry.set_text("144")
        entry.emit("activate")
        next(widgets(row("Brightness only"), Gtk.Switch)).set_active(True)
        row("Method").set_selected(1)
        check(window.page.config.get("casLumaOnly") == "on" and window.page.config.get("upscale") == "fsr", "a switch and a list")
        row("Preset at the start").set_selected(1)
        check(window.page.config.get("preset") == "warm", "the preset at the start")

        # effects: added where they belong, moved, taken out
        dialog = app.AddEffectWindow(window, window.page.config, {"Vibrance.fx": "x"}, lambda *arguments: None)
        check(sum(1 for _ in widgets(dialog.list, Adw.ActionRow)) == len(window.metadata.effects) - 1 + 2, "what can be added")
        dialog.search.set_text("shader vib")
        dialog.destroy()
        window.page.set_effects(core.insert_effect(window.page.config.effects(), "hud"))
        window.page.set_effects(core.insert_effect(window.page.config.effects(), "grain"))
        check(window.page.config.get("effects") == "cas:curves:grain:hud", "added: %r" % window.page.config.get("effects"))
        button(row("Film grain"), "Earlier").emit("clicked")
        button(row("curves"), "Remove").emit("clicked")
        check(window.page.config.get("effects") == "cas:grain:hud", "moved and removed: %r" % window.page.config.get("effects"))
        window.save()
        settle()
        check(read(config) == "effects = cas:grain:hud\ncurves = Curves.fx\ncasSharpness = 0.8\nfpsLimit = 144\ncasLumaOnly = on\nupscale = fsr\npreset = warm\n\n"
              "[warm]\ncolorTemperature = 0.3\n", "saved: %r" % read(config))
        check(not window.save_button.get_sensitive() and not window.page.config.changed, "nothing to save after it")

        # a game follows them until something is changed, and again after its settings are dropped
        window.select("doom")
        settle()
        check(window.page.title == "doom" and window.page.config.get("casSharpness") == "0.8", "the game follows the settings of all games")
        check(row("Uses the settings of all games") is not None, "and says so")
        reset = button(row("Sharpness"), "Back to the setting of all games")
        check(not reset.get_visible(), "nothing to take back")
        next(widgets(row("Sharpness"), Gtk.Scale)).emit("change-value", Gtk.ScrollType.JUMP, 1.5)
        check(reset.get_visible() and window.page.config.changed, "its own sharpness")
        marks = [r.game.app if r.game else "" for r in window.rows() if r.unsaved.get_visible()]
        check(marks == ["doom"], "the change is marked in the list: %r" % marks)
        window.save()
        settle()
        own = os.path.join(home, ".config/vkPost/apps/doom.conf")
        check(read(own) == "casSharpness = 1.5\n" and row("Has settings of its own") is not None, "a game's file")
        button(row("Sharpness"), "Back to the setting of all games").emit("clicked")
        check(window.page.config.get("casSharpness") == "0.8", "taken back")
        window.undo()
        check(window.page.config.get("casSharpness") == "1.5" and not window.page.config.changed, "undone")

        # edited outside of the app: shown, but not over changes
        write(own, "casSharpness = 2\n")
        window.update_games()
        check(window.page.config.get("casSharpness") == "2", "an edit from outside")
        next(widgets(row("Sharpness"), Gtk.Scale)).emit("change-value", Gtk.ScrollType.JUMP, 0.2)
        write(own, "casSharpness = 2.5\ngrainSize = 3\n")
        window.update_games()
        check(window.page.config.get("casSharpness") == "0.2", "the changes here stay")
        window.save()
        check(read(own) == "casSharpness = 0.2\ngrainSize = 3\n", "both: %r" % read(own))

        # a game that vkPost doesn't know yet, and one that asks before it closes with changes
        window.add_game("quake")
        settle()
        check(window.page.title == "quake" and not window.page.config.changed, "a game added by hand")
        window.page.set_effects([])
        check(window.on_close(window) is True, "asks before it closes")
        settle()
        window.save()
        check(read(os.path.join(home, ".config/vkPost/apps/quake.conf")) == "effects = none\n" and window.on_close(window) is False, "closes")
        window.destroy()
        settle(0.1)


def main():
    arguments = [a for a in sys.argv[1:] if a != "--window"]
    core_test()
    if arguments:
        unit_tests = os.path.join(arguments[0], "tests/vkpost-unit-tests")
        options_test(unit_tests)
        writing_test(unit_tests)
    try:
        import gi
        gi.require_version("Gtk", "4.0")
        gi.require_version("Adw", "1")
        from gi.repository import Gtk
        shown = Gtk.init_check()
    except (ImportError, ValueError):
        shown = False
    if shown:
        window_test()
    elif "--window" in sys.argv:
        check(False, "the window's tests need GTK 4, libadwaita, PyGObject and a display")
    else:
        print("SKIP  the window (needs GTK 4, libadwaita, PyGObject and a display)")
    print("settings app: %d checks, %d failed" % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
