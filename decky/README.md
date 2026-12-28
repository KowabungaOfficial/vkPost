# vkPost for Decky Loader

A plugin for [Decky Loader](https://decky.xyz) on the Steam Deck (and other devices with Steam's Game Mode) that controls
vkPost's effects from the Quick Access menu, in the games that run with vkPost (`vkpost %command%` or
`ENABLE_VKPOST=1 %command%` in a game's launch options):

- effects on and off
- presets: the `[sections]` of the config, chosen from a list or the next one
- the before/after view and the GPU time of each effect
- a screenshot, and reloading the config
- the settings of the effects in use, with sliders, switches and lists: the built-in effects' options, the settings of
  ReShade shaders (with their ranges from the shader) and the parameters of RetroArch presets. They change while the game runs, "Save to the config" writes them
  into the config file, "Undo the changes" goes back to the config's values

It does what the `vkpost` command does (`vkpost toggle`, `vkpost preset next`, `vkpost status`, ...): each game with
vkPost has a folder in `~/.cache/vkPost/control` (or in a Flatpak app's cache folder) that takes commands and says what
the game shows. vkPost itself has to be installed too; the plugin only controls it.

## Install

The plugin is `vkPost-<version>-Decky-Plugin.zip` in vkPost's [releases](https://github.com/KowabungaOfficial/vkPost/releases)
(it isn't in Decky's plugin store). In Game Mode, open the Quick Access menu, Decky's tab, its settings (the gear), and
under General turn on Developer mode. Then in the Developer section either:

- "Install Plugin From URL", with the zip's link from the release:
  `https://github.com/KowabungaOfficial/vkPost/releases/download/v<version>/vkPost-<version>-Decky-Plugin.zip`, or
- "Install Plugin from ZIP file", after downloading the zip (in Desktop mode, for example).

## Build

`decky/build.sh` builds the zip (needs Node.js and pnpm), `tests/decky_backend_test.py` tests the backend without Decky.
