# vkPost for Decky Loader

A plugin for [Decky Loader](https://decky.xyz) on the Steam Deck (and other devices with Steam's Game Mode) that controls
vkPost's effects from the Quick Access menu, in the games that run with vkPost (`vkpost %command%` or
`ENABLE_VKPOST=1 %command%` in a game's launch options):

- effects on and off
- quick settings: sharpness, the frame rate limit, upscaling with its render scale, the performance mode (leaves out effects
  below a frame rate), and keeping the effects off the HUD
- adding effects to the game and taking them out
- presets: the `[sections]` of the config, chosen from a list or the next one
- the before/after view and the GPU time of each effect
- a screenshot, and reloading the config
- the settings of the effects in use, with sliders, switches and lists: the built-in effects' options, the settings of
  ReShade shaders (with their ranges from the shader) and the parameters of RetroArch presets. All of it changes while the
  game runs; "Save to the config" writes it into the config file, "Undo the changes" goes back to the config's values

It does what the `vkpost` command does (`vkpost toggle`, `vkpost preset next`, `vkpost status`, ...): each game with
vkPost has a folder in `~/.cache/vkPost/control` (or in a Flatpak app's cache folder) that takes commands and says what
the game shows. vkPost itself has to be installed too; the plugin only controls it.

## Install

The plugin isn't in Decky's plugin store. In Game Mode, open the Quick Access menu, Decky's tab, its settings (the gear), and
under General turn on Developer mode. Then in the Developer section, "Install Plugin From URL" with this address, which
always has the newest version (the same again updates it):

```
https://github.com/KowabungaOfficial/vkPost/releases/latest/download/vkPost-Decky-Plugin.zip
```

Or download that file, in Desktop mode for example, and use "Install Plugin from ZIP file".

## Build

`decky/build.sh` builds the zip (needs Node.js and pnpm), `tests/decky_backend_test.py` tests the backend without Decky.
