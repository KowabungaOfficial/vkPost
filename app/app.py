# vkPost's settings app: pick a game, choose its effects, save. What it reads and writes is in core.py, what it shows of the
# effects in options.json. GTK 4 and libadwaita 1.1 or newer.
#
# Part of vkPost, zlib license (see LICENSE).

import os
import subprocess
import sys
import time
import warnings

import core

APP_ID = "io.github.KowabungaOfficial.vkPost"
VERSION = "@version@"

MISSING = """vkPost's settings app needs GTK 4 and libadwaita for Python:

  Arch Linux       sudo pacman -S --needed python-gobject gtk4 libadwaita
  Fedora           sudo dnf install python3-gobject gtk4 libadwaita
  openSUSE         sudo zypper install python3-gobject typelib-1_0-Gtk-4_0 typelib-1_0-Adw-1
  Debian, Ubuntu   sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1

Without it: the settings menu in the game (the End key), or a text editor and ~/.config/vkPost/vkPost.conf."""


def tell_missing(reason):
    print(MISSING + "\n\n(" + str(reason) + ")", file=sys.stderr)
    # started from the desktop's menu: nobody sees the terminal
    if not sys.stderr.isatty():
        for command in (["kdialog", "--title", "vkPost", "--sorry", MISSING], ["zenity", "--error", "--no-markup", "--title=vkPost", "--text=" + MISSING],
                        ["notify-send", "vkPost", MISSING]):
            try:
                if subprocess.run(command, check=False).returncode == 0:
                    break
            except OSError:
                continue
    sys.exit(1)


def told(arguments):
    """The options that need no window: what to end with, or None."""
    if arguments and arguments[0] in ("--help", "-h"):
        print("usage: vkpost-settings [GAME]\n\nvkPost's settings: the effects of all games or of one game, saved into vkPost's config.")
        return 0
    if arguments and arguments[0] == "--version":
        print("vkPost settings " + VERSION)
        return 0
    if arguments and arguments[0].startswith("-"):
        print("vkpost-settings: unknown option " + arguments[0], file=sys.stderr)
        return 2
    return None


if __name__ == "__main__":
    code = told(sys.argv[1:])
    if code is not None:
        sys.exit(code)

try:
    import gi
    gi.require_version("Gtk", "4.0")
    gi.require_version("Adw", "1")
    from gi.repository import Adw, Gdk, Gio, GLib, Gtk, Pango
except (ImportError, ValueError) as missing:
    tell_missing(missing)

warnings.filterwarnings("ignore", category=DeprecationWarning)

# the red of vkPost's logo, and a lighter one for text on dark windows
CSS = """
@define-color accent_bg_color #a41e22;
@define-color accent_fg_color #ffffff;
.vkpost-command { font-family: monospace; }
.vkpost-value { min-width: 5.5em; }
.vkpost-order { min-height: 20px; min-width: 24px; padding: 0; }
.vkpost-unsaved { color: @accent_color; }
"""
CSS_LIGHT = "@define-color accent_color #a41e22;"
CSS_DARK = "@define-color accent_color #ec7274;"
# from GTK 4.16 on libadwaita reads variables
CSS_VARIABLES = ":root { --accent-bg-color: #a41e22; --accent-fg-color: #ffffff; --accent-color: %s; }"


def decimals(step):
    text = ("%.6f" % step).rstrip("0")
    return len(text.split(".")[1])


def clear(box):
    child = box.get_first_child()
    while child:
        following = child.get_next_sibling()
        box.remove(child)
        child = following


def icon_button(icon, tooltip, action):
    button = Gtk.Button(icon_name=icon, tooltip_text=tooltip, valign=Gtk.Align.CENTER)
    button.add_css_class("flat")
    button.connect("clicked", lambda _button: action())
    return button


def ago(seconds):
    days = int(time.time() - seconds) // 86400
    if days < 1 and time.localtime(seconds).tm_yday == time.localtime().tm_yday:
        return "today"
    if days < 2:
        return "yesterday"
    if days < 60:
        return "%d days ago" % days
    return time.strftime("%B %Y", time.localtime(seconds))


class OptionRow:
    """A row for an option: shows the value that counts, writes changes into the config, and takes them back."""

    def __init__(self, option, config, on_change, for_game):
        self.option = option
        self.config = config
        self.on_change = on_change
        self.updating = False
        kind = option["type"]
        if kind == "choice":
            self.widget = Adw.ComboRow(model=Gtk.StringList.new(option.get("names", option["choices"])))
        else:
            self.widget = Adw.ActionRow()
        self.widget.set_title(GLib.markup_escape_text(option["title"]))
        if option.get("about"):
            self.widget.set_subtitle(GLib.markup_escape_text(option["about"]))
        self.reset = icon_button("edit-undo-symbolic", "Back to the setting of all games" if for_game else "Back to vkPost's default", self.back)
        self.reset.set_visible(False)
        getattr(self, "build_" + {"int": "number", "float": "number"}.get(kind, kind))()
        self.widget.add_suffix(self.reset)
        self.refresh()

    def value(self):
        return core.to_python(self.option, self.config.get(self.option["key"]))

    def write(self, value):
        if self.updating:
            return
        self.config.set(self.option["key"], core.to_config(self.option, value))
        self.reset.set_visible(self.config.own(self.option["key"]) is not None)
        self.on_change()

    def back(self):
        self.config.unset(self.option["key"])
        self.refresh()
        self.on_change()

    def refresh(self):
        self.updating = True
        self.show(self.value())
        self.reset.set_visible(self.config.own(self.option["key"]) is not None)
        self.updating = False

    # a switch
    def build_bool(self):
        self.control = Gtk.Switch(valign=Gtk.Align.CENTER)
        self.control.connect("notify::active", lambda control, _property: self.write(control.get_active()))
        self.widget.add_suffix(self.control)
        self.widget.set_activatable_widget(self.control)
        self.show = self.control.set_active

    # a list
    def build_choice(self):
        choices = self.option["choices"]
        self.widget.connect("notify::selected", lambda row, _property: self.write(choices[row.get_selected()])
                            if row.get_selected() < len(choices) else None)
        self.show = lambda value: self.widget.set_selected(choices.index(value))

    # a slider with its value next to it, which can be typed too
    def build_number(self):
        option = self.option
        scale = 100 if option.get("percent") else 1
        low, step = option["min"] * scale, option["step"] * scale
        high, most = option["max"] * scale, option.get("slider", option["max"]) * scale
        self.adjustment = Gtk.Adjustment(lower=low, upper=most, step_increment=step, page_increment=step * 5)
        slider = Gtk.Scale(adjustment=self.adjustment, draw_value=False, valign=Gtk.Align.CENTER, width_request=190)
        slider.update_property([Gtk.AccessibleProperty.LABEL], [option["title"]])
        # the wheel scrolls the page, it doesn't change what happens to be under the pointer
        controllers = slider.observe_controllers()
        for controller in [controllers.get_item(i) for i in range(controllers.get_n_items())]:
            if isinstance(controller, Gtk.EventControllerScroll):
                slider.remove_controller(controller)
        entry = Gtk.Entry(valign=Gtk.Align.CENTER, width_chars=6, max_width_chars=8, xalign=1.0)
        entry.update_property([Gtk.AccessibleProperty.LABEL], [option["title"]])
        entry.add_css_class("vkpost-value")
        digits = decimals(step)

        def text_of(value):
            if value == 0 and option.get("zero"):
                return option["zero"]
            unit = "%" if option.get("percent") else " " + option["unit"] if option.get("unit") else ""
            if option["type"] == "float" and abs(round(value, digits) - value) > 1e-6:
                return "%.6g" % value + unit  # between two steps: 59.94
            return ("%.*f" % (digits, value)).rstrip("0").rstrip(".") + unit if digits else "%d%s" % (round(value), unit)

        def moved(_slider, _scroll, value):
            value = min(max(low + round((value - low) / step) * step, low), most)
            if abs(value - self.adjustment.get_value()) > step * 1e-6:
                self.adjustment.set_value(value)
                entry.set_text(text_of(value))
                self.write(value / scale)
            return True

        def typed(*_arguments):
            if self.updating:
                return
            text = entry.get_text().strip().replace(",", ".")
            number = text.split()[0].rstrip("%") if text else ""
            try:
                value = 0.0 if option.get("zero") and text == option["zero"] else float(number)
                if value != value:
                    raise ValueError
            except ValueError:
                self.refresh()
                return
            value = min(max(value, low), high)
            if text_of(value) != text_of(self.value() * scale):
                self.write(value / scale)
            self.refresh()

        slider.connect("change-value", moved)
        entry.connect("activate", typed)
        focus = Gtk.EventControllerFocus()
        focus.connect("leave", typed)
        entry.add_controller(focus)
        box = Gtk.Box(spacing=8)
        box.append(slider)
        box.append(entry)
        self.widget.add_suffix(box)

        def show(value):
            self.adjustment.set_value(value * scale)
            entry.set_text(text_of(value * scale))
        self.show = show

    # words
    def build_text(self):
        entry = Gtk.Entry(valign=Gtk.Align.CENTER, width_chars=22, placeholder_text="none")
        entry.update_property([Gtk.AccessibleProperty.LABEL], [self.option["title"]])
        entry.connect("changed", lambda _entry: self.write(entry.get_text().strip()))
        self.widget.add_suffix(entry)
        self.show = entry.set_text

    # a file
    def build_file(self):
        self.button = Gtk.Button(valign=Gtk.Align.CENTER)
        self.button.set_child(Gtk.Label(ellipsize=Pango.EllipsizeMode.MIDDLE, max_width_chars=26))
        self.button.connect("clicked", self.choose_file)
        self.widget.add_suffix(self.button)

        def show(value):
            self.button.get_child().set_label(os.path.basename(value) or "Choose a file")
            self.button.set_tooltip_text(value or None)
        self.show = show

    def choose_file(self, button):
        def chosen(path):
            self.write(path)
            self.refresh()
        choose_file(button.get_root(), self.option["title"], self.option.get("patterns", []), chosen)

    # a key: a click, then the key
    def build_key(self):
        self.button = Gtk.Button(valign=Gtk.Align.CENTER)
        self.button.connect("clicked", self.ask_key)
        self.widget.add_suffix(self.button)
        self.show = lambda value: self.button.set_label(value.replace("_L", "").replace("+", " + ") if value else "None")

    def ask_key(self, button):
        window = Adw.Window(transient_for=button.get_root(), modal=True, title=self.option["title"], default_width=360, resizable=False)
        page = Adw.StatusPage(title="Press a key", description="Hold Ctrl, Shift or Alt for a combination.\nBackspace for no key, Escape to go back.",
                              margin_top=12, margin_bottom=12)
        window.set_content(page)
        keys = Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE)

        def pressed(_controller, keyval, _code, state):
            name = Gdk.keyval_name(keyval) or ""
            if name.startswith(("Control_", "Shift_", "Alt_", "Super_", "Meta_", "ISO_")) or not name:
                return True
            if name == "Escape":
                window.close()
                return True
            held = [modifier for mask, modifier in ((Gdk.ModifierType.CONTROL_MASK, "Control_L"), (Gdk.ModifierType.SHIFT_MASK, "Shift_L"),
                                                    (Gdk.ModifierType.ALT_MASK, "Alt_L")) if state & mask]
            if name == "BackSpace" and not held:
                self.write("")
            else:
                self.write("+".join(held + [Gdk.keyval_name(Gdk.keyval_to_lower(keyval))]))
            self.refresh()
            window.close()
            return True
        keys.connect("key-pressed", pressed)
        window.add_controller(keys)
        window.present()


def choose_file(parent, title, patterns, chosen, accept="Choose"):
    dialog = Gtk.FileChooserNative(title=title, transient_for=parent, modal=True, action=Gtk.FileChooserAction.OPEN, accept_label=accept)
    if patterns:
        matching = Gtk.FileFilter()
        matching.set_name(", ".join(sorted({p.lower() for p in patterns})))
        for pattern in patterns:
            matching.add_pattern(pattern)
        dialog.add_filter(matching)
    # the dialog lives as long as something holds it
    parent.file_dialog = dialog

    def answered(_dialog, response):
        parent.file_dialog = None
        if response == Gtk.ResponseType.ACCEPT and dialog.get_file() and dialog.get_file().get_path():
            chosen(dialog.get_file().get_path())
    dialog.connect("response", answered)
    dialog.show()


def ask(parent, heading, body, answers, answered):
    """A question; answers: (id, label, appearance) with "suggested", "destructive" or "" for each, the first is Escape's."""
    if hasattr(Adw, "MessageDialog"):
        dialog = Adw.MessageDialog(transient_for=parent, heading=heading, body=body)
        for answer, label, appearance in answers:
            dialog.add_response(answer, label)
            if appearance:
                dialog.set_response_appearance(answer, getattr(Adw.ResponseAppearance, appearance.upper()))
        dialog.set_close_response(answers[0][0])
        dialog.connect("response", lambda _dialog, answer: answered(answer))
    else:
        dialog = Gtk.MessageDialog(transient_for=parent, modal=True, text=heading, secondary_text=body)
        for index, (_answer, label, appearance) in enumerate(answers):
            button = dialog.add_button(label, index)
            if appearance:
                button.add_css_class(appearance + "-action")

        def response(_dialog, index):
            dialog.destroy()
            answered(answers[index][0] if 0 <= index < len(answers) else answers[0][0])
        dialog.connect("response", response)
    dialog.present()


class AddEffectWindow(Adw.Window):
    """What can be added: the built-in effects, the ReShade shaders that are installed, or a file."""

    def __init__(self, parent, config, shaders, chosen):
        super().__init__(transient_for=parent, modal=True, title="Add an effect", default_width=560, default_height=620)
        self.chosen = chosen
        in_use = {name.lower() for name in config.effects()}
        header = Adw.HeaderBar()
        self.search = Gtk.SearchEntry(placeholder_text="Search effects and shaders", hexpand=True)
        header.set_title_widget(self.search)
        self.list = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE, valign=Gtk.Align.START)
        self.list.add_css_class("boxed-list")

        file_row = Adw.ActionRow(title="A file", subtitle="A ReShade shader (.fx) or preset (.ini), or a RetroArch preset (.slangp)", activatable=True)
        file_row.add_prefix(Gtk.Image(icon_name="document-open-symbolic"))
        file_row.connect("activated", lambda _row: choose_file(self, "Shader or preset", ["*.fx", "*.ini", "*.slangp"], self.pick_file))
        file_row.words = "file shader preset reshade retroarch"
        self.list.append(file_row)
        for effect in parent.metadata.effects:
            if effect["name"] in in_use:
                continue
            row = Adw.ActionRow(title=GLib.markup_escape_text(effect["title"]), subtitle=GLib.markup_escape_text(effect["about"]), activatable=True)
            row.words = " ".join((effect["title"], effect["about"], effect["name"])).lower()
            row.connect("activated", lambda _row, name=effect["name"]: self.pick(name, None))
            self.list.append(row)
        for name, path in shaders.items():
            row = Adw.ActionRow(title=GLib.markup_escape_text(name[:-3]), subtitle="ReShade shader", activatable=True)
            row.words = name.lower() + " reshade shader"
            row.connect("activated", lambda _row, shader=name: self.pick(None, shader))
            self.list.append(row)
        self.list.set_filter_func(lambda row: all(word in row.words for word in self.search.get_text().lower().split()))
        self.search.connect("search-changed", lambda _search: self.list.invalidate_filter())
        nothing = Gtk.Label(label="Nothing with that name", margin_top=24, margin_bottom=24)
        nothing.add_css_class("dim-label")
        self.list.set_placeholder(nothing)

        clamp = Adw.Clamp(child=self.list, maximum_size=520, margin_top=12, margin_bottom=18, margin_start=12, margin_end=12)
        scrolled = Gtk.ScrolledWindow(child=clamp, vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        box.append(header)
        box.append(scrolled)
        self.set_content(box)
        keys = Gtk.EventControllerKey()
        keys.connect("key-pressed", lambda _controller, keyval, _code, _state: keyval == Gdk.KEY_Escape and (self.close() or True))
        self.add_controller(keys)

    def pick(self, name, file):
        self.close()
        self.chosen(name, file)

    def pick_file(self, path):
        self.pick(None, path)


class Page(Gtk.Box):
    """The settings of all games, or of one."""

    def __init__(self, window, place, game):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=24, margin_top=24, margin_bottom=32, margin_start=12, margin_end=12)
        self.window = window
        self.place = place
        self.game = game
        self.config = core.game_config_file(place, game.app) if game else core.main_config_file(place)
        self.expanded = set()
        self.signature = self.file_signature()
        self.build()

    def file_signature(self):
        paths = [self.config.path, self.config.save_path, self.place.main_config()]
        return [(path, os.stat(path).st_mtime_ns) if path and os.path.exists(path) else None for path in paths]

    def reload(self):
        """Reads the files again (they changed, or the changes here are dropped)."""
        self.config = core.game_config_file(self.place, self.game.app) if self.game else core.main_config_file(self.place)
        self.signature = self.file_signature()
        self.build()

    def refresh_from_disk(self):
        if not self.config.changed and self.file_signature() != self.signature:
            self.reload()

    @property
    def title(self):
        return self.game.title if self.game else "All games"

    def changed(self):
        self.window.update_buttons()

    def build(self):
        clear(self)
        if self.game:
            self.append(self.build_game_group())
        else:
            self.append(self.build_start_group())
        self.effects_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.append(self.effects_box)
        self.build_effects()
        for group in self.window.metadata.groups:
            widget = Adw.PreferencesGroup(title=group["title"], description=group.get("about", ""))
            for option in group["options"]:
                widget.add(OptionRow(option, self.config, self.changed, self.game is not None).widget)
            if group["title"] == "In the game":
                self.add_preset_row(widget)
            self.append(widget)
        self.window.update_buttons()

    def add_preset_row(self, group):
        # the presets of the config (its [sections]), for the one a game starts with
        names = list(self.config.presets)
        if self.game:
            names += [name for name in core.read_options(core.read_text(self.place.main_config() or ""))[1] if name not in names]
        if not names:
            return
        option = {"key": "preset", "type": "choice", "title": "Preset at the start", "choices": [""] + [name.lower() for name in names],
                  "names": ["None"] + names, "default": "", "about": "A preset's settings win over the ones here"}
        row = OptionRow(option, self.config, self.changed, self.game is not None)
        # (names as they are written: vkPost tells upper and lower case apart)
        option["choices"] = [""] + names
        current = self.config.get("preset") or ""
        row.updating = True
        row.widget.set_selected(option["choices"].index(current) if current in option["choices"] else 0)
        row.updating = False
        row.value = lambda: self.config.get("preset") if self.config.get("preset") in names else ""
        group.add(row.widget)

    def build_start_group(self):
        group = Adw.PreferencesGroup()
        row = Adw.ActionRow(title="Start games with vkPost", subtitle="Steam: right click a game, Properties, Launch options")
        command = Gtk.Label(label="vkpost %command%", selectable=True)
        command.add_css_class("vkpost-command")
        row.add_suffix(command)
        row.add_suffix(icon_button("edit-copy-symbolic", "Copy", lambda: self.window.copy("vkpost %command%")))
        group.add(row)
        if self.config.path and self.config.path != self.config.save_path:
            group.add(Adw.ActionRow(title="These are the system's settings", subtitle="Saving makes a copy for you, which is used from then on"))
        return group

    def build_game_group(self):
        record = self.game.record
        about = []
        if self.game.running:
            about.append("Running now. What you save shows up in the game right away")
        elif self.game.last_time:
            about.append("Last started with vkPost " + ago(self.game.last_time))
        api = {"vulkan": "Vulkan", "opengl": "OpenGL"}.get(record.get("api", ""))
        if api:
            about.append(api + (", 32-bit" if record.get("bits") == "32" else ""))
        group = Adw.PreferencesGroup()
        own = os.path.isfile(self.config.save_path)
        row = Adw.ActionRow(title="Has settings of its own" if own else "Uses the settings of all games",
                            subtitle="What isn't changed here follows the settings of all games" if own
                            else "Change something here to give this game its own")
        if own:
            button = Gtk.Button(label="Use those of all games", valign=Gtk.Align.CENTER)
            button.connect("clicked", lambda _button: self.ask_remove())
            row.add_suffix(button)
        group.add(row)
        row = Adw.ActionRow(title=GLib.markup_escape_text(self.game.app), subtitle=GLib.markup_escape_text(". ".join(about) or "Not started with vkPost yet"))
        button = Gtk.Button(label="Check", valign=Gtk.Align.CENTER, tooltip_text="Does vkPost work in this game?")
        button.connect("clicked", lambda _button: self.window.show_doctor(self.game.app))
        row.add_suffix(button)
        group.add(row)
        return group

    def ask_remove(self):
        def answered(answer):
            if answer != "remove":
                return
            file = Gio.File.new_for_path(self.config.save_path)
            try:
                file.trash(None)
            except GLib.Error:
                # no trash on that file system: kept next to it
                os.replace(self.config.save_path, self.config.save_path + ".old")
            self.reload()
            self.window.update_games()
            self.window.toast("%s uses the settings of all games" % self.title)
        ask(self.window, "Drop the settings of %s?" % self.title, "The game uses the settings of all games again. Its file goes to the trash.",
            [("cancel", "Cancel", ""), ("remove", "Drop Them", "destructive")], answered)

    def build_effects(self):
        clear(self.effects_box)
        effects = self.config.effects()
        group = Adw.PreferencesGroup(title="Effects", description="Applied from top to bottom")
        button = Gtk.Button(valign=Gtk.Align.CENTER)
        content = Adw.ButtonContent(icon_name="list-add-symbolic", label="Add")
        button.set_child(content)
        button.add_css_class("flat")
        button.connect("clicked", lambda _button: self.add_effect())
        suffix = Gtk.Box(spacing=6)
        if self.config.own("effects") is not None:
            suffix.append(icon_button("edit-undo-symbolic", "Back to the effects of all games" if self.game else "Back to vkPost's default", self.reset_effects))
        suffix.append(button)
        if hasattr(group, "set_header_suffix"):
            group.set_header_suffix(suffix)
        else:
            row = Adw.ActionRow(title="Add an effect")
            row.add_suffix(suffix)
            group.add(row)
        names = self.config.names()
        for index, name in enumerate(effects):
            group.add(self.effect_row(index, name, len(effects), names))
        if not effects:
            group.add(Adw.ActionRow(title="No effects", subtitle="The game's picture stays as it is"))
        self.effects_box.append(group)

    def reset_effects(self):
        self.config.unset("effects")
        self.build_effects()
        self.changed()

    def effect_row(self, index, name, count, names):
        effect = self.window.metadata.effect(name, names)
        row = Adw.ExpanderRow()
        if effect:
            row.set_title(GLib.markup_escape_text(effect["title"]))
            row.set_subtitle(GLib.markup_escape_text(effect["about"]))
        else:
            file = names.get(name, "")
            row.set_title(GLib.markup_escape_text(name))
            row.set_subtitle(GLib.markup_escape_text(os.path.basename(file) if file else "Not found: there is no effect or shader with this name"))
        # the order at the start of the row, one arrow above the other
        up = icon_button("pan-up-symbolic", "Earlier", lambda: self.move(index, -1))
        down = icon_button("pan-down-symbolic", "Later", lambda: self.move(index, 1))
        up.set_sensitive(index > 0)
        down.set_sensitive(index + 1 < count)
        order = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.CENTER)
        for button in (up, down):
            button.add_css_class("vkpost-order")
            order.append(button)
        row.add_prefix(order)
        # add_suffix from libadwaita 1.4 on, add_action before
        (row.add_suffix if hasattr(row, "add_suffix") else row.add_action)(
            icon_button("user-trash-symbolic", "Remove", lambda: self.remove_effect(index)))
        if effect:
            for option in effect["options"]:
                row.add_row(OptionRow(option, self.config, self.changed, self.game is not None).widget)
        else:
            row.add_row(Adw.ActionRow(title="Its settings are in the menu in the game", subtitle="Press %s while playing" % (self.config.get("menuKey") or "End")))
        row.set_expanded(name in self.expanded)
        row.connect("notify::expanded", lambda expander, _property: (self.expanded.add if expander.get_expanded() else self.expanded.discard)(name))
        return row

    def set_effects(self, effects):
        self.config.set_effects(effects)
        self.build_effects()
        self.changed()

    def move(self, index, by):
        effects = self.config.effects()
        effects.insert(index + by, effects.pop(index))
        self.set_effects(effects)

    def remove_effect(self, index):
        effects = self.config.effects()
        del effects[index]
        self.set_effects(effects)

    def add_effect(self):
        def chosen(name, file):
            if name is None:
                names = self.config.names()
                # a shader that is set to a name already is used under it
                name = next((key for key, value in names.items() if value == file), None)
                if name is None:
                    name = core.effect_name_for(file, list(names) + list(self.window.metadata.by_name))
                    self.config.set(name, file)
            else:
                self.expanded.add(name)
            self.set_effects(core.insert_effect(self.config.effects(), name))
        shaders = core.installed_shaders([self.place], self.config.names())
        AddEffectWindow(self.window, self.config, shaders, chosen).present()

    def save(self):
        path = self.config.save()
        self.signature = self.file_signature()
        self.build()
        return path


class Window(Adw.ApplicationWindow):
    def __init__(self, application, wanted):
        super().__init__(application=application, title="vkPost", default_width=1000, default_height=720)
        self.metadata = core.Metadata()
        self.places = core.places()
        self.steam = core.steam_roots()
        self.added = []  # games added by hand that have no file yet
        self.pages = {}
        self.page = None

        self.games_list = Gtk.ListBox(selection_mode=Gtk.SelectionMode.SINGLE)
        self.games_list.add_css_class("navigation-sidebar")
        self.games_list.connect("row-selected", self.on_selected)
        sidebar_header = Adw.HeaderBar(show_end_title_buttons=False, title_widget=Adw.WindowTitle(title="vkPost", subtitle=""))
        sidebar_header.pack_end(icon_button("list-add-symbolic", "Add a game", self.ask_game))
        sidebar = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, width_request=270)
        sidebar.append(sidebar_header)
        sidebar.append(Gtk.ScrolledWindow(child=self.games_list, vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER))

        self.title_widget = Adw.WindowTitle(title="", subtitle="")
        header = Adw.HeaderBar(show_start_title_buttons=False, title_widget=self.title_widget)
        self.save_button = Gtk.Button(label="Save", tooltip_text="Save (Ctrl+S)")
        self.save_button.add_css_class("suggested-action")
        self.save_button.connect("clicked", lambda _button: self.save())
        self.undo_button = Gtk.Button(label="Undo Changes")
        self.undo_button.connect("clicked", lambda _button: self.undo())
        header.pack_end(self.save_button)
        header.pack_end(self.undo_button)
        self.scrolled = Gtk.ScrolledWindow(vexpand=True, hscrollbar_policy=Gtk.PolicyType.NEVER)
        self.toasts = Adw.ToastOverlay(child=self.scrolled, hexpand=True)
        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, hexpand=True)
        content.append(header)
        content.append(self.toasts)

        box = Gtk.Box()
        box.append(sidebar)
        box.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))
        box.append(content)
        self.set_content(box)

        keys = Gtk.ShortcutController(scope=Gtk.ShortcutScope.GLOBAL)
        keys.add_shortcut(Gtk.Shortcut(trigger=Gtk.ShortcutTrigger.parse_string("<Control>s"), action=Gtk.CallbackAction.new(lambda *_a: self.save() or True)))
        self.add_controller(keys)
        self.connect("close-request", self.on_close)
        self.connect("notify::is-active", lambda *_arguments: self.is_active() and self.update_games())
        self.update_games()
        self.select(wanted)

    def key_of(self, place, game):
        return (place.config_home, game.app.lower() if game else "")

    def update_games(self):
        """Reads the games again, keeps the one that is shown and the pages with changes."""
        current = self.key_of(self.page.place, self.page.game) if self.page else None
        games = core.find_games(self.places, self.steam)
        known = {self.key_of(game.place, game) for game in games}
        self.added = [game for game in self.added if self.key_of(game.place, game) not in known]
        games = self.added + games
        self.updating = True
        clear(self.games_list)
        for place in self.places:
            self.games_list.append(self.game_row(place, None))
        for game in games:
            self.games_list.append(self.game_row(game.place, game))
            page = self.pages.get(self.key_of(game.place, game))
            if page:
                page.game = game
        self.updating = False
        for page in self.pages.values():
            page.refresh_from_disk()
        if current:
            self.select_key(current)

    def game_row(self, place, game):
        row = Gtk.ListBoxRow()
        row.place, row.game = place, game
        box = Gtk.Box(spacing=12, margin_top=8, margin_bottom=8, margin_start=4, margin_end=4)
        icon = Gtk.Image(pixel_size=24)
        if game and game.icon:
            icon.set_from_file(game.icon)
        else:
            icon.set_from_icon_name("applications-games-symbolic" if game else "preferences-system-symbolic")
        box.append(icon)
        texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.CENTER, hexpand=True)
        texts.append(Gtk.Label(label=game.title if game else "All games", xalign=0, ellipsize=Pango.EllipsizeMode.END))
        about = []
        if game and game.running:
            about.append("Running")
        elif game and game.configured:
            about.append("Own settings")
        if place.name:
            about.append(place.name)
        if about:
            subtitle = Gtk.Label(label=", ".join(about), xalign=0, ellipsize=Pango.EllipsizeMode.END)
            subtitle.add_css_class("caption")
            subtitle.add_css_class("dim-label")
            texts.append(subtitle)
        box.append(texts)
        row.unsaved = Gtk.Image(icon_name="document-edit-symbolic", tooltip_text="Changes that aren't saved", visible=False)
        row.unsaved.add_css_class("vkpost-unsaved")
        box.append(row.unsaved)
        row.set_child(box)
        return row

    def rows(self):
        row = self.games_list.get_first_child()
        while row:
            if isinstance(row, Gtk.ListBoxRow):
                yield row
            row = row.get_next_sibling()

    def select_key(self, key):
        for row in self.rows():
            if self.key_of(row.place, row.game) == key:
                self.games_list.select_row(row)
                return True
        return False

    def select(self, wanted):
        """Shows the game of this name, or all games' settings."""
        for row in self.rows():
            if wanted and row.game and wanted.lower() in (row.game.app.lower(), row.game.title.lower()):
                self.games_list.select_row(row)
                return
        if wanted and core.valid_app_name(wanted):
            self.add_game(wanted)
            return
        self.games_list.select_row(self.games_list.get_first_child())

    def on_selected(self, _list, row):
        if row is None or self.updating:
            return
        key = self.key_of(row.place, row.game)
        if key not in self.pages:
            self.pages[key] = Page(self, row.place, row.game)
        page = self.pages[key]
        if page is self.page:
            return
        self.page = page
        self.scrolled.set_child(Adw.Clamp(child=page, maximum_size=760) if page.get_parent() is None else page.get_parent())
        self.scrolled.get_vadjustment().set_value(0)
        self.update_buttons()

    def update_buttons(self):
        if not self.page:
            return
        changed = self.page.config.changed
        self.save_button.set_sensitive(changed)
        self.undo_button.set_visible(changed)
        self.title_widget.set_title(self.page.title)
        self.title_widget.set_subtitle(self.page.place.name)
        for row in self.rows():
            page = self.pages.get(self.key_of(row.place, row.game))
            row.unsaved.set_visible(bool(page and page.config.changed))

    def toast(self, text):
        toast = Adw.Toast(title=GLib.markup_escape_text(text), timeout=4)
        self.toasts.add_toast(toast)

    def copy(self, text):
        self.get_clipboard().set(text)
        self.toast("Copied")

    def save_page(self, page):
        try:
            page.save()
        except OSError as error:
            ask(self, "Couldn't save", "%s: %s" % (page.config.save_path, error.strerror or error), [("ok", "OK", "")], lambda _answer: None)
            return False
        return True

    def save(self):
        page = self.page
        if not page or not page.config.changed or not self.save_page(page):
            return
        running = page.game.running if page.game else any(row.game and row.game.running for row in self.rows())
        self.toast("Saved, the running game has it now" if running else "Saved")
        self.update_games()

    def undo(self):
        self.page.reload()

    def on_close(self, _window):
        changed = [page for page in self.pages.values() if page.config.changed]
        if not changed:
            return False

        def answered(answer):
            if answer == "cancel":
                return
            if answer == "save" and not all([self.save_page(page) for page in changed]):
                return
            self.pages.clear()
            self.destroy()
        ask(self, "Save the changes?", "Changed: " + ", ".join(page.title for page in changed),
            [("cancel", "Cancel", ""), ("discard", "Discard", "destructive"), ("save", "Save", "suggested")], answered)
        return True

    def add_game(self, app):
        game = core.Game(self.places[0], app)
        self.added.insert(0, game)
        self.update_games()
        self.select_key(self.key_of(game.place, game))

    def ask_game(self):
        window = Adw.Window(transient_for=self, modal=True, title="Add a game", default_width=460)
        entry = Gtk.Entry(hexpand=True, valign=Gtk.Align.CENTER, placeholder_text="Cyberpunk2077")
        row = Adw.ActionRow(title="Program", subtitle="The name of its file, without .exe")
        row.add_suffix(entry)
        add = Gtk.Button(label="Add", sensitive=False)
        add.add_css_class("suggested-action")
        entry.connect("changed", lambda _entry: add.set_sensitive(core.valid_app_name(core.app_name_of(entry.get_text().strip()))))

        def done(*_arguments):
            app = core.app_name_of(entry.get_text().strip())
            if core.valid_app_name(app):
                window.close()
                if not self.select_key((self.places[0].config_home, app.lower())):
                    self.add_game(app)
        add.connect("clicked", done)
        entry.connect("activate", done)
        group = Adw.PreferencesGroup(description="Games that were started with vkPost are in the list by themselves.", margin_top=12, margin_bottom=18,
                                     margin_start=12, margin_end=12)
        group.add(row)
        file_row = Adw.ActionRow(title="Choose its file", activatable=True)
        file_row.add_prefix(Gtk.Image(icon_name="document-open-symbolic"))
        file_row.connect("activated", lambda _row: choose_file(window, "The game's program", [], lambda path: entry.set_text(core.app_name_of(path))))
        group.add(file_row)
        header = Adw.HeaderBar()
        header.pack_end(add)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        box.append(header)
        box.append(group)
        window.set_content(box)
        window.present()

    def show_doctor(self, app):
        """What `vkpost doctor` says about a game."""
        window = Adw.Window(transient_for=self, modal=True, title="Check: " + app, default_width=720, default_height=560)
        text = Gtk.TextView(editable=False, monospace=True, cursor_visible=False, wrap_mode=Gtk.WrapMode.WORD_CHAR, top_margin=12, bottom_margin=12,
                            left_margin=12, right_margin=12)
        text.get_buffer().set_text("Checking...")
        header = Adw.HeaderBar()
        report = Gtk.Button(label="Copy Report", tooltip_text="For a bug report, without your user name")
        header.pack_end(report)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        box.append(header)
        box.append(Gtk.ScrolledWindow(child=text, vexpand=True))
        window.set_content(box)
        window.present()

        def run(arguments, finished):
            launcher = os.environ.get("VKPOST_LAUNCHER", "vkpost")
            try:
                process = Gio.Subprocess.new([launcher, "doctor", app] + arguments, Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE)
            except GLib.Error as error:
                finished("vkpost doctor doesn't run: " + error.message)
                return

            def read(_process, result):
                try:
                    finished(process.communicate_utf8_finish(result)[1] or "")
                except GLib.Error as error:
                    finished("vkpost doctor doesn't run: " + error.message)
            process.communicate_utf8_async(None, None, read)
        run([], lambda output: text.get_buffer().set_text(output.strip()))
        report.connect("clicked", lambda _button: run(["--report"], self.copy_report))

    def copy_report(self, output):
        self.get_clipboard().set(output)
        self.toast("The report is copied")


class Application(Adw.Application):
    def __init__(self):
        super().__init__(application_id=os.environ.get("VKPOST_SETTINGS_ID", APP_ID), flags=Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.window = None
        self.provider = Gtk.CssProvider()

    def do_startup(self):
        Adw.Application.do_startup(self)
        style = Adw.StyleManager.get_default()
        style.connect("notify::dark", lambda *_arguments: self.load_css(style))
        self.load_css(style)
        Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), self.provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        Gtk.Window.set_default_icon_name(APP_ID)

    def load_css(self, style):
        css = CSS + (CSS_DARK if style.get_dark() else CSS_LIGHT)
        if (Gtk.get_major_version(), Gtk.get_minor_version()) >= (4, 16):
            css += CSS_VARIABLES % ("#ec7274" if style.get_dark() else "#a41e22")
        self.provider.load_from_data(css.encode() if Gtk.get_minor_version() < 9 else css, *([] if Gtk.get_minor_version() < 9 else [-1]))

    def do_command_line(self, command_line):
        arguments = command_line.get_arguments()[1:]
        wanted = arguments[0] if arguments else ""
        if self.window is None or not self.window.is_visible():
            self.window = Window(self, wanted)
        elif wanted:
            self.window.select(wanted)
        self.window.present()
        return 0


def main():
    if not Gtk.init_check():
        print("vkpost-settings: no display to open a window on", file=sys.stderr)
        return 1
    Adw.init()
    return Application().run(sys.argv)


if __name__ == "__main__":
    sys.exit(main())
