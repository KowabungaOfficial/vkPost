# Changelog

## 1.7.0

OpenGL games get what only Vulkan and DirectX games had: upscaling, frame generation, black frames and the CRT beam. And there are sharper textures, protection for OLED screens, and a lower frame rate in the background.

### New
- **Upscaling in OpenGL games**: `upscale = fsr`, `nis`, `temporal`, `sharp`, `integer` and `bilinear`, started with `vkpost %command%`. Games made for Linux see a screen with fewer pixels, render at them by themselves, and vkPost upscales the picture, in fullscreen, borderless and in windows. Games for Windows: set the game to fullscreen at a lower resolution, and vkPost upscales it where Proton would stretch it, on X11 and in Proton's Wayland mode. The upscaler and its sharpness change while the game runs
- **Frame generation in OpenGL games**: `frameGeneration = on`, `3`, `4` and `adaptive`, also with upscaling and with the HUD kept sharp (`hud`)
- **Black frame insertion and the CRT beam simulator in OpenGL games** (`bfi`, `crtBeam`). vkPost turns vsync on for them, and the game's own setting comes back when they're turned off
- **Sharper textures**: `anisotropicFiltering = 2` to `16` for games that don't have it, so that roads, floors and walls stay sharp far away, and `textureLodBias`. In Vulkan, DirectX and OpenGL games, from the next start of the game on
- With `upscale = fsr`, `nis` or `temporal` textures are as sharp as at the full resolution by themselves. Before, they stayed those of the smaller picture
- **`oled`**, an effect against burn-in: what stands still for a while, like health bars, maps and scores, is slowly dimmed (`oledDimming`, `oledDelay`), and as bright as before as soon as it changes. `oledShow` shows in red what it dims
- **`fpsLimitBackground`**: another frame rate limit while another window is active, for less power and quiet fans. Off unless you set it. On X11, XWayland and native Wayland
- All of it is in the settings menu, the settings app and the config file

### Changed
- `upscale`, `frameGeneration`, `bfi` and `crtBeam` in your config for all games now apply to OpenGL games too. Set them to `off` in a [per-game config](https://github.com/KowabungaOfficial/vkPost#per-game-configs) where you don't want them

### Fixed
- Supersampling was still blurry in Proton's native Wayland mode with GE-Proton when MangoHud, OBS or another overlay was on ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80)). Proton scales the picture to the screen there, and vkPost didn't recognise it because of what the overlay adds, so it scaled the picture down a second time. vkPost sees it in every case now, and corrects itself should another version of Proton do it in a new way
- Supersampling with several screens: when a game changed its resolution, the other screens overlapped the game's for Windows. And with screens of different sizes vkPost could scale the picture by the wrong one's, with Protons that don't scale it themselves
- Supersampling: Proton's log said "Failed to initialize registry display settings" with every start
- OpenGL: a library that is loaded after vkPost's and hooks a function (some overlays and capture tools) could get its own function instead of the next one, and the game hung or crashed
- Vulkan: programs without a window got device extensions that only ones with a window can have, which the specification forbids
- A setting that works only from the next start of the game on says so in your language

### Tests
- `tests/run-gl-upscaling-tests.sh`: what an OpenGL game sees of its screen with upscaling, and that each of its pixels is where it belongs
- `tests/gl_frames_test.py`: every picture that an OpenGL program shows with generated and black frames and the CRT beam, and which vsync a driver is asked for
- `tests/run-texture-tests.sh`: which textures get sharper in Vulkan and OpenGL, and which stay as they are
- The OpenGL stress tests with extra frames, upscaling and all of them changed while the program runs; GE-Proton with upscaled OpenGL games
- Supersampling in GE-Proton with an overlay between the game and vkPost, and with a second screen of another size

### Packages
- The Gentoo overlay has the ebuild of 1.6.2

## 1.6.2

Every setting was tested in Vulkan and OpenGL programs: at the start, changed with the config and with `vkpost set` while the program runs, at its lowest and highest value, with values that are wrong, and in SDR, HDR10 and scRGB.

### New
- Settings that do nothing are told: a name that is nearly one of vkPost's (`casSharpnes`) or a value that a setting can't have (`casSharpness = 0,8`) shows a message in the game, with what was probably meant. `vkpost doctor` lists them, and `vkpost set` ends with an error
- Keys by the names people use, in any letter case: `Ctrl+F12`, `PageUp`, `Esc`, `Enter`, `Numpad1`, `home`. Before, only X11's names worked (`Control_L`, `Prior`, `Escape`), and any other name turned the key off
- `effects = Colourfulness` finds the `Colourfulness.fx` of `reshadeIncludePath` and of the downloaded shaders without a line for it

### Fixed
- Supersampling was blurry in Proton's native Wayland mode (`PROTON_ENABLE_WAYLAND=1`) with new versions of GE-Proton ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80)). They scale the game's picture to the screen themselves, and vkPost scaled it down a second time: the screen showed a picture with half of its own width and height, made larger again. In windows the picture could be missing, and a borderless game was taken for a small window
- `upscale` with `renderResolution` did nothing with these versions of GE-Proton in that mode. With `vkpost %command%` vkPost upscales the picture again, instead of Proton
- With `supersampling` and `upscale` both on, `supersampling` wins in Windows games as well, as it always did in games made for Linux
- Supersampling in Windows games: the monitor says now that it has the larger resolution too. Some games ask it, and go back to the resolution that it has ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80))
- `debandThreshold = 0` and `debandWeber = 0`, which the settings menu offers, filled the screen with garbage
- SMAA with `smaaEdgeDetection = depth` looked at the depth between the pixels: it missed edges and found others half a pixel beside them
- `~/` works in every path: `lutFile`, shader files, ReShade presets, `reshadeIncludePath` and `reshadeTexturePath`. Before, only in some
- A ReShade shader whose setting has the name of its effect (`effects = Vibrance` with `Vibrance = /path/Vibrance.fx`) got 0 for it and did nothing
- A value that isn't a number gave ReShade shaders and TAA a 0. Now their default is used. The values of TAA, CMAA2 and the HUD protection stay within their range, and the choices of a ReShade shader can be written by their names, as the menu shows them
- F10 was pressed, too, when the key of another action was Ctrl+F10. The same for controller buttons
- `presetKey = End`, the example of the config file, also opened the settings menu, whose key it is unless you set another one. A key that you choose for something is only that now
- In native Wayland games, keys written as capital letters and the digits of the number pad never worked, and letters not with a first keyboard layout without them
- A `vkpost set` of more than 512 characters was thrown away without a word
- `vkpost set supersampling=2560x1440` was refused, `vkpost set fpsLimit=59.94` set 60, and `crtBeamGamma` changed only with the next start of the game
- The settings menu showed 0.8 for `upscaleSharpness` with NIS and temporal upscaling, and 0.75 for `renderScale` with integer upscaling, which are 0.5 unless you set them. One step down from a value below the menu's range was a jump up
- `retroarchLibrary` set while the game runs is used. `performanceKeep` takes effects in any letter case, and `bypassApps` a Windows game also with `.exe`
- The config file named wrong defaults for CAS, FXAA and SMAA. It says now what its own values are and what applies without the line, and has `splitViewOnLaunch`, `screenshotAtFrame`, `timingsButton` and `reloadButton`

### Tests
- `tests/settings_test.py`: every setting of every effect, in Vulkan and OpenGL, at the start and live, many at once, and SMAA's depth settings. The effect tests do the same in HDR10 and scRGB
- `tests/controls_test.py`: keys, controller buttons (with a controller made for the test), messages, the before/after view, screenshots, reloading, the frame rate limit, the performance mode, presets, languages and which games are left alone
- `tests/check_settings.py`: each setting of the code is in the config file and the README, with its real default
- Supersampling in GE-Proton's Wayland mode with the settings that Proton's own script makes, with and without its scaling, and that no picture is scaled twice
- Games that are HDR themselves, with every effect, scaling, generated frames and HDR screenshots

### Packages
- The Gentoo overlay has the ebuild of 1.6.1

## 1.6.1

### Fixed
- Games that use your system's language: with a comma in numbers (German, French and many others) every built-in effect failed to load in OpenGL games, and saving from the menu could write `0,7` instead of `0.7`. In Turkish, TAA, CMAA2, frame generation, HUD protection, temporal upscaling and all ReShade effects failed, also in Windows games with Proton
- Supersampling was blurry, and `supersamplingSharpness` couldn't change that much: even `1.0` was softer than DSR without its smoothness. The default keeps fine detail now, and `1.0` is sharper than DSR ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80))
- Supersampling in OpenGL windows: a game that opens its window again right away, with the size it had, got one twice as large on the screen, also one that can't be resized. And a resolution that you choose in a game that opens a new window for it is taken as you chose it
- Supersampling: programs that check their new window's size in OpenGL before the first frame ended themselves, and a game with a `GLXWindow` of a window that it had used before was told that another one is current
- Crashes that vkPost didn't catch: when a thread's stack is used up, for example by an effect file that is nested thousands of levels deep. Those files are refused with an error now
- When vkPost gets no memory (32-bit games that use up theirs), the game goes on in every case. Before, it could end while vkPost started or noted something about the game's depth buffer, and the game's own call was lost
- On a full disk, saving from the menu could empty a config in a folder that can't be written, and half-written cache files were kept. A config that can't be read at that moment isn't replaced by one that only has the new values anymore
- A LUT or screen profile that is a named pipe or a device made the game wait for ever

### Tests
- Programs in German and Turkish; places in vkPost that get no memory; a used-up stack; a full disk
- Supersampling: a game that changes its window by chance, and a program that asks the X server about everything in every way, which has to see the same as on a screen that really is larger
- The sharpness of supersampling, compared with the plain average of the pixels

### Packages
- The Gentoo overlay has the ebuild of 1.6.0

## 1.6.0

### New
- Supersampling works in windows too, not only in fullscreen and borderless ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80))
- OpenGL games made for Linux: a window stays as large on the screen as the game makes it and is drawn with more pixels. Before, it was half as wide and high with `supersampling = 2`. Games that draw at a size of their own whatever they are told are found out: their window stays what it is, and the mouse fits
- Windows games: a window that can be resized gets larger for the game by itself, so that it has its usual size on the screen and more pixels. For one that can't, vkPost shows once which resolution to choose in the game, and the game's list has larger ones for windows as well
- A window doesn't grow with every start in games that save its size

### Fixed
- `supersamplingSharpness` did nothing in OpenGL games for Windows: Proton or the desktop scaled their picture down. vkPost does it with its own filter now, on X11 and in Proton's native Wayland mode, also in Direct3D games that run on OpenGL (`PROTON_USE_WINED3D=1`)
- OpenGL games for Windows that change the screen's brightness (gamma) lost every second line and column with supersampling on X11
- In Proton's native Wayland mode the desktop scaled the picture of windows and of resolutions between the screen's and the largest one. vkPost does it now

### Tests
- Windows with supersampling: an SDL game on X11, with sizes that are kept, saved, changed and ignored, and Direct3D and OpenGL programs in GE-Proton, on X11 and Wayland, 64 and 32-bit
- OpenGL programs for Windows with supersampling at 2 and 1.5, soft and sharp, and with a gamma ramp

### Packages
- The Gentoo overlay has the ebuild of 1.5.3

## 1.5.3

### New
- One command installs vkPost for Flatpak apps (Steam, Faugus Launcher, Heroic, Lutris and others) and sets them up, so `vkpost` works in them like everywhere else, without its long path: `vkpost %command%` in Steam, `vkpost` in the others ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80)). The same command updates it, and `--uninstall` removes all of it
- Flatpak launchers use your normal `~/.config/vkPost`, with the settings for single games, also Steam and Heroic, which couldn't read it before. An app with a config of its own keeps it
- Shaders from `vkpost shaders install` are found in Flatpak apps
- `vkpost doctor` says whether the command is set up in your Flatpak launchers

### Fixed
- The install command for Flatpak ended with an error when the same version was installed already

### Tests
- `tests/test-install-flatpak.sh`, run in CI: the command, the config and the settings for one game in Flatpak apps, a second run, settings of the user's own, and removing it

## 1.5.2

### New
- Supersampling in Windows games makes Proton's Windows desktop larger, so the game finds a screen with more pixels from its start ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80)). Most games render at the larger size by themselves then, also those that only have borderless windows, which couldn't be supersampled before. It works with several screens and with settings for a single game

### Fixed
- Games that don't allow a resolution larger than the desktop's went back to the old one after it was chosen: Life is Strange: True Colors and others made with Unreal Engine
- In Windows games on X11 and XWayland, supersampling at 2 or 4 cost as much as it should, but edges were as rough as without it: Proton takes single pixels of the larger picture and leaves out all others. vkPost scales the picture down with its own filter now, like in games made for Linux
- In Proton's native Wayland mode the desktop scaled the larger picture down. vkPost does it now, and the effects run on the screen's pixels
- `supersamplingSharpness` did nothing in Windows games. It works in Direct3D and Vulkan games now, also when it's changed while the game runs

### Tests
- Direct3D programs in GE-Proton that take the desktop's size, and lines as fine as their pixels, which must be an even gray on the screen, on X11 and Wayland, 64 and 32-bit
- What Wine writes about its desktop, with several screens, in the unit tests

### Packages
- The Gentoo overlay has the ebuild of 1.5.1

## 1.5.1

### Fixed
- Flatpak apps (Steam, Faugus Launcher, Heroic, Lutris) couldn't use the `vkpost` command: games ended with `No such file or directory: 'vkpost'`, and supersampling in Windows games and everything in OpenGL games were impossible ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80)). The Flatpak extension has the command and the OpenGL version now, 64 and 32-bit. In Flatpak apps it needs its full path, `/usr/lib/extensions/vulkan/vkPost/bin/vkpost`: in Steam's launch options with `%command%` after it, in Faugus Launcher under `Launch Arguments`
- Flatpak apps that can read your home folder, like Faugus Launcher, use your `~/.config/vkPost/vkPost.conf` when there is no config in the app's own folder, instead of the default settings

### Packages
- The Gentoo overlay has the ebuild of 1.5.0

## 1.5.0

### New
- Supersampling ([#80](https://github.com/KowabungaOfficial/vkPost/issues/80), like NVIDIA's DSR and AMD's VSR): `supersampling = 2` makes a game render at 3840x2160 for a 1920x1080 screen, and the picture is scaled down to it, for smooth edges and fine detail in older games with bad anti-aliasing. 1.25 to 4 times the width and height, or a resolution
  - Vulkan games made for Linux, on X11, XWayland and in native Wayland windows: vkPost scales the picture down itself, in linear light with a filter that leaves no halos (`supersamplingSharpness`), in SDR, HDR10 and scRGB. The effects run after it on the window's pixels, so they cost the same as before. It can be changed while the game runs
  - OpenGL games made for Linux, with `vkpost %command%`: the game sees a screen with more pixels and draws into a picture of that size, which vkPost scales down with the same filter. With GLX and EGL, OpenGL ES, old and multisampled contexts, on X11 and XWayland (games that would open a Wayland window use XWayland then), 64 and 32-bit, also on Zink. With SDL, GLFW, LWJGL 2 and 3 (the libraries of old and new versions of Minecraft), Allegro, SFML, freeglut, Irrlicht, Panda3D and OpenSceneGraph. The mouse is where it belongs and turns the player as far as before (not with LWJGL 2, where it gets faster), message boxes keep their size, overlays like MangoHud see the window's size, and after a crash in vkPost the game goes on at the larger size
  - Windows games (Direct3D, Vulkan and OpenGL) with Proton 10 or later and `vkpost %command%`: the larger resolution is in the game's own list of resolutions, and Proton scales it to the screen. On X11, XWayland and in Proton's native Wayland mode, 64 and 32-bit
  - In the settings menu, the settings app and `vkpost set`

### Fixed
- When vkPost turned itself off in a game with `upscale`, the game went on, but after the next resize its picture had the smaller size
- A game with `upscale` or Auto HDR ended when they couldn't be set up at the start (not enough graphics memory, for example). It goes on without them now, and vkPost says why
- Upscaling, Auto HDR and frame generation never came on in programs that only make a new swapchain when they get no image of the old one, for example when a native Wayland window went to fullscreen, or after a change in the menu (mpv, and everything else that uses libplacebo). At a low frame rate they also took longer than needed: it's a few seconds at most now
- Programs that look at the graphics cards without opening a window got an extension from vkPost that only goes with windows, which Vulkan's validation layers complain about

### Packages
- The Gentoo overlay has the ebuild of 1.4.0, with the settings app

### Tests
- Supersampling: the option and the list of resolutions in the unit tests, the filter in the effect tests, its swapchains in the stress tests, switched while a program runs and in resized Wayland windows, with Auto HDR and the depth buffer, and Direct3D 9, 11 and 12 programs in GE-Proton
- Supersampling in OpenGL games made for Linux: `tests/run-gl-supersampling-tests.sh`, with what the game sees, what the screen shows and where the mouse is, and the numbers for many screens and factors in the unit tests
- Programs that only make a new swapchain when they get no image of the old one, OpenGL programs that use X11 in other ways than SDL and GLFW, and Vulkan without windows
- Every Vulkan call of vkPost fails or crashes with `upscale` and supersampling, too, and what a resized window shows afterwards

## 1.4.0

### New
- A settings app, `vkpost-settings` ("vkPost" in the desktop's menu, or `vkpost gui`): pick a game, choose its effects, save. It lists the games that were started with vkPost, sets the built-in effects with sliders, adds ReShade shaders and presets and RetroArch presets, and has the frame rate limit, performance mode, upscaling, frame generation, screen and key settings, for all games or for one. A running game changes when it is saved. GTK 4 and libadwaita, from Ubuntu 22.04's to the newest; in all packages but the Flatpak extension
- The Steam Deck plugin has quick settings (sharpness, the frame rate limit, the performance mode, upscaling with its render scale, keeping the HUD clean) and adds and removes effects. Its file in the releases is `vkPost-Decky-Plugin.zip` now, without the version, so that one address always installs the newest one
- `vkpost add EFFECT...` and `vkpost remove EFFECT...` change the effects of a running game
- `vkpost doctor [GAME]` checks the installation (64 and 32-bit, the Vulkan layer, the OpenGL library, second installations, versions that don't match), the Vulkan loader and driver, the config's effects and their files, and the games: whether vkPost was loaded into one, when, with which effects, driver and errors, its last crash, and its Steam launch options. It says what to do about each problem. `vkpost doctor --report` makes the text for a bug report, without the user name
- Games leave a small record of their last start in `~/.cache/vkPost/games`, for the doctor (at most 100, only on this computer)
- The settings menu's keys and clicks don't reach the game anymore while the menu is open, on X11, XWayland and in native Wayland windows, in Vulkan and OpenGL games, native and with Proton and Wine; other keys and the desktop's shortcuts still work. The mouse has a pointer over the menu also when the game hides it. A controller that is used for the menu is vkPost's alone meanwhile. `menuBlocksGame = off` for the way it was. (On X11 not the mouse of a game that holds it itself)
- In native Wayland windows the mouse also works in the menu of a game that has locked it (the camera of a first-person game), with a pointer that vkPost draws, and the camera stays still meanwhile
- Forms for bug reports and ideas on GitHub
- The performance mode (`performanceTarget = 60`): below that frame rate the most expensive effects are left out, one after the other, by the GPU time they take, and come back when there's time for them. Effects for the colors (`color`, `lut`, `colorblind`, `screenprofile`, `hdrtonemap`, `autohdr`) and the ones of `performanceKeep` stay. Vulkan and OpenGL games
- Upscaling (`upscale`) in native Wayland windows, also when they are resized, and in Proton's native Wayland mode for games in fullscreen at a lower resolution than the screen's (`renderResolution`, and `outputResolution` with more than one screen)
- `hud`, which keeps the effects before it (sharpening, grain, CRT shaders) off the game's HUD: vkPost finds the HUD by what stays where it is while the scene moves. `hudShow = on` shows in red what it found, and with two clicks next to the settings menu an area is always HUD (`hudAreas`) or never (`hudExceptAreas`). Frame generation and `upscale = temporal` leave the HUD where it is too. Vulkan and OpenGL games, SDR and HDR
- Depth effects in games that clear the depth buffer before they draw the weapon, the HUD or a menu (`depthBeforeClear = on`, the default): the depth is copied right before that clear. Vulkan games with render passes and dynamic rendering, Direct3D 9 to 12 with DXVK and VKD3D-Proton, and OpenGL games

### Fixed
- Adding the first effect in the settings menu without a config took `cas` away, which is on by default
- Games could crash when they are quit: when one thread ends the program while another one still draws, and when the game destroys its Vulkan objects at the very end. vkPost finishes the frame it is at before the graphics driver takes itself apart, and its last screenshot, and only passes the game's picture on afterwards. It takes at most 2 seconds for that, in Wine and Proton at most a fifth of a second
- OpenGL games crashed when they closed their window system and started it again in a native Wayland window (a launcher window before the game, some changes of the video settings), or went on without effects
- `mangohud vkpost %command%` showed no effects in OpenGL games, and `vkpost mangohud %command%` no MangoHud in those that look OpenGL up themselves (SDL). Both work now, in any order, and MangoHud and other overlays are drawn over the effects
- `cmaa2` left edges out in pictures full of detail (leaves, grass, sharpened textures), and other ones in every frame, which flickered: its lists of edges had half the room of the original's
- vkPost could loop forever when the connection to a Wayland compositor breaks while input is waiting
- What a game writes to the terminal could end up in the middle of one of vkPost's log lines: each line is written in one piece now
- A quick tap of a menu key could get lost in native Wayland windows while the menu was open, and the keyboard's layout was read again (a few milliseconds) each time the compositor sent it, also when it hadn't changed
- The mouse in the settings menu pointed at the wrong row in native Wayland windows on screens with a scale (125%, 150%, 200%)
- ReShade shaders in Vulkan games (native and Direct3D), found by comparing every shader of ten collections with the OpenGL version, most of it as old as vkBasalt:
  - A technique that only prepares textures and never writes the picture (iMMERSE's Launchpad, SweetFX's Splitscreen, prod80's Luma Fade) made the game black
  - Without a depth buffer (`depthCapture = off`, or none found) a depth effect took the picture's red for the depth; it is 0 now, as in ReShade, and `bufready_depth` tells the shader whether there is one
  - A pass that draws only a part of the screen (Lilium's HDR and SDR analysis its texts) or writes only some channels left the rest from an older frame
  - Passes after the last one that writes the picture didn't see the result, which bloom and eye adaptation (MagicBloom) and everything else that keeps the last frame work with
- The values vkPost gives ReShade shaders:
  - They are written as what the shader declares them as. A shader with `float` for the frame count or a random number (SweetFX's ASCII, FXShaders' Pong) got next to 0 all the time, a `bool` frame count wasn't every other frame, and a value with more parts than the shader has room for wrote over the next one
  - `pingpong` ones went back and forth faster and faster the longer a game ran
  - `random` ones used the C library's `rand()`, which is the game's too, and were always 0 without a `max`
- A ReShade shader that asks for more mip levels than a texture of a small window can have made an invalid Vulkan image (and no texture in OpenGL)

### Tests
- `tests/picture_test.py`: every built-in effect, every shader of the ReShade collections and RetroArch presets on a picture, in a Vulkan and in an OpenGL program. The built-in ones do what they are for, and all of them the same in both
- `tests/settings_app_test.py`: the settings app has vkPost's options, ranges and defaults and writes configs exactly as vkPost does (300 random ones), and its window with GTK 4 and libadwaita of Ubuntu 22.04, Debian 12, Fedora, openSUSE and Arch
- `tests/run-doctor-tests.sh`, in CI
- `hud` on moving scenes with a HUD, with one that disappears and on still pictures, in SDR, HDR10 and scRGB, alone and before frame generation and temporal upscaling
- What a program gets with the settings menu open: native Vulkan and OpenGL programs, a Direct3D 11 program in Wine, and after a crash in vkPost
- `tests/run-wayland-menu-tests.sh`, in CI: the same in native Wayland windows, with programs of both kinds of listeners, a locked mouse, late reading, new input objects, two vkPosts in one process, scaled screens, a crash in vkPost, SDL with OpenGL, and in `tests/run-proton-wayland-tests.sh` a Direct3D 11 program in GE-Proton, 64 and 32-bit, also with raw input
- Programs that are quit while they draw, that destroy their Vulkan objects after `main()`, that fork a child, that start their window system again with OpenGL at another place in memory, and Direct3D programs in Wine that are quit while they draw, with a busy processor
- `cmaa2` smooths every edge of a picture full of them
- Another overlay next to vkPost in OpenGL programs, before and after it, in 24 combinations
- Upscaling in a native Wayland window with resizes, with programs that keep to their own size, and in GE-Proton's Wayland mode
- The performance mode with a simulated game (vsync, a slow processor, loading screens) and in Vulkan and OpenGL programs
- Programs that clear their depth in the middle of a frame, in eleven ways in Vulkan, in Direct3D 9, 11 and 12, and in OpenGL and OpenGL ES

## 1.3.1

### New
- When something fails or crashes inside vkPost, it turns itself off, writes a crash log and the game goes on without effects (`crashGuard = on`, the default). A Vulkan call of vkPost that fails is noticed where it happens, and a crash (SIGSEGV, SIGABRT and the like) in vkPost's own work, or in the driver while vkPost calls it, is caught. Vulkan and OpenGL games, native and with Proton and Wine, whose own use of these signals isn't touched
- The crash log, `~/.cache/vkPost/crash/<game>.log`: what vkPost was doing, where it crashed with the code on the stack, the GPU and driver, and vkPost's messages
- `vkpost --version`
- The README and the website have one command to copy for each system (Arch, Fedora, openSUSE, Debian and Ubuntu, the Steam Deck and other distributions, Flatpak, Nix, Gentoo) that always installs the newest release; no version to look up, no file to download by hand. The website has a Copy button next to each

### Fixed
- Every game crashed when it started in GE-Proton's native Wayland mode (`PROTON_ENABLE_WAYLAND=1`) with 1.3.0, 64 and 32-bit (#73): vkPost asked for the screens (for adaptive frame generation) on the game's own Wayland connection, the compositor then told the game's window about vkPost's screen objects, and Wine's Wayland driver crashed on them. vkPost asks for the screens on a connection of its own now, and only while adaptive frame generation is on; the clipboard is set up with the first screenshot that goes there
- vkPost went on after its own Vulkan calls failed, with objects that didn't exist, and crashed the game: with one failing call out of 76, 54 ended the game, now none do (tested with every call of eight effects, frame generation and the on-screen messages)
- Effects that couldn't be created halfway destroyed handles that were never set
- A frame that frame generation couldn't make left the game hanging when its window closed
- A screenshot that failed in an unexpected way (out of memory) ended the game
- A device or swapchain that the driver refuses because of what vkPost adds is created as the game asked for it, instead of failing
- The `vkpost` launcher ran a mistyped option or command as a game and ended with a confusing error of the shell: it says now that it doesn't know it (`vkpost: unknown option --versoin`). `vkpost --help` writes to the standard output and ends with 0
- `install.sh` and the install commands failed for the half hour after a release was published, while its files were still being built: they take the newest release that has its files
- The website's comparisons of sharpening, debanding and upscaling hardly showed a difference: a new scene with the same fine detail on both sides of the divider, sharpening with `casSharpness = 2.0` and `casAntiHalo = 0.5`, and debanding with a threshold above the size of the picture's bands
- The logo's white outlines were 3 pixels wide at every size (`non-scaling-stroke`), covering most of it as an icon and hardly there when large: they scale with it now
- The Gentoo commands on the website left out the keyword and the USE flags; the overlay goes to `/var/db/repos/vkpost` now, Portage's own place for them, instead of the home folder

### Tests
- `tests/run-proton-wayland-tests.sh`, in CI: Direct3D 9, 11 and 12 programs, 64 and 32-bit, in the real GE-Proton in its native Wayland mode, with effects, adaptive frame generation and a screenshot into the clipboard. It fails with 1.3.0
- `tests/run-crash-tests.sh`, in CI: with a test layer below vkPost, its Vulkan calls fail and crash one after the other, and the program has to go on. `tests/run-proton-wayland-tests.sh` does it in GE-Proton too, while another thread of the program has Windows exceptions all the time
- The native Wayland test checks that vkPost leaves the screens and the clipboard of the game's connection alone
- `tests/test-install-commands.sh` runs the README's install commands, as they are there, in containers of Arch, Fedora, openSUSE, Debian 12 and 13, Ubuntu 22.04 and 24.04 and Gentoo, with the Steam Deck installer and Flatpak, and all but Gentoo's a second time, as an update; `.github/workflows/install-commands.yml` does it for every change of them and every week, with Nix as well
- `tests/check-readme-links.sh` also checks that the install commands find the files of the release that is being made, have no version typed in, and are the same in the README and on the website
- A runtime test of the launcher's own options and its messages, in sh, dash and bash

## 1.3.0

### New
- The HDR calibration: in the settings menu under "vkPost", `hdrCalibration = peak` replaces the game with a test pattern (a square at `hdrScreenPeak` with smaller squares at the brightest signal in it, which disappear once `hdrScreenPeak` is what the screen shows) and `paperwhite` with a white page and gray bars at `hdrScreenPaperWhite`. Auto HDR (`autoHdrPeakBrightness`, `autoHdrPaperWhite`, its HDR metadata) and `hdrtonemap` (`hdrPeakBrightness`) use the screen's values unless they have their own; the menu says when they do. The pattern is never saved and goes away with the menu, frame generation and the frames in between pause while it is shown. HDR10 and scRGB swapchains (an HDR game, or Auto HDR)
- The screen's color profile for every game (`screenProfile`): an ICC profile of the matrix/shaper kind (v2 and v4, parametric and table curves, the `vcgt` calibration curves unless `screenProfileCurves = off`) or a 3D LUT (.cube), applied after the effects as a 3D LUT from sRGB into the screen's primaries and tone curve. Per monitor with `screenProfile.<monitor>` (X11 and XWayland, RandR's names), and again when the window moves to another monitor. SDR pictures in Vulkan and OpenGL games; `screenprofile` is also a built-in effect for a place of its own in the chain
- HDR screenshots as AVIF (`..._hdr.avif`, 12-bit 4:4:4 PQ in BT.2020 with the content light level), a fraction of an HDR PNG's size, with libavif 1.x when it is installed (loaded at run time; else, or with `screenshotHdrFormat = png`, the HDR PNG as before)
- Screenshots into the clipboard (`screenshotClipboard = on`): the PNG with the effects, on X11 (also XWayland, with the INCR protocol for large images) and in native Wayland windows (wl_data_device)
- The mouse in the settings menu: a click selects a row, a click on the selected row changes it like Right, a right click like Left, the wheel moves the selection, a click on the save line saves. X11 and XWayland (XInput 2 raw events for the wheel and short clicks, from vkPost's own X connection: libxcb, loaded at run time) and native Wayland (wl_pointer). Vulkan and OpenGL games
- The settings menu and the on-screen messages in Spanish, Portuguese, French, German and Italian, from LANG or `language = de`; the menu's font has Latin-1's letters now
- Presets to share: `vkpost presets export [NAME] [FILE]` writes a preset of the config as one file, with the options its effects use and the shader collections it needs, and without what belongs to the person and the computer (keys, folders, the screen); `vkpost presets import FILE|NAME [--as NAME] [--install-shaders]` adds one to the config as a `[section]` (replacing one of the name), says what it needs and downloads it; `vkpost presets list`
- Tested presets that come with vkPost, in `/usr/share/vkPost/presets`: sharpen, clean-aa, vivid, cinematic, old-games, colorblind-protanopia, colorblind-deuteranopia, colorblind-tritanopia, autohdr, performance and retro-crt (CRT-Royale)
- Temporal upscaling (`upscale = temporal`): each frame upscaled (Catmull-Rom) and combined with the frames before it, moved along the motion vkPost estimates and limited to the colors around it in the frame now (variance clipping in YCoCg, weighted by brightness), then sharpened with `upscaleSharpness`. It starts over after a pause. SDR, HDR10 and scRGB
- Frame generation at 3x and 4x (`frameGeneration = 3`, `4`): two or three generated frames between each two of the game's, each at its part of the way along the estimated motion, presented evenly spaced without vsync
- Adaptive frame generation (`frameGeneration = adaptive`, `frameGenerationMax`): 1x to 4x, picked once a second from the game's own frame time and the screen's refresh rate (RandR for the window's monitor on X11 and XWayland, the fastest screen on native Wayland, or `refreshRate`), with a margin against switching back and forth; another number of frames only builds the passes again, the swapchain stays
- A website (`site/`, published on GitHub Pages by `.github/workflows/pages.yml`): before/after comparisons of sharpening, anti-aliasing, debanding, color, a film look, the colorblind filters, CRT-Royale and upscaling, made with vkPost itself from drawn pictures (`site/tools/make-images.sh`: vkPost's screenshots with `screenshotOriginal`), what vkPost does and how to install it
- A Nix flake (`flake.nix`, `packaging/nix`): the `vkpost` package with the 32-bit layer on x86_64, `vkpost-32bit`, an overlay and a development shell; the layer's manifests have the libraries' full paths and the libraries find what they load at run time
- A Gentoo overlay with the ebuild `media-libs/vkpost` (`packaging/gentoo`), the release and `-9999`, for 64 and 32-bit games (`abi_x86_32`) and with the USE flags `wayland` and `opengl`
- COPR's "make srpm" build (`.copr/Makefile`, `packaging/rpm/build-srpm.sh`, versions between releases as `<version>^<date>.git<commit>`) and the source package for a Launchpad PPA (`packaging/ppa/build-source.sh`); `packaging/README.md` has the steps to set them up

### Fixed
- ReShade FX shaders whose macros expand to two of the next one ("#define M0 M1 M1" ... 40 lines, 2^40 tokens) made the compiler run forever and use memory without limit, the game hung while loading the effect; now it stops with an error after 100000 macro expansions or 16 MiB of expanded text (the big shader collections need fewer than 1000). Found by fuzzing, in ReShade 6.9.1 and 6.8 too
- Screen profiles: a broken ICC profile whose curve claimed 4 billion entries made vkPost ask for gigabytes of memory; the file's offsets are checked in 64 bits (they could wrap around in the 32-bit layer); a parametric curve that is no number and calibration formulas far outside 0 to 1 give a LUT of 0 to 1 instead of NaN pixels. Found by fuzzing
- The Wayland clipboard: an application that stopped reading a pasted screenshot before its end (a pipe closed early) killed the game with SIGPIPE
- The X11 clipboard: a screenshot copied just after another application took the clipboard takes it back, before vkPost could think it still had it and the copy was lost
- On-screen messages: a value with `%1` or `%2` in it (a folder's name) was filled in again; text with stray Latin-1 bytes (labels of shaders saved on Windows) is counted as the overlay draws it, one `?` per byte, so the menu's columns stay in line. Found by fuzzing
- `vkpost presets import`: a name with a new line, a tab or another control character is refused (it broke the config's `[section]` line), names with backslashes are found again when exporting or replacing
- The AUR package and the Arch packages depend on `libgcc` and `libstdc++`, which replaced Arch's `gcc-libs` (December 2026); the CI workflow can publish a release to the AUR again with a new pkgrel (`aur_pkgrel`)

### Changed
- `hdrPeakBrightness`, `autoHdrPeakBrightness` and `autoHdrPaperWhite` are commented out in the shipped vkPost.conf, so that the HDR calibration's values are used
- stb_image_resize2 2.53 (#64): smaller NEON code and swizzles rewritten; the same pixels as 2.52 for 8-bit sRGB, 8-bit linear and float images of every channel layout, checked byte for byte in SSE2, AVX and AVX2 builds

### Tests
- Unit tests for the HDR calibration's patterns and options (never from the config file, not saved, gone with the menu), the mouse on the menu (clicks, right clicks, the wheel, the save line, outside of the box), the translations (every one with the English text's placeholders and only Latin-1's letters, the language from LANG, UTF-8 lengths and wrapping) and screen profiles (ICC profiles made in the test: sRGB's changes nothing, the calibration curves, a wide gamut, LUT-based and broken files, the profile of a monitor), and AVIF screenshots read back (the AVIF brand)
- The runtime tests show the HDR calibration's patterns on the fake HDR10 screen with `vkpost set` and measure them, click in the menu with xdotool and turn the wheel, copy a screenshot into the X11 clipboard (xclip) and the Wayland one (wl-paste, under sway), use a .cube, an ICC profile with and without its calibration curves, a monitor's own profile and a broken one with vkcube, run every preset that comes with vkPost, and import, export and import again with `vkpost presets`
- The OpenGL tests use a screen profile alone, after other effects, and a missing one
- Effect tests for frame generation's frames at 1/3, 2/3, 1/4 and 3/4 of the way, and for temporal upscaling (a still image kept, noise steadied, moving content followed, HDR10 and scRGB highlights kept); `VKPOST_TEST_VERBOSE=1` prints the numbers of the checks that pass too
- The stress test program shows a picture from a file (`image FILE.ppm`), for the website's screenshots
- A fuzzer for the ICC profile reader (`tests/fuzz/fuzz_icc.cpp`, with a seed profile from `tests/fuzz/make_icc_seed.py`) runs in CI; the ReShade FX fuzzer has the expansion bomb in its corpus, the text fuzzer the translations' UTF-8 helpers and arguments; CI keeps the inputs of fuzzer timeouts, leaks and running out of memory, not only of crashes
- Unit tests for the macro expansion limit, broken ICC profiles, translation arguments with placeholders in them and Latin-1 bytes in menu text; runtime tests give the X11 clipboard to another application and take it back with the next screenshot, and paste a screenshot too big for a pipe's buffer on Wayland with readers that stop after 16 bytes (the game has to keep running)
- A packaging workflow builds the Nix package and loads its layer with Nix's vulkaninfo, builds and installs vkPost with the ebuild in a Gentoo container for 64 and 32-bit, rebuilds COPR's source rpm on Fedora 44 and installs it, and builds the PPA's source package into a .deb on Ubuntu 24.04 and installs it; the website's workflow checks that every picture and file of the page is there
- Stress tests for temporal upscaling (resizing, the HDR formats) and for 3x, 4x and adaptive frame generation (frames, resizing, several windows and threads, the overlay, with temporal upscaling and in the HDR formats), and runtime tests with vkcube for temporal upscaling, 4x and adaptive frame generation

## 1.2.0

### New
- HDR tone mapping for HDR games (`hdrtonemap`): highlights above `hdrPeakBrightness` (what the screen shows) are rolled off to it with the EETF of ITU-R BT.2390, on the brightest channel so that hues stay, and what is well below it stays as it is. `hdrGamePeak` (the brightest the game sends), `hdrBlackLevel` (raised blacks made black), `hdrSaturation` and `hdrBrightness`. HDR10 and scRGB games in Vulkan and OpenGL; SDR games are passed on
- HDR screenshots: frames of HDR games are also saved as an HDR PNG (`..._hdr.png`): 16-bit PQ in BT.2020 with the `cICP` chunk HDR viewers and browsers read and the content light level (`cLLi`). `screenshotHdr = off` saves only the SDR PNG
- A low latency mode (`maxFrameLatency`, 1 to 3) for Vulkan and OpenGL games: the game waits for the GPU to finish the frame of `maxFrameLatency - 1` frames ago before it starts the next one, instead of queuing frames. Changed at once
- Controller buttons for every key action: `toggleButton`, `menuButton`, `screenshotButton`, `splitButton`, `presetButton`, `reloadButton`, `timingsButton`, a combination like `Back+RB` on one controller, by Xbox or PlayStation names. The settings menu works with the D-pad, `LB`/`RB`, `Y` (default) and `Start` (save). Controllers are read from their input devices, also when plugged in while the game runs
- Shader hot reload: saving a ReShade shader or a file it includes, or a RetroArch preset, one of its shaders or a preset it references, rebuilds the effects while the game runs, also after a shader that didn't compile is fixed. `reloadOnShaderChange = off` turns it off; the log says which file changed
- The effect chain in the settings menu: below the settings, the effects in their order, moved up and down with Left/Right and removed with Backspace (`Y` on a controller), and a `+ add` row that adds a built-in effect or an installed ReShade shader (Left/Right pick, Enter or `Start` adds). The chain is built again at once and saved with the other settings
- `depthCapture` can be turned on and off while Vulkan games run (the settings menu under "vkPost", `vkpost set depthCapture=on`, the config), as in OpenGL games. The game's depth buffers are made readable from the start for that; `depthCaptureLive = off` leaves them alone unless `depthCapture = on` at the start
- Upscaling for Vulkan games (`upscale = fsr`, `nis`, `sharp`, `integer`, `bilinear`): the game is told that its window is `renderScale` (or `renderResolution`) of its size, renders at that size, and vkPost upscales its picture to the window, with FSR 1 (EASU and RCAS, `upscaleSharpness`), NVIDIA Image Scaling's upscaler (NIS SDK 1.0.3, with its sharpening), sharp bilinear, whole factors or bilinear. The effects run at the smaller size; Auto HDR, on-screen messages, the before/after view and screenshots work with it. On X11 and XWayland; on native Wayland vkPost says it can't
- Frame generation (`frameGeneration = on`): a frame between each two of the game's, from the motion vkPost estimates (TAA's block matching), presented before the game's frame, for twice the frames on screen. With vsync, or paced half a frame apart without
- Black frame insertion (`bfi = on`, `bfiFrames` 1 to 3) and a CRT beam simulator (`crtBeam = on`, `crtBeamFrames` 2 to 8, `crtBeamGamma`) for high refresh rate screens: vkPost presents the black frames or subframes itself, in swapchain images it acquires; the CRT beam simulator lights the picture in a band that moves down, keeping its brightness
- Upscaling and the extra frames are turned on and off while the game runs (also in the settings menu under "vkPost"): the game is asked to make its swapchain again, with a message that says why. Not for OpenGL games on Zink; DXVK and VKD3D-Proton games get a hint in the log (they render at the resolution set in the game)

### Changed
- A game that doesn't make a new swapchain when vkPost asks with VK_SUBOPTIMAL_KHR (vkcube does only when its window's size changed) is asked with VK_ERROR_OUT_OF_DATE_KHR from the third time, after about four seconds (Auto HDR, upscaling and the extra frames turned on or off)
- The depth buffer in Vulkan games is the scene's: vkPost follows the game's depth buffers, its render passes, framebuffers (also imageless ones), dynamic rendering (DXVK, VKD3D-Proton), barriers and submissions, and takes the depth buffer of the window's size (or, for games that render at a lower resolution, of its aspect ratio) that the render passes use the most in a frame, one whose depth they keep before one they discard. It took the first one of the window's size the game created before, which could be the UI's or another wrong one. A new one has to win 30 frames in a row before it replaces the one in use. The log says which one it took
- The depth buffer is given back to the game in the layout the game left it in (from its barriers and render passes, in the order of its submissions), not always as a depth attachment, which was wrong in games that read their depth buffer in shaders, use separate depth and stencil layouts or dynamic rendering. Effects that don't read depth don't touch it, and the depth buffer's changes of layout don't need the effects' commands recorded again
- Images vkPost makes readable are made so wherever the game states their usage: in imageless framebuffers and in `vkGetDeviceImageMemoryRequirements`, which VKD3D-Proton uses to place images in memory
- SDR screenshots of HDR games roll the highlights off towards the frame's brightest instead of clipping them at SDR white, and HDR10 frames are converted from BT.2020 to sRGB colors (they were taken as they were, and looked less saturated). On-screen messages in HDR10 games have the right primaries too

### Tests
- Unit tests for hot reload of shaders, includes and RetroArch presets, HDR screenshots (the roll-off, the HDR PNG's chunks and pixels read back), and controllers (names, combinations, the D-pad as a hat, analog triggers, key actions)
- Effect tests for `hdrtonemap` on HDR10, scRGB and SDR images: highlights fitted to the peak, what is below the knee kept, hues kept, raised blacks, saturation
- The runtime tests save a file a shader includes while vkcube runs and check that the picture changes, and run `hdrtonemap` and the low latency mode; the OpenGL and stress tests run them too, and the command floods set the new options
- A unit test for the settings menu's effect chain: adding, moving, removing, saving and the controller
- The stress tests run upscaling (every upscaler, the before/after view and screenshots, resizes, several swapchains and threads, every format, turned on and off, and a size the game already has, for which the swapchain is made once) on a surface with a fixed size from a test layer, and black frames, CRT subframes and frame generation (also with upscaling, every format, resizes, several swapchains, threads and switched while running) under the validation layers; the stress test program makes its swapchain again when vkPost asks
- Effect tests for frame generation: its frame is half way between two frames of moving content (not one of them, not the two blended), the frame itself first and after a pause, and still images in HDR10
- The runtime tests run every upscaler with vkcube (the screenshot has the window's size), Auto HDR with upscaling on the fake HDR10 screen, and the extra frames, turn them on and off with `vkpost set` while vkcube runs, and check that vkcube's depth buffer is the one taken
- A depth test program (`tests/depth_test.cpp`) renders depth like games do, with a UI's depth buffer created first and a shadow map used more often, and leaves it in different layouts: render passes, read-only after a barrier, dynamic rendering with separate depth layouts, depth and stencil, imageless framebuffers, a barrier in a secondary command buffer, command buffers recorded in another order than submitted, new depth buffers on a resize, and memory sized before the images exist. The stress tests run it under the validation layers (which check every layout vkPost assumes) and check that a screenshot shows the scene's depth, also when `depthCapture` is turned on and off while it runs. Unit tests for the choice of the depth buffer (also one that render passes only discard), its layouts and the 30 frames a new one has to win

## 1.1.0

### New
- Auto HDR for SDR games (`autohdr`): on an HDR screen, the game's window gets an HDR10 swapchain (or scRGB with `autoHdrFormat = scrgb`) and vkPost converts the game's SDR picture at the end of the effects. SDR white is shown at `autoHdrPaperWhite` (200 nits) and the brightest parts go up to `autoHdrPeakBrightness` (1000 nits), with `autoHdrHighlights` and `autoHdrGamma` for how. The HDR metadata is sent to the screen. Turned on or off while the game runs, the game is asked to create its swapchain again. A window that can't show HDR keeps SDR, with a message, and the other effects keep working. Vulkan games only. Screenshots are the SDR picture with the effects, before the conversion to HDR. A game that doesn't make its swapchain again at once is asked again every two seconds or so, and an HDR game gets "autohdr isn't needed" instead of an error about the screen
- Temporal anti-aliasing with motion estimation (`taa`), against shimmering in games without TAA of their own ([vkBasalt#90](https://github.com/DadSchoorse/vkBasalt/issues/90), [#47](https://github.com/DadSchoorse/vkBasalt/issues/47)). vkPost estimates the motion itself (a search on a smaller copy of the frame, refined at full size to a fraction of a pixel), takes old frames only where they match, and sharpens the result a little (`taaBlend`, `taaMotionEstimation`, `taaSharpen`). Works in HDR10 and scRGB too
- Intel's Conservative Morphological Anti-Aliasing 2.3 (`cmaa2`, [vkBasalt#202](https://github.com/DadSchoorse/vkBasalt/issues/202)): sharp anti-aliasing that handles thin lines and leaves text and textures alone, with `cmaa2Quality` (`low` to `ultra`) and `cmaa2ExtraSharpness`. `taa` and `cmaa2` are built into vkPost as ReShade effects, so they work in Vulkan and OpenGL games without any shaders installed
- Colorblind filters (`colorblind`): `colorblindMode = correct` shifts colors that can't be told apart into ones that can (daltonization), `simulate` shows the game as someone with the deficiency sees it. Protanopia, deuteranopia, tritanopia and achromatopsia (Machado 2009), with `colorblindStrength` for weaker forms. Works in HDR in linear light
- A frame rate limiter ([vkBasalt#36](https://github.com/DadSchoorse/vkBasalt/issues/36)): `fpsLimit = 60` for Vulkan and OpenGL games, per game, per preset, in the menu and with `vkpost set fpsLimit=40`, changed at once. `fpsLimitMethod = late` (smoothest frame times) or `early` (lowest input latency). It sleeps precisely and busy-waits only the last fraction of a millisecond. Each window has its own pace, so a program with two windows shows both at the limit
- Effects for the whole desktop ([vkBasalt#166](https://github.com/DadSchoorse/vkBasalt/issues/166)): `vkpost desktop on | off | status` puts `desktopEffects` (`color`, `colorblind` and `vignette`) with the config's settings on everything on the screen, with Hyprland's screen shader, a KWin effect (KDE Plasma 5 and 6), a GNOME Shell extension (GNOME 45 and newer) or picom on other X11 desktops. `desktop.KEY` options are for the desktop only. On KDE Plasma 6.2 and newer the effects go through KWin's color management (right colors with HDR and color profiles); GNOME 51's new shader effects (Cogl snippets) and the running GNOME version are supported; on Hyprland `vkpost desktop on` again always applies a changed config
- NVIDIA Image Scaling's sharpening (`nis`, NIS SDK 1.0.3): it sharpens along edges and leaves lone hard edges alone, so they don't ring. `nisSharpness` from 0.0 to 1.0
- `colorTint` (-1.0 green to 1.0 magenta) for `color`, next to the temperature
- `lutStrength` (0.0 to 1.0): how much of a LUT's look is used

### Changed
- `deband` uses the detection of Deband.fx 3.1 ([vkBasalt#225](https://github.com/DadSchoorse/vkBasalt/issues/225)): a pixel is smoothed only where the pixels around it differ by less than `debandThreshold` (steps of an 8-bit image) and by less than `debandWeber` of their brightness, so dark scenes keep their detail. It compares rings of pixels (`debandIterations`, 1 to 4) and dithers only the pixels it changed. The old options `debandAvgdiff`, `debandMaxdiff` and `debandMiddiff` aren't used anymore; vkPost says so once
- `rcas` has the lower limiter of the current FidelityFX SDK (2.4): a pixel darker than all of its neighbors (a thin dark line, a dark outline) isn't darkened further, which gave the first RCAS dark halos
- `fxaa` finds edges from the brightness of all three colors instead of green alone, so red and blue edges are smoothed too, and it keeps the image's alpha
- ReShade textures start cleared to zero in Vulkan and OpenGL games, as in ReShade
- The default config has the new effects' options, and the new deband options instead of the old ones

### Tests
- The effect tests check the new effects on SDR, HDR10 and scRGB images: colorblind corrections and simulations against the models, NIS on fine detail, deband on gradients and edges, TAA on still and moving images and noise (it must not drift), CMAA2 on thin lines, `lutStrength` and `colorTint`
- Auto HDR is tested with a test layer that gives an X server of 10 bits an HDR10 surface: the brightness of SDR white and highlights in nits, peak brightness, paper white, effects turned off, the before/after view, screenshots, and switching on and off while the game runs, with the validation layers
- The runtime and OpenGL tests run the new effects, and the frame limiter's timing in both methods
- The stress tests run TAA, CMAA2, NIS, colorblind and deband at sizes down to 1x1 and 3x700, in every format, with several swapchains, threads and devices, without a mutable format, with the before/after view and screenshots; the frame limiter from several threads and swapchains; Auto HDR on windows without HDR; reloads that switch between the new effects; and command floods with the new settings (also nonsense values)
- An Auto HDR stress run resizes its window down to 1x1 while the config switches between Auto HDR in HDR10 and scRGB, other effects, the before/after view and screenshots, under the validation layers
- `tests/run-desktop-tests.sh` checks `vkpost desktop` on Hyprland, KDE Plasma, GNOME (their shaders compile, their tools are called as they expect) and with a real picom on X11, also in CI

## 1.0.1

### Fixed
- Saving settings (the menu's Enter, `vkpost save`):
  - A preset that's in the config twice (`[warm]` ... `[cold]` ... `[warm]`) got the change only in its first part, and the second part's value still won. Both parts get it now, and a new option goes into the last part.
  - An empty `[]` line was taken as the start of the settings outside of the presets, which put the change where the config doesn't read it.
  - A config that is a link (kept with other dotfiles) was replaced by a file. The file the link points to gets the change now, and the link stays.
  - A config file that can be written, in a folder that can't, was copied to `~/.config/vkPost/vkPost.conf`. It's written in place now.
  - A config chosen with `VKPOST_CONFIG_FILE` that can't be written was copied to `~/.config/vkPost/vkPost.conf`, where it isn't used. It says it can't write it now.
- A setting set back to its value from before the change (Backspace on a default, Right and then Left) stayed marked as changed and was saved. Now it doesn't count as a change
- `vkpost set` checks a built-in effect's option also when that effect isn't in use, so `vkpost set casSharpness=nonsense` can't be saved into the config. Numbers with something after them (`0.5x`) aren't numbers there either, as in the config, and `vkpost set =1` says it has no key
- A save was in the log twice, once as "saved 1 settings"
- `vkpost settings` showed a game that was just closing as " (pid ):" with no settings

### Tests
- A fuzzer for the on-screen text and its markup, the menu with labels and tooltips from shaders, values typed in, and saving into config files (which has to read back what it wrote), also in CI
- The command floods of the stress tests send the settings commands too: the menu, `set` with values that fit, don't fit or aren't numbers, effects changed by `set`, `unset`, `reset` and `save` while the config reloads

## 1.0.0

### New
- vkPost looks like its logo: the on-screen messages, the settings menu and the before/after view are drawn in the logo's red and white, in boxes with rounded corners and a white outline. Messages start with the README's red arrow, the menu has a red header, the selected setting is on a red strip, effect names and changed settings are red, the keys are gray. The before/after view's divider is red with white edges, and its "vkPost" label is red. The Steam Deck plugin has the arrow as its icon and in its title, and the effect names in red; `vkpost status` and `vkpost settings` print the names in red on a terminal (not into files or programs, and not with `NO_COLOR`)
- A settings menu in the game ([vkBasalt#163](https://github.com/DadSchoorse/vkBasalt/issues/163), [#241](https://github.com/DadSchoorse/vkBasalt/issues/241), [#98](https://github.com/DadSchoorse/vkBasalt/issues/98)), opened with `menuKey` (`End` by default), in Vulkan and OpenGL games. It lists the settings of the effects in use, the built-in effects' options and the uniforms of ReShade shaders with their labels, ranges, steps, choices and tooltips from the shader:
  - Up/Down select a setting, PgUp/PgDn jump between effects, Left/Right change it (Shift: ten steps, repeating while held).
  - Backspace sets it back to its default, Enter saves the changed settings into the config file.
  - Only the changed effect is built again, in a few milliseconds.
  - Saving keeps the file's comments and order, uncomments a commented-out option, writes into the active preset's section and into the game's per-game config if it has one, and copies a config that can't be written (the system-wide one) to `~/.config/vkPost/vkPost.conf`.
- Settings changed from outside the game ([vkBasalt#201](https://github.com/DadSchoorse/vkBasalt/issues/201), [#226](https://github.com/DadSchoorse/vkBasalt/pull/226)):
  - `vkpost set KEY=VALUE...` changes any option while the game runs; a known setting's value is checked first.
  - `vkpost unset KEY...` and `vkpost reset` go back to the config's values, `vkpost save` writes the changes into the config file, and `vkpost menu` opens the menu.
  - `vkpost settings` lists the settings of the effects in use with their values and ranges; each game also writes them into `settings` in its control folder, for tools.
  - Changes stay until the game ends, also through reloads and preset switches.
- The Steam Deck plugin has sliders, switches and lists for the settings of the effects in use, with "Save to the config" and "Undo the changes"
- A ReShade shader's uniform can be set for that shader only: `<effect>.<uniform> = value` (`Vibrance.Vibrance = 0.3`). It wins over a ReShade preset's value and over `<uniform> = value`, which sets the uniform of every shader that has one of that name (vkBasalt's way, still the same)
- The ReShade port of CRT-Royale (RetroArch's CRT shader: scanlines, phosphor masks, bloom, curvature) is one of the collections `vkpost shaders install` downloads, and CI runs it in Vulkan and OpenGL games like every shader of the other collections. vkBasalt couldn't compile it ([vkBasalt#223](https://github.com/DadSchoorse/vkBasalt/issues/223)). Its phosphor mask is drawn in strips over the first frames (about two seconds), as in ReShade
- `lutInterpolation = tetrahedral` (the default) or `trilinear`, and `lutDither = on` (the default)
- RetroArch shader presets ([vkBasalt#210](https://github.com/DadSchoorse/vkBasalt/issues/210), [#178](https://github.com/DadSchoorse/vkBasalt/issues/178)): an effect set to a `.slangp` file runs it with [librashader](https://github.com/SnowflakePowered/librashader), when that's installed, in Vulkan and OpenGL games (not OpenGL ES). RetroArch's slang shaders (CRT-Royale, crt-geom, crt-lottes, NTSC, handheld screens, upscalers) work with their textures, history and feedback:
  - Presets are found by their path, in `retroarchShaderPath`, RetroArch's shader folders and `~/.local/share/vkPost/slang-shaders`.
  - Their parameters are set in the config as `<effect>.<PARAMETER>`, are in the settings menu, `vkpost settings` and the Steam Deck plugin, and change without building the preset again.
  - `retroarchLibrary` sets the library if it isn't in the library path. Without librashader, or with a preset it can't build, the effect is skipped with a message.
  - librashader 0.12 doesn't destroy a preset's textures (and in OpenGL its programs and buffers) when it frees it: vkPost destroys what it left, so a reload or a resize doesn't keep them.

- Web browsers ([vkBasalt#236](https://github.com/DadSchoorse/vkBasalt/issues/236)): Firefox (`vkpost firefox`, on X11 and Wayland) and Chrome and the browsers built on it, with OpenGL or with Vulkan (`--use-vulkan`), also with Chrome's sandbox. `tests/run-browser-tests.sh` runs them in CI. The README says how, and what doesn't work: Chromium as a native Wayland program (it needs `--ozone-platform=x11`), snap packages, and Firefox where it draws in software (`gfx.webrender.all = true` makes it use OpenGL)

### Fixed
- Programs that draw only what changed since a frame (with the buffer age, `EGL_EXT_buffer_age` and `GLX_EXT_buffer_age`), like Firefox: the effects were put again on what they kept from the frame before, every frame, so a page went gray with `colorSaturation = 0.5` everywhere but where it moved. The buffer age is 0 now while vkPost is on, so they draw everything; and a damage region they set (`EGL_KHR_partial_update`) is the whole window, since the effects change all of it
- Banding in smooth gradients through a steep LUT ([vkBasalt#100](https://github.com/DadSchoorse/vkBasalt/issues/100)): the GPU's texture units interpolate a LUT with only 8 bits for the position between its points on many GPUs, which makes steps. The LUT is interpolated in the shader now, in full precision and tetrahedrally (as color grading tools do), and the result is dithered to the screen's steps (8 or 10 bits; not for float HDR images). Black and white stay as they are

## 0.9.2

### Fixed
- The release tarballs load on Ubuntu 22.04 (and Linux Mint 21, Pop!_OS 22.04): they needed glibc 2.36 for a function of the static libstdc++ (`arc4random`, for `std::random_device`), one more than Ubuntu 22.04 has, so the layer and the OpenGL library didn't load there, also when GOverlay installed them. vkPost uses `getrandom` instead, the portable builds leave out the parts of libstdc++ they don't use, CI checks that they need no glibc newer than 2.35 and installs them on Ubuntu 22.04 (x86-64 and ARM64) before a release gets them, and the installer stops with a message on a system whose glibc is too old
- The OpenGL version works when the home folder's name has a space: `LD_PRELOAD` splits paths at spaces, so the launcher preloaded nothing. It loads the library by name from `LD_LIBRARY_PATH` then. The installer also writes the launcher and the layer manifest correctly for home folders with `'`, `"`, `\`, `&` or `|` in their name
- The installer installs the OpenGL version when it's run by a program that sets `LD_DEBUG_OUTPUT`, `LD_PRELOAD` or `LD_LIBRARY_PATH` (an AppImage like GOverlay's), and on systems without `/bin/true` (NixOS): it asks the dynamic loader for the library folder names in a clean environment, with `/bin/sh` if there's no `true`
- `sh install.sh` (dash on Debian and Ubuntu) failed with "Illegal option -o pipefail": the installer starts itself again with bash, and says it needs bash when it's piped into `sh`
- ReShade compiler: a constant float cast to `int` or `uint` out of its range, like `(uint)-2.0`, was undefined behavior (found by fuzzing). It saturates now, as on the GPU and in Direct3D: negative values are 0 as `uint`, NaN is 0
- A Vulkan program that never shows vkPost's effects (`vulkaninfo`, a launcher's Vulkan check) left an empty pipeline cache file in `~/.cache/vkPost`; and `install.sh --uninstall` removes `~/.cache/vkPost` too

### Releases and CI
- `tests/test-install.sh` installs the portable build in CI (x86-64 and ARM64) in all those situations, checks the manifest, the libraries and the launcher, that the Vulkan loader loads the layer and the launcher the OpenGL library, that files for another architecture or a newer glibc are refused, and that the uninstall leaves only the config. The runtime tests check the pipeline cache
- The fuzzing in CI stops at undefined behavior, which UndefinedBehaviorSanitizer only reported before
- The README link check accepts this version's release files before they're attached, and doesn't run when a release is published: in the 0.9.1 release run it failed while the files were still being built, which skipped the jobs that attach the installer's tarballs and `SHA256SUMS`

## 0.9.1

### New
- ARM64 (aarch64) builds: `vkPost-<version>-Linux-ARM64.tar.gz` in the release, with the Vulkan layer, the OpenGL library and the `vkpost` launcher for 64-bit ARM programs. The installer (`curl ... | bash`) picks it on ARM64 computers, writes the layer as `VK_LAYER_VKPOST_post_processing_aarch64` and installs no 32-bit libraries there. CI builds and runs the unit, stress, Vulkan and OpenGL tests on an ARM64 machine, and installs the tarball in a clean ARM64 container, where the Vulkan loader has to load the layer

### Fixed
- A ReShade shader whose name is a built-in effect's in another letter case, like `Vignette = ".../SweetFX/Vignette.fx"` in configs from before 0.9.0 (and vkBasalt's, and the ones GOverlay writes), ran vkPost's built-in effect of that name since 0.9.0 added `rcas`, `grain` and `vignette`. A name set to a shader in the config is that shader again, in Vulkan and OpenGL games

### Releases and CI
- The release files have names that say what they're for: `vkPost-<version>-Arch-64bit.pkg.tar.zst` and `-Arch-32bit`, `-Debian-Ubuntu-64bit.deb` and `-32bit`, `-Fedora-openSUSE-64bit.rpm` and `-32bit`, `-Flatpak.flatpak`, `-SteamDeck-Linux.tar.gz` and `-Decky-Plugin.zip`, with `-Linux-ARM64.tar.gz` new. They install as before, and CI installs the packages under these names. The x86-64 tarball still ends in `-linux.tar.gz`, which GOverlay looks for when it installs vkPost, and the ARM64 one doesn't, so GOverlay doesn't take it for the x86-64 one. The installer downloads the new names and still finds older releases under their old ones (it asks for a file's first byte: GitHub's download links refuse a HEAD request also for files that are there)
- The release has no separate source tarball and `vkPost.conf` any more: GitHub's own "Source code (tar.gz)" is the same tarball and the AUR packages build from it, and the config is in every package and in the installer's tarball
- CI checks that the README's download links work, or, for the release being prepared, name a file it will have

## 0.9.0

### New
- ReShade presets: an effect set to a `ReShadePreset.ini` (or any preset ReShade saved, also from ReShade 3) runs the preset's techniques that are on, in its order, with its settings and preprocessor definitions; saving the preset reloads it
- `Technique@File.fx` picks a technique of a shader file that has several (the first one runs otherwise, and the log names the others); shader files can be given by name alone and are searched for in `reshadeIncludePath`, next to a preset and in the downloaded shaders
- `reshadeDefines` sets preprocessor definitions for every ReShade shader, e.g. `RESHADE_DEPTH_INPUT_IS_REVERSED=0`
- ReShade compute shaders, in Vulkan and OpenGL games: compute passes with storage textures (`storage2D` and friends, also at a mip level and on textures loaded from an image), group shared memory, barriers and atomics, reading the screen and other textures, and mipmaps of what they wrote. Marty's iMMERSE (SMAA, MXAO, film grain) and Lilium's HDR analysis now run
- ReShade 1D and 3D textures (`texture1D`, `texture3D`, `sampler3D`, `storage3D`)
- Hidden techniques that a shader file turns on by default (`hidden = true; enabled = true;`) run along with the chosen technique, as in ReShade; those with a `timeout` run once, before the first frame (they fill lookup textures or start values). Without `Technique@`, the first technique that isn't hidden runs
- New built-in effects: `rcas` (the sharpening of AMD FidelityFX Super Resolution 1, `rcasSharpness`, `rcasDenoise`), `grain` (film grain that changes every frame, `grainIntensity`, `grainSize`, `grainColored`) and `vignette` (`vignetteStrength`, `vignetteRadius`, `vignetteSoftness`), in Vulkan and OpenGL games
- HDR for every built-in effect: `color`, `lut`, `fxaa`, `smaa` and `deband` (and the new ones) work on the HDR10 signal, in HDR10 swapchains as they are and in scRGB (float) swapchains converted to it and back, so highlights aren't clipped and colors outside of sRGB stay. LUTs are kept at 16 bits instead of 8, and `deband` dithers at 10 bits on HDR and 10-bit swapchains. Before, these effects clipped scRGB highlights to SDR white
- GPU times on screen: `showTimings = on` (or `timingsKey` in game) shows how long each effect takes on the GPU, from timestamp queries in Vulkan and timer queries in OpenGL; times turned on in game stay on through reloads and preset switches unless the config's `showTimings` changes
- Control from outside the game: `vkpost toggle`, `vkpost on`/`off`, `vkpost preset next` (or `previous`, `default`, a name), `vkpost split`, `vkpost timings`, `vkpost screenshot`, `vkpost reload`, and `vkpost status` shows the games with vkPost and what they show; `--app NAME` picks one. For scripts, desktop shortcuts and Steam Input buttons, in Vulkan and OpenGL games, native, Proton, Steam's container runtime and Flatpak. `remoteControl = off` turns it off
- A Steam Deck plugin for Decky Loader (`vkPost-<version>-Decky-Plugin.zip` in the release): effects on and off, presets, the before/after view, GPU times, screenshots and reloading from the Quick Access menu
- `vkpost shaders install` downloads ReShade shader collections (ReShade's own, SweetFX, prod80, qUINT, FXShaders, AstrayFX, iMMERSE, Lilium's HDR shaders), the versions vkPost's tests run, into `~/.local/share/vkPost/shaders`, where games find them by file name; `vkpost shaders list`, `update` and `remove` too. Two at once in the same folder wait for each other, and a failed, broken or stopped download leaves the installed version as it was
- OpenGL ES games: OpenGL ES 3.2 contexts get the effects from the OpenGL library like desktop OpenGL ones (before, they were left alone and needed `vkpost --zink`), with the built-in effects, ReShade shaders compiled to GLSL ES (also compute shaders, and 1D textures, which ES doesn't have, as 2D textures one texel high), depth, GPU times (with `GL_EXT_disjoint_timer_query`), screenshots and the before/after view. Drivers without the optional ES extensions work too: without texture views, sRGB write control and clip control, and storage textures need `GL_NV_image_formats` only for other formats than RGBA8, RGBA16F, RGBA32F and the 32-bit ones. On Zink, the Vulkan layer applies the effects, as for desktop OpenGL
- Depth in OpenGL games: `depthCapture = on` gives SMAA's depth edge detection and ReShade shaders the game's depth buffer, from the framebuffer the game drew its 3D scene into (the last one with the window's aspect ratio) or the window's own, also multisampled. In OpenGL it doesn't need a game restart
- Shader cache: the Vulkan layer keeps its pipelines (per GPU and driver) and the OpenGL version its compiled programs in `~/.cache/vkPost`, and decoded textures are kept while a game runs, so games start faster the second time and reloads, preset switches and resizes are faster; `shaderCache = off` turns it off

### Fixed
- A reload or preset switch in a game with several Vulkan devices (e.g. a device per thread) rebuilt the effects of the other devices' swapchains right away and uploaded their textures on queues those threads were submitting to at the same time, which Vulkan doesn't allow (found by the new stress tests). They are now rebuilt in their own next present
- ReShade passes that write the screen but leave some pixels as they are (they `discard` pixels, blend with the screen, use the stencil buffer or draw points or lines) showed garbage or older frames there in Vulkan games, e.g. Marty's SMAA; they now see the screen as it is, like in ReShade
- A shader whose last macro expands to nothing right before a NUL character made the ReShade compiler write into freed memory, one whose last macro expands to itself there made it hang, and `#if` arithmetic and constant shifts that overflow were undefined behavior (all found by fuzzing)
- ReShade shaders in OpenGL: built-in inputs of another type than the declared one (`int3 id : SV_DispatchThreadID`) are converted, which desktop GLSL refused before
- Shaders made on Windows that include files with backslashes (`#include ".\MartysMods\mmx_global.fxh"`) or in other letter case than the file names failed to load

### Releases and CI
- Every release gets a `SHA256SUMS` file and a signed build provenance attestation from GitHub for each of its files, checked with `sha256sum -c SHA256SUMS --ignore-missing` or `gh attestation verify <file> --repo KowabungaOfficial/vkPost`
- CI builds the Arch packages from every commit and installs them in a clean Arch container (64 and 32-bit); the release's AUR packages are only published when that passes
- CI runs real Direct3D 9, 11 and 12 programs under Wine with DXVK and VKD3D-Proton, like Proton runs Windows games, with the layer and the launcher, a screenshot and the toggle key: `tests/run-dx-tests.sh`
- CI runs the `vkpost` launcher in Steam's container runtime (Steam Linux Runtime 3.0 'sniper', which native Steam games and Proton use): `tests/run-steam-runtime-tests.sh`
- `tests/effect_tests.cpp` (`vkpost-effect-tests`, part of `meson test`) runs every built-in effect on SDR, HDR10 and scRGB images on the Vulkan device and checks the pixels: settings that change nothing keep the image, highlights and colors outside of sRGB stay, anti-aliasing smooths HDR edges without overshooting, the LUT gets the HDR10 signal, grain is new every frame
- CI gets the shader collections it tests with `vkpost shaders install`, and the weekly update check reads them from the launcher. ReShade's legacy shaders are a collection of their own now (`reshade-legacy`)
- `tests/run-gl-tests.sh` tests OpenGL ES 3.2: the built-in effects, ReShade shaders (also every shader of the tested collections), compute shaders, 1D textures, depth, multisampled windows and Zink, and the same as if the driver had none of the optional ES extensions (`VKPOST_GL_HIDE_EXTENSIONS`)
- The test shaders in `tests/shaders` check compute shaders, 1D and 3D textures, techniques that run once, passes that keep pixels and Windows include paths in the Vulkan and OpenGL tests, and CI also runs every shader of iMMERSE and Lilium's HDR shaders
- Stress tests of the new parts: `tests/run-stress-tests.sh` sends hundreds of commands from outside (also nonsense, binary files, links, FIFOs and 3000-character lines) to games that draw from several threads and resize, and runs compute shaders, depth and GPU times through swapchain changes down to 1x1; `tests/gl/gl_stress_test.c` (`vkpost-gl-stress-test`) draws from 6 threads with contexts of their own into framebuffer objects made anew with every depth format, resizes and makes new contexts, in OpenGL and OpenGL ES, and `tests/run-gl-tests.sh` checks the depth each thread gets; the Decky backend is tested while games start and stop around it and with folders vkPost doesn't make, and `vkpost shaders` with downloads that fail, are broken, overlap or are stopped. They found: commands were read through links (a link to any file was taken as commands), lines of binary or very long commands went to the log and the screen as they were, two games starting at the same time could remove each other's control folder, overlapping `vkpost shaders install` runs put collections into each other, a FIFO in a control folder froze the Decky plugin, a reload turned GPU times off and a game exiting while a command came in left its folder behind. All fixed before the release
- Dependabot keeps the GitHub Actions up to date, and a weekly check (`.github/scripts/check-updates.sh`) keeps an issue open while ReShade, stb, the SPIR-V or Vulkan headers or the tested shader collections have newer versions upstream

### Updated
- stb_image_resize2 2.52 (it moved to its own repository, nothings/stb_image_resize)

## 0.8.0

### New
- The `vkpost` launcher, one command for every game: `vkpost yourgame`, in Steam `vkpost %command%`. It enables the Vulkan layer and loads the OpenGL version, and the effects come from whatever the game draws with: Vulkan, DirectX through DXVK and VKD3D-Proton, or OpenGL. `ENABLE_VKPOST=1` keeps working for Vulkan and DirectX games
- OpenGL games: the same effects (built-in and ReShade, compiled with ReShade's own GLSL code generator), config, keys, presets, reloading, on-screen messages, screenshots and before/after view as for Vulkan games. vkPost's OpenGL library draws the effects in the game's own context before each frame is shown and leaves the game's OpenGL state as it was. It needs OpenGL 4.3 and works with GLX and EGL, X11 and native Wayland, core and compatibility profiles, multisampled windows, and games that load OpenGL with `dlopen` and `dlsym` like SDL games. The packages, the AUR packages and `install.sh` include it, 64 and 32-bit
- When a game's OpenGL runs on Vulkan with Mesa's Zink (the default on some drivers, like NVK), the Vulkan layer applies the effects and the OpenGL library leaves those contexts alone, so they're applied once
- `vkpost --zink` runs a game's OpenGL on Zink and applies the Vulkan layer, for games the OpenGL library doesn't work with (OpenGL ES)

### Tests
- `tests/run-gl-tests.sh` tests the OpenGL version in CI: GLX and EGL, the context profiles, ways of loading OpenGL, debug contexts for OpenGL errors, the program's state after every frame, every effect and ReShade collection, the controls, SDL on X11 and Wayland, the launcher with OpenGL, Vulkan and Zink programs, also with the sanitizers
- The package tests check that the launcher enables the Vulkan layer and loads the OpenGL library, 64 and 32-bit

## 0.7.0

### New
- Presets: `[name]` sections in the config are sets of options to switch between in game with `presetKey`; `preset = name` picks the one to start with. The active preset survives reloads
- Per-game configs: `~/.config/vkPost/apps/<game>.conf` (or `/etc/vkPost/apps/`) overrides options of the main config for one game. The name is the executable's, for Proton and Wine games the Windows executable without `.exe` (`Cyberpunk2077`); `VKPOST_LOG_LEVEL=info` prints it, `VKPOST_APP_NAME` overrides it. Reloaded when saved, picked up when created while the game runs
- Screenshots: `screenshotKey` saves the frame with the effects as a PNG (default `~/Pictures/vkPost`, `screenshotDir` changes it), `screenshotOriginal = on` also saves it without effects. Written on a separate thread; 10-bit, HDR10 and scRGB swapchains are supported. `screenshotAtFrame` takes screenshots at given frames, for scripts
- Before/after view: `splitKey` shows the frame without effects left of a line and with effects right of it (`splitPosition`, `splitViewOnLaunch`)
- `toggleMode = hold`: the toggle key switches the effects only while it is held
- On-screen messages for effects on/off, preset changes, reloads, screenshots and effects that failed to load, also at startup (`osd`, `osdDuration`, `osdPosition`, `osdScale`, `osdOnLaunch`)
- `bypassApps = a:b` and `bypass = on` (per game) keep vkPost completely out of the way of programs, for `ENABLE_VKPOST=1` set globally
- Sharpening: `casSharpness` above 1.0 (up to 3.0) for stronger sharpening than CAS allows; `casAntiHalo` limits overshoot (halos); `casLumaOnly` sharpens brightness only (no color fringes); `casDenoise` doesn't sharpen differences at the level of film grain and noise. All off by default, `casSharpness` from 0 to 1 is AMD's CAS as before
- `cas` and `dls` sharpen HDR: highlights of scRGB (16-bit float) swapchains are sharpened and no longer clipped to SDR white
- Sharpening tests: `tests/check_sharpening.py` compares `cas` on the GPU with a model of the shader and checks each option (stronger edges, no overshoot, unchanged colors, unamplified grain), and that `dlsDenoise` works
- Headless stress tests (`tests/run-stress-tests.sh`): swapchain recreation at odd sizes, several swapchains per present, several threads, config rewrites while presenting, every surface format, messages/split view/screenshots on every frame; a libFuzzer harness for the config, `.cube` and key name parsers. CI runs the unit, stress and runtime tests with AddressSanitizer and UndefinedBehaviorSanitizer too

### Updated
- ReShade FX compiler from 6.8.0 to 6.9.1, the latest ReShade: initializer lists for structs, vectors and matrices, HLSL-like overload resolution, `pow` with a constant integer exponent compiled to multiplications, and many fixes in the preprocessor (comments between tokens, escape sequences in strings, line breaks in macro arguments, `#include` of the same file), constant folding and SPIR-V code generation. Every shader of the six tested collections still works. Settings of vector uniforms in the config (`Tint = 1.0,0.8,0.6`) are mapped to ReShade 6.9's new specialization constant numbering
- Bugs in ReShade's compiler fixed in vkPost's copy (see `src/reshade/VERSION`), found by fuzzing it: a shader with code outside of functions, like `float c, c = -c;`, crashed the game (also in 6.8), and an unterminated string in a macro argument (also in a macro call inside one) made the compiler loop forever while using more and more memory (new in 6.9). These shaders now fail to load with an error. An `#include` of something that isn't a file (a named pipe, a device, or a directory as with `#include ""`) blocked the game forever or could write past the end of a buffer (also in 6.8); it is an error now too. A NUL character at the end of a macro made the preprocessor read past the end of a buffer, and the 33rd parameter of a macro was replaced by the first argument (both also in 6.8). A one-character fix lets the new compiler build with Clang
- The ReShade compiler is built without its internal asserts also in debug builds, like ReShade itself, so a shader that trips one can't abort the game (release builds already left them out)
- SPIR-V headers to the Vulkan SDK 1.4.370 version, stb_image from 2.23 (2019) to 2.34 (many bug fixes since), and the deprecated stb_image_resize 0.96 to stb_image_resize2 2.51. Every texture of the tested shader collections and DDS files decode to the same pixels as before
- The layer manifest says Vulkan 1.4.372 (was 1.3.223): Vulkan loaders up to 1.3.227 (e.g. Ubuntu 22.04's) only load an implicit layer for games that ask for that version or an older one, so vkPost wasn't loaded for games asking for Vulkan 1.4 there
- CI runs on Ubuntu 26.04 (Mesa, validation layers 1.4.341, GCC and Clang of 26.04) with the latest GitHub Actions (checkout 7, upload-artifact 7, download-artifact 8), installs the packages on Ubuntu 26.04 too, and fuzzes the ReShade compiler. The native Wayland test uses `vkcube --wsi wayland` where `vkcube-wayland` no longer exists, and the color checks also work with ImageMagick 7. Builds with C++20 instead of C++2a

### Fixed
- Use-after-free when a game destroyed its Vulkan device or instance (inherited from vkBasalt): the layer read the handle after the driver had freed it
- Devices created with `VkPhysicalDeviceFeatures2` (DXVK, VKD3D-Proton and most engines) got `pEnabledFeatures` set as well, which is invalid; `shaderImageGatherExtended` was also forced on for devices that don't support it, which made device creation fail there
- ReShade passes used clear values from a stack array that no longer existed, so the depth/stencil clear value was garbage (inherited from vkBasalt)
- ReShade uniforms (timer, frame count, random, keys, ...) were written while the GPU could still read them for the previous frame; every swapchain image has its own uniform buffer now
- The `date` uniform used the thread-unsafe `localtime`
- `dlsDenoise` did nothing (inherited from vkBasalt): only the first of the two shader constants was passed, so it was always 0.17. Its kernel also went to infinity around 0.01 (wrong sign of a constant)
- `cas` used `inversesqrt(0)` and `0/0` in black and white areas, which GLSL leaves undefined (inherited from vkBasalt)
- `dlsSharpness` and `dlsDenoise` are limited to the range the shader works in (sharpness above about 1.15 divided by zero)
- ReShade effects that don't read the back buffer (that only draw, like a full-screen color) leaked two image views per swapchain image every time the swapchain was recreated (inherited from vkBasalt)
- A tap of the toggle key (or another key binding) in a native Wayland game was missed when it was shorter than a frame, e.g. at a low frame rate or on a loading screen; every press counts now

## 0.6.2

### New
- Packages for Fedora and openSUSE (.rpm: vkpost for x86_64 and vkpost-32bit for 32-bit games) and for Debian and Ubuntu (.deb, amd64 and i386), with the default config in `/etc/vkPost.conf`, attached to releases. CI builds them and installs them on Fedora 44 and the newest Fedora, openSUSE Tumbleweed, Debian 12 and 13 and Ubuntu 22.04 and 24.04, and checks that the 64 and 32-bit layers load
- `packaging/build-rpm.sh`, `packaging/build-deb.sh` and `packaging/test-packages.sh` build and test the packages in containers; `tests/vulkan-instance-test.c` checks that the Vulkan loader loads vkPost, also as a 32-bit program

## 0.6.1

### New
- Flatpak extension `org.freedesktop.Platform.VulkanLayer.vkPost` (64 and 32-bit) for Flatpak apps such as Flatpak Steam and Faugus Launcher, attached to releases as `vkPost-<version>.flatpak` (issue #18). CI builds it and tests it inside Flatpak apps on Steam's (freedesktop 26.08) and Faugus Launcher's (GNOME 51) runtime
- `flatpak/make-flathub-submission.sh <tag>` writes the files for a Flathub submission of a release
- A unit test for the config search order

### Fixed
- `-Dappend_libdir_vkpost=true` installed a layer manifest that the Vulkan loader couldn't use: it only had the library's name, not its path. The manifest now has the full path, and per-architecture file and layer names so 32 and 64-bit builds can be installed together
- The release workflow only copied `PKGBUILD`, `.SRCINFO` and `vkpost.install` to the AUR, so extra files like patches were missing. It now copies each package folder as it is

### Changed
- The Arch packages install the default config to `/etc/vkPost.conf` (with the paths for reshade-shaders-git), so vkPost works right after installing. Pacman keeps local changes to it
- Config search order: the user's own configs come before system-wide ones, so a user's `vkBasalt.conf` (e.g. from GOverlay) is used before `/etc/vkPost.conf`. Before, any vkPost config, also a system-wide one, came before every vkBasalt config
- The AUR package 0.6.0-2 has both of these, with the search order as a patch on 0.6.0; 0.6.1 doesn't need the patch anymore
- README: where the config comes from for every way of installing, switching from vkBasalt, Flatpak, and the correct name of the portable download

## 0.6.0

### New
- ReShade FX compiler updated from 4.x to ReShade 6.8: shaders written for current ReShade work, including `BUFFER_COLOR_BIT_DEPTH`/`BUFFER_COLOR_SPACE`, per render target blend states, `GenerateMipMaps`, `tex2Dgather` and `tex2Doffset` (issue #6, @pchome's suggestions)
- Native Wayland key input: `toggleKey` and `reloadKey` work in native Wayland games, not only X11/XWayland (discussion #5). libwayland-client and libxkbcommon are loaded when a game uses Wayland, vkPost doesn't depend on them
- `reshadeIncludePath` and `reshadeTexturePath` take several folders separated by `:`, a folder ending in `**` includes its subfolders, so several shader collections can be used at once (issue #6)
- Textures in subfolders of `Textures` are found, e.g. SweetFX's SMAA textures
- ReShade shader settings (uniforms) can be set in the config with their name, vectors as `Tint = 1.0,0.8,0.6`
- `VKBASALT_CONFIG` works like `VKPOST_CONFIG` (issue #6)
- Meson options `wayland`, `system_stb` (use the system's stb headers, for distro packaging) and `optimize_shaders` (built in shaders are optimized with `glslangValidator -Os`, about 45% smaller) (issue #6)
- CI runs every shader of reshade-shaders, SweetFX, prod80, qUINT, FXShaders and AstrayFX under the validation layers, tests the toggle key in a native Wayland window and builds with Clang

### Fixed
- Crash (`std::bad_alloc`) with ReShade shaders that have uniforms without a source
- Crash with ReShade shaders that don't sample any texture
- ReShade shaders with compile errors that the old compiler let through, or that use features vkPost doesn't support yet (compute shaders, 3D textures), are skipped with an error message instead of crashing or producing invalid Vulkan code
- Messages about a missing X11 display are only shown with debug logging, Wayland sessions are no longer flooded with them

### Changed
- Building needs GCC 11 or newer (or Clang with libstdc++ from GCC 11 or newer), ReShade 6 uses C++17 `from_chars` for floats
- Release packages no longer include `-debug` packages

## 0.5.0

### New
- Live config reload: save `vkPost.conf` while the game is running and the effects are rebuilt instantly (`reloadOnConfigChange`, on by default)
- `reloadKey` to reload the config by hand, and key combinations like `toggleKey = Control_L+F12`
- New `color` effect: brightness, contrast, gamma, saturation, vibrance and temperature without ReShade
- SMAA depth edge detection (`smaaEdgeDetection = depth`) @The-EDev, ported from @KczBen's vkBasalt work
- vkBasalt configs are used when there is no `vkPost.conf`, so tools that write `vkBasalt.conf` (GOverlay) work
- `install.sh` installs vkPost into the home folder without root, for the Steam Deck and distros without a package
- Portable release tarball `vkPost-<version>-linux.tar.gz` with 32 and 64-bit libraries, built by CI
- ReShade includes and textures are found next to the shader when `reshadeIncludePath`/`reshadeTexturePath` are not set
- `effects = none`, built-in effect names are case-insensitive
- `VKPOST_DISABLE_MUTABLE_FORMAT=1` works around drivers with broken mutable format swapchains
- CI with unit tests and runtime tests under the Vulkan validation and synchronization validation layers

### Fixed
- An unknown effect name, missing or broken ReShade shader, missing ReShade texture or a missing or invalid LUT no longer crashes the game, the effect is skipped with an error message
- Game aborted when a ReShade shader was used without `reshadeIncludePath`
- Crash when `HOME` is not set and when the X11 display can't be opened
- `.cube` LUTs: crash on tab separated values, wrong values with a locale that uses a decimal comma, ignored `DOMAIN_MIN`, overflow for values outside the domain
- Config files with Windows line endings or a UTF-8 BOM
- ReShade textures: crash and file handle leak for missing files, out-of-bounds read for RG textures with a different size
- SMAA leaked a sampler and wrote invalid descriptors
- Synchronization: depth buffer barriers, ReShade passes, mipmap generation, multiple swapchains in one present, command buffers freed while still in use
- No longer blocks other game threads while waiting for vsync, and submits on the game's present queue
- Dangling pointers to the application's swapchain create info
- Only the two layer entry points are exported, no more symbol clashes with games

### Changed
- `smaaEdgeDetection` accepts `luma`, `color` and `depth` again (like vkBasalt) besides `0`, `1` and `2`
- Booleans accept `on`/`off` and `yes`/`no`
- The values of all options are only logged with `VKPOST_LOG_LEVEL=debug`

## 0.4.6
- Fixed 32bit lib issue @KowabungaOfficial

## 0.4.5
- Fixed multiple issues when building file @KowabungaOfficial
- Fixed error caused when makepkg @KowabungaOfficial
- Fixed vkPost.json so it would point to libvkpost.so correctly @KowabungaOfficial
- Updated vkPost.conf to include better layout and many grammar errors

## 0.4.4
- Changed vkBasalt naming scheme in files and readme to vkPost @KowabungaOfficial
- Fixed crash on cast from float to float in reshade shader @marmitar
- Added Docker build suport @wheaney
- Added support for runtime uniform variables, using shared memory for cross-process communication @wheaney
- Added VKPOST_CONFIG support @pchome
- Added DISABLE_VKPOST @Calinou
- Made official logo @KowabungaOfficial
- Cleaned up the readme and clarified projects focus @KowabungaOfficial
