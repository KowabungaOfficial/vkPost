# <img style="width: 50px; height: 50px;" src="misc/vkPostLogo.svg">vkPost
vkPost is a Vulkan post processing layer to enhance the visuals of games. It works with native Vulkan games and with DirectX games through DXVK and VKD3D-Proton (Proton, Wine, Lutris, Heroic), and with [OpenGL games](#opengl-games) too.

Built in effects:
- Contrast Adaptive Sharpening (`cas`)
- Denoised Luma Sharpening (`dls`)
- Fast Approximate Anti-Aliasing (`fxaa`)
- Enhanced Subpixel Morphological Anti-Aliasing (`smaa`), with luma, color or depth edge detection
- 3D Color LookUp Table (`lut`), `.cube` and `.png`
- Debanding (`deband`)
- Color correction (`color`): brightness, contrast, gamma, saturation, vibrance, temperature and tint
- FSR 1 sharpening (`rcas`) and NVIDIA Image Scaling sharpening (`nis`)
- Temporal anti-aliasing with motion estimation (`taa`), for games without their own
- Conservative Morphological Anti-Aliasing 2 (`cmaa2`)
- [Auto HDR](#auto-hdr) for SDR games (`autohdr`)
- [Colorblind filters](#colorblind-filters) that correct or simulate protanopia, deuteranopia, tritanopia and achromatopsia (`colorblind`)
- Film grain (`grain`) and vignette (`vignette`)
- [HDR tone mapping](#hdr-tone-mapping) for HDR games (`hdrtonemap`): their highlights fitted to your screen, raised blacks fixed

Plus [upscaling with FSR](#upscaling) for any Vulkan game, [supersampling](#supersampling) for older games, [frame generation](#frame-generation), [black frame insertion and a CRT beam simulator](#black-frame-insertion-and-crt-beam-simulator) for high refresh rate screens, a [frame rate limiter](#frame-rate-limit), a [low latency mode](#low-latency-mode), [controller buttons](#controller-buttons), [shader hot reload](#reshade-fx-shaders), HDR screenshots, [effects added, moved and removed in the game](#settings-menu), [the game's depth buffer for depth effects](#depth-buffer) and [effects for the whole desktop](#desktop-effects).

Plus [ReShade FX shaders](#reshade-fx-shaders), compiled with ReShade 6.9.1, and [RetroArch's slang shaders](#retroarch-shaders).

What changed in each version: [CHANGELOG.md](CHANGELOG.md). The effects side by side, before and after: [the website](https://kowabungaofficial.github.io/vkPost/).

---------------------------------------------------------

## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> Disclaimer
This project was originally created by [DadSchoorse](https://github.com/DadSchoorse/) as vkBasalt.

vkPost is a continuation of where vkBasalt left off.

### What vkPost does better than vkBasalt

| | vkBasalt | vkPost |
|---|---|---|
| Change settings while the game runs | Restart the game | **Settings menu in the game** (arrow keys, a controller or the mouse, in English, Spanish, Portuguese, French, German or Italian, saved into the config), `vkpost set casSharpness=0.8`, or save the config: effects reload instantly |
| A settings app | Edit the config, or GOverlay | **[`vkpost-settings`](#settings-app)**: pick a game, choose its effects, save; a running game changes right away |
| Choose effects while the game runs | Edit the config, restart the game | **Add, move and remove effects in the settings menu**: the built-in effects and every installed ReShade shader |
| Depth effects (SMAA depth, ReShade depth of field, ambient occlusion) | The first depth buffer of the window's size, which can be the UI's or another wrong one; only after a game restart | **The scene's depth buffer**: the one the game's render passes use most, in whatever layout the game left it (render passes, DXVK's and VKD3D-Proton's dynamic rendering); turned on and off while the game runs |
| A missing shader, texture or LUT, or a typo in `effects` | Game crashes | The effect is skipped with a clear error, the game keeps running |
| `reshadeIncludePath` not set | Game aborts | Includes and textures are found next to the shader |
| SMAA edge detection | luma, color | luma, color, **depth** (doesn't touch the UI) |
| OpenGL games | No | **Yes**, OpenGL and OpenGL ES, with the same effects, config and keys |
| Starting games | `ENABLE_VKBASALT=1`, Vulkan games only | **One command for every game**, Vulkan, DirectX and OpenGL: [`vkpost %command%`](#-how-to-enable) |
| Color correction without ReShade | No | `color` effect |
| Built-in effects | cas, dls, fxaa, smaa, lut, deband | Also `rcas` (FSR 1 sharpening), `nis` (NVIDIA Image Scaling sharpening), `taa`, `cmaa2`, `colorblind`, `autohdr`, `grain`, `vignette` and `color`, `hud`, which keeps the effects off the game's HUD, and `oled` against burn-in |
| HDR for SDR games | | **[Auto HDR](#auto-hdr)**: SDR games shown in HDR10 or scRGB on an HDR screen, with their highlights brighter |
| Temporal anti-aliasing | | **`taa`**, with its own motion estimation, for games that shimmer and have no TAA of their own |
| Anti-aliasing of thin lines | FXAA blurs, SMAA misses some | **`cmaa2`** (Intel CMAA2): sharp, handles thin lines and costs less than SMAA |
| Color vision deficiencies | | **`colorblind`** corrects (daltonizes) or simulates protanopia, deuteranopia, tritanopia and achromatopsia |
| Frame rate limit | | **`fpsLimit`**, changed while the game runs (menu, `vkpost set fpsLimit=60`), and a lower one in the background if you want it (`fpsLimitBackground`) |
| The whole desktop | | **`vkpost desktop on`**: color, colorblind and vignette for everything on the screen (Hyprland, KDE Plasma, GNOME, X11 with picom) |
| HDR games | | **`hdrtonemap`**: highlights rolled off to your screen's peak brightness, raised blacks made black, saturation and brightness |
| Input lag | | **Low latency mode** (`maxFrameLatency`): the game waits for the GPU instead of queuing frames |
| Upscaling | | **`upscale = fsr`** (FSR 1 with RCAS), `nis` (NVIDIA Image Scaling), `temporal` (a temporal upscaler from the frames before), `sharp` (sharp bilinear), `integer` and `bilinear`: the game renders at `renderScale` of the window and vkPost upscales it. Vulkan, DirectX and OpenGL games |
| Supersampling | | **[`supersampling = 2`](#supersampling)**: the game renders at 4K for a 1080p screen, for smooth edges in older games (like DSR and VSR). Games made for Linux with Vulkan and OpenGL, and Windows games with Proton |
| Frame generation | | **`frameGeneration = on`**, `3`, `4` or `adaptive`: one to three frames between each two of the game's, from the motion vkPost estimates, for 2x to 4x the frames on screen; adaptive picks the number that fills the screen's refresh rate. Vulkan, DirectX and OpenGL games |
| Motion clarity on high refresh rate screens | | **Black frame insertion** (`bfi = on`) and a **CRT beam simulator** (`crtBeam = on`): sharp motion like a CRT |
| Blurry textures | | **[`anisotropicFiltering = 16`](#sharper-textures)** for games that don't have it, and sharper textures with upscaling by themselves |
| OLED screens | | **[`oled`](#oled-protection)**: parts of the picture that never move, like health bars and maps, are slowly dimmed against burn-in |
| Controllers | | **Controller buttons** for every key action (`toggleButton = Back+RB`), and the settings menu with the D-pad |
| Editing shaders | Restart the game | **Shader hot reload**: saving a shader or a file it includes rebuilds it in the game |
| Screenshots of HDR games | | **HDR AVIF** (12-bit PQ in BT.2020, a fraction of a PNG's size; HDR PNG without libavif) next to an SDR PNG with the highlights rolled off, and **screenshots into the clipboard** (X11 and Wayland) |
| HDR calibration | | **[Test patterns in the settings menu](#hdr-calibration)** for your screen's peak brightness and paper white, which Auto HDR and `hdrtonemap` then use |
| Calibrated screens | Games ignore the screen's profile | **[`screenProfile`](#screen-color-profile)**: your monitor's ICC profile (or a 3D LUT) for every game, per monitor |
| Sharing settings | Copy the config by hand | **[`vkpost presets export` and `import`](#sharing-presets)**: a preset as one file with the shaders it needs, and tested presets that come with vkPost |
| Debanding | vkBasalt's 2018 deband, banding in dark scenes | Deband 3.1's detection (contrast and brightness aware), finer dithering only where it changed pixels |
| LUTs | Banding in smooth gradients (8-bit interpolation of the GPU) | Interpolated in the shader in full precision (tetrahedral) and dithered |
| Built-in effects in HDR games | Clip highlights to SDR white | **Every effect works in HDR10 and scRGB**, nothing clipped, checked in CI |
| How expensive each effect is | | **GPU time of each effect on screen** (`showTimings`) |
| When the game gets too slow | | **[The performance mode](#performance-mode)** leaves out the most expensive effects below a frame rate you choose, and brings them back |
| Key bindings | One key, X11 only | Key combinations, e.g. `Ctrl+F12`, and a reload key, on X11 **and native Wayland** |
| Mistakes in the config | Nothing happens | A message in the game: `casSharpnes isn't a setting, casSharpness is` |
| Presets | One set of settings | `[sections]` in the config, **switched in game** with `presetKey` |
| Per-game settings | A config in the game's folder | `~/.config/vkPost/apps/<game>.conf`, found by executable name, also for Proton/Wine games |
| Comparing | Toggle on and off | **Before/after split view**, or hold the toggle key to see the original |
| Control from outside the game | | **`vkpost toggle`, `vkpost preset next`, `vkpost status`** (for scripts, controller buttons, keyboard shortcuts) and a **Steam Deck plugin** for Decky Loader |
| Getting ReShade shaders | Download them yourself | **`vkpost shaders install`** downloads the tested collections, and games find their shaders by file name |
| Screenshots | | **PNG with the effects**, optionally also without, from a key (also HDR and 10-bit swapchains) |
| Feedback in game | None, check the terminal | **On-screen messages**: on/off, presets, reloads, screenshots and effects that failed to load |
| Excluding games when enabled globally | | `bypassApps = steamwebhelper:obs` or `bypass = on` per game |
| When a game has no effects | Search the terminal's output | **[`vkpost doctor`](#check-your-setup)** checks the installation, the driver, the config and the game, and says what to do |
| When something fails or crashes in it | | **The game goes on**: vkPost turns itself off and writes a crash log, see [Crashes](#crashes) |
| ReShade compiler | ReShade 4.x | **ReShade 6.9.1** (latest), tested in CI with SweetFX, prod80, qUINT, FXShaders, AstrayFX, iMMERSE, Lilium's HDR shaders and CRT-Royale, and fuzzed |
| ReShade compute shaders, 1D and 3D textures | No | **Yes**, in Vulkan and OpenGL games |
| Web browsers | Not Firefox (OpenGL) | **[Firefox and Chrome](#web-browsers)**, tested in CI |
| RetroArch shaders (`.slangp`) | No | **Yes**, with [librashader](#retroarch-shaders): CRT-Royale, crt-geom, NTSC and the rest of RetroArch's slang shaders, parameters changed live |
| ReShade passes that discard pixels or blend with the screen | Show old frames there | Work as in ReShade |
| Several shader collections | One include and texture path | `:`-separated paths, `**` searches subfolders |
| ReShade shader settings in the config | Single values | Single values, vectors (`Tint = 1.0,0.8,0.6`) and on/off switches, also per shader (`Vibrance.Vibrance = 0.3`) |
| ReShade presets | | **`ReShadePreset.ini` files used as they are**, with their order, settings and preprocessor definitions, and `Technique@File.fx` for files with several techniques |
| Config after installing from the AUR | Copy the example yourself | Ready to use in `/etc/vkPost.conf`, set up for reshade-shaders-git |
| Steam Deck / distros without a package | Build it yourself | [`install.sh`](#-steam-deck-and-other-distros), no root needed |
| Existing `vkBasalt.conf` (e.g. from GOverlay) | | Used automatically if you have no `vkPost.conf` of your own |
| Validation | | Tested in CI with the Vulkan validation and synchronization validation layers, AddressSanitizer and UndefinedBehaviorSanitizer, headless stress tests and a fuzzer for the config and LUT parsers |

vkPost also fixes bugs inherited from vkBasalt: Vulkan synchronization (depth buffer, multiple swapchains, ReShade passes and mipmaps, ReShade settings written while the GPU still read them), a use-after-free when a game closes its device, garbage clear values in ReShade passes, and devices created by DXVK, VKD3D-Proton and most engines (`VkPhysicalDeviceFeatures2`) got an invalid feature setup. It no longer blocks other game threads while waiting for vsync, and submits its work on the game's own present queue.

---------------------------------------------------------

## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> How To Install

> [!IMPORTANT]
> vkPost's settings are in a config file, `vkPost.conf`. Where it comes from depends on how you install vkPost:
> - **AUR, the prebuilt pacman packages and the Fedora, openSUSE, Debian and Ubuntu packages**: installed for you as `/etc/vkPost.conf`
> - **Steam Deck installer**: installed for you as `~/.config/vkPost/vkPost.conf`
> - **Flatpak**: works with default settings, or with your `~/.config/vkPost/vkPost.conf`
> - **Building from source**: download the [default config](https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/config/vkPost.conf) and save it as `~/.config/vkPost/vkPost.conf`, or in one of the other [locations](#-configure)
>
> Already using vkBasalt? Your `vkBasalt.conf` works too, see [Switching From vkBasalt](#switching-from-vkbasalt).

**Copy the command for your system and paste it into a terminal.** Each one installs the newest release, for 64 and 32-bit games, so there's no version to look up or file to download by hand. To update, run the same command again (the AUR, Nix and Gentoo have their own way, below).

<!-- The "install-command" comments name the blocks that tests/test-install-commands.sh runs in each system's container
     (.github/workflows/install-commands.yml). tests/check-readme-links.sh checks that they find the release's files, have
     no version typed in, and are the same on the website (site/index.html). They ask for the list of releases and take
     the first files that fit, not for the latest release: a release has no files yet while its workflow builds them. -->

### <img style="width: 30px; height: 30px;" src="misc/ArchLinuxLogo.svg"> Arch/Arch Based Distros:
The 32-bit package needs the [multilib](https://wiki.archlinux.org/title/Official_repositories#multilib) repository, which Steam needs as well.

#### AUR
<!-- install-command: aur -->
```sh
yay -S vkpost lib32-vkpost
```
From then on vkPost updates with the rest of your system (`yay`). Another AUR helper, like `paru`, takes the same options. The packages: [vkpost](https://aur.archlinux.org/packages/vkpost) (64-bit), [lib32-vkpost](https://aur.archlinux.org/packages/lib32-vkpost) (32-bit).

The `vkpost` package installs the default config to `/etc/vkPost.conf`, with `reshadeIncludePath` and `reshadeTexturePath` already set for [reshade-shaders-git](https://aur.archlinux.org/packages/reshade-shaders-git). `lib32-vkpost` uses the same file.
- Edit `/etc/vkPost.conf` (as root) to change the settings for all users. Pacman keeps your changes when updating and saves a newer default config next to it as `/etc/vkPost.conf.pacnew`.
- Or copy it to `~/.config/vkPost/vkPost.conf` for settings of your own, that file is used instead and needs no root.

#### Pacman from binary
The prebuilt packages of the release, without the AUR and without building anything:
<!-- install-command: arch -->
```sh
cd "$(mktemp -d)" &&
curl -fL --remote-name-all $(curl -fsL https://api.github.com/repos/KowabungaOfficial/vkPost/releases | grep -om2 'https://[^"]*Arch[^"]*\.pkg\.tar\.zst') &&
sudo pacman -U *.pkg.tar.zst
```
Like the AUR package, these install the default config to `/etc/vkPost.conf`.

### <img style="width: 30px; height: 30px;" src="misc/FedoraLogo.svg"> <img style="width: 30px; height: 30px;" src="misc/OpenSUSELogo.svg"> Fedora and openSUSE (.rpm)
Fedora:
<!-- install-command: fedora -->
```sh
sudo dnf install $(curl -fsL https://api.github.com/repos/KowabungaOfficial/vkPost/releases | grep -om2 'https://[^"]*Fedora-openSUSE[^"]*\.rpm')
```
openSUSE Tumbleweed:
<!-- install-command: opensuse -->
```sh
sudo zypper install --allow-unsigned-rpm $(curl -fsL https://api.github.com/repos/KowabungaOfficial/vkPost/releases | grep -om2 'https://[^"]*Fedora-openSUSE[^"]*\.rpm')
```
The packages are built on Fedora 44 and tested on Fedora 44, the newest Fedora and openSUSE Tumbleweed. On Fedora's atomic desktops (Bazzite, Silverblue, Kinoite) use the [installer](#-steam-deck-and-other-distros) below. The default config is `/etc/vkPost.conf`; your changes to it are kept when updating. To remove vkPost: `sudo dnf remove vkpost vkpost-32bit` or `sudo zypper remove vkpost vkpost-32bit`.

### <img style="width: 30px; height: 30px;" src="misc/DebianLogo.svg"> <img style="width: 30px; height: 30px;" src="misc/UbuntuLogo.svg"> Debian and Ubuntu (.deb)
Also for distributions based on them, like Linux Mint and Pop!_OS:
<!-- install-command: debian -->
```sh
sudo dpkg --add-architecture i386 && sudo apt update; cd "$(mktemp -d)" &&
wget $(wget -qO- https://api.github.com/repos/KowabungaOfficial/vkPost/releases | grep -om2 'https://[^"]*Debian-Ubuntu[^"]*\.deb') &&
sudo apt install ./*.deb
```
The packages are built on Debian 12 and tested on Debian 12 and 13 and Ubuntu 22.04 and 24.04. The default config is `/etc/vkPost.conf`; apt asks before replacing your changes to it. To remove vkPost: `sudo apt remove vkpost vkpost:i386`.

### <img style="width: 30px; height: 30px;" src="misc/SteamLogo.svg"> Steam Deck And Other Distros
On the Steam Deck switch to Desktop Mode and open Konsole. On any other distribution open a terminal:
<!-- install-command: installer -->
```sh
curl -fsSL https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install.sh | bash
```
The installer puts vkPost into your home folder (`~/.local`), for both 32 and 64-bit games. It needs no root and survives SteamOS updates. On ARM64 (aarch64) computers it installs the ARM64 build, there for 64-bit programs. It needs glibc 2.35 or newer: SteamOS 3, Ubuntu 22.04 and later (Linux Mint 21, Pop!_OS 22.04), Debian 12 and later, current Fedora, Arch and openSUSE Tumbleweed. On older systems the installer stops and says so.

Then add the launcher to the launch options of a game, with the full path the installer shows, e.g. `/home/deck/.local/bin/vkpost %command%` (see [Steam](#-steam) below). The config is in `~/.config/vkPost/vkPost.conf`. Running the installer again updates vkPost and keeps your config.

To remove it again (your config is kept, the compiled shaders in `~/.cache/vkPost` are removed):
```sh
curl -fsSL https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install.sh | bash -s -- --uninstall
```
Without the network: `vkPost-<version>-SteamDeck-Linux.tar.gz` (on ARM64: `vkPost-<version>-Linux-ARM64.tar.gz`) from the [releases](https://github.com/KowabungaOfficial/vkPost/releases/latest) has the same `install.sh` with everything it installs.

### <img style="width: 45px; height: 45px;" src="misc/FlatpakLogo.svg">Flatpak (Flatpak Steam, Faugus Launcher and other Flatpak apps)
For Steam, Faugus Launcher, Heroic, Lutris and other launchers that are installed as Flatpaks:
<!-- install-command: flatpak -->
```sh
curl -fsSL https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install-flatpak.sh | bash
```
Close the launchers completely and start them again. From then on it's the same as everywhere else, for 64 and 32-bit games:

| App | Where | What |
|---|---|---|
| Steam | the game's `Properties` > `Launch Options` | `vkpost %command%` |
| Faugus Launcher | the game's `Launch Arguments` | `vkpost` |
| Heroic | the game's `Settings` > `ADVANCED` > `Wrapper` | `vkpost` |
| Lutris | the game's `Configure` > `System options` > `Command prefix` | `vkpost` |

Your config is `~/.config/vkPost/vkPost.conf` as usual, with your settings for single games in `~/.config/vkPost/apps`, and the shaders from `vkpost shaders install`. The same files work for all launchers, Flatpak or not. Without a config vkPost uses its default settings (CAS sharpening, like the [default config](config/vkPost.conf)).

- Run the command again to update vkPost, and after you have installed another launcher. For an app that it doesn't know, add its ID: `curl -fsSL https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install-flatpak.sh | bash -s -- org.example.App`
- An app that already has a config of its own in `~/.var/app/<app id>/config/vkPost` keeps using that one. Move it away and run the command again to use your normal one.
- The app's runtime has to be freedesktop 26.08 or based on it (like GNOME 51). The command says so if it isn't.
- ReShade shaders, textures and LUTs in other folders: Faugus Launcher and Lutris can read your home folder, the others need a permission, e.g. `flatpak override --user --filesystem=~/reshade-shaders:ro com.valvesoftware.Steam`

What it does: Flatpak apps can't use a vkPost installed on the system. They get vkPost's extension, `org.freedesktop.Platform.VulkanLayer.vkPost`, which has the `vkpost` command. Then the command's folder is added to the launchers' list of folders with commands (`PATH`), and those that can't read your home folder may read `~/.config/vkPost` and `~/.local/share/vkPost`. These are Flatpak's own settings for your user, Flatseal shows them. Without them the command only works with its full path, `/usr/lib/extensions/vulkan/vkPost/bin/vkpost`.

To remove all of it (your config is kept):
```sh
curl -fsSL https://raw.githubusercontent.com/KowabungaOfficial/vkPost/main/install-flatpak.sh | bash -s -- --uninstall
```

### <img style="width: 30px; height: 30px;" src="misc/NixOSLogo.svg"> NixOS And Nix
The repository is a Nix flake. Its `vkpost` package has the 64-bit and, on x86_64, the 32-bit layer, the OpenGL library and the launcher. With Nix on any distribution, from the newest code:
<!-- install-command: nix -->
```sh
nix --extra-experimental-features 'nix-command flakes' profile install --refresh github:KowabungaOfficial/vkPost
```
`nix profile upgrade vkpost` updates it. To only try it, in a shell: `nix shell github:KowabungaOfficial/vkPost`.

On NixOS add the flake as an input of your configuration and the package to your system, and to Steam's runtime so that Steam's games see it:
```nix
# flake.nix: inputs.vkpost.url = "github:KowabungaOfficial/vkPost";
environment.systemPackages = [ inputs.vkpost.packages.${pkgs.stdenv.hostPlatform.system}.vkpost ];
programs.steam.extraPackages = [ inputs.vkpost.packages.${pkgs.stdenv.hostPlatform.system}.vkpost ];
```
The default config is in the package (`etc/vkPost.conf`), your own goes into `~/.config/vkPost/vkPost.conf`. For 32-bit OpenGL games point the launcher at the 32-bit library: `VKPOST_GL_LIBRARY=$(nix build --print-out-paths github:KowabungaOfficial/vkPost#vkpost-32bit)/lib/vkpost/libvkpost-gl.so`.

### <img style="width: 30px; height: 30px;" src="misc/GentooLogo.svg"> Gentoo
<!-- install-command: gentoo -->
```sh
sudo git clone --depth 1 https://github.com/KowabungaOfficial/vkPost.git /var/db/repos/vkpost
sudo mkdir -p /etc/portage/repos.conf /etc/portage/package.accept_keywords /etc/portage/package.use
printf '[vkpost]\nlocation = /var/db/repos/vkpost/packaging/gentoo\n' | sudo tee /etc/portage/repos.conf/vkpost.conf
echo "media-libs/vkpost ~amd64" | sudo tee /etc/portage/package.accept_keywords/vkpost
echo "media-libs/vkpost abi_x86_32 wayland" | sudo tee /etc/portage/package.use/vkpost
sudo emerge --ask --autounmask-continue media-libs/vkpost
```
That adds `packaging/gentoo`, a small overlay with the ebuild `media-libs/vkpost` (the release and `-9999` from git), for 64 and 32-bit games (`abi_x86_32`) and with the USE flags `wayland` and `opengl` (default on). The default config is `/etc/vkPost.conf`. To update:
```sh
sudo git -C /var/db/repos/vkpost pull && sudo emerge --ask --update media-libs/vkpost
```

### <img style="width: 30px; height: 30px;" src="misc/LinuxTuxLogo.svg"> Other Distros
Use the [installer](#-steam-deck-and-other-distros) or build it [from source](#-building-from-source-and-debugging). Packagers for other distributions are very welcome: [packaging/README.md](packaging/README.md) has what the repository already has for them.

### Checking Downloads
Every release has a `SHA256SUMS` file, and every file of a release has a signed record from GitHub that it was built by this repository's release workflow from the release's commit. To check a download, put it in a folder with `SHA256SUMS` and run:
```ini
sha256sum -c SHA256SUMS --ignore-missing
```
or check the signature with the [GitHub CLI](https://cli.github.com/):
```ini
gh attestation verify vkPost-*-SteamDeck-Linux.tar.gz --repo KowabungaOfficial/vkPost
```

---------------------------------------------------------

## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> How To Enable

### <img style="width: 30px; height: 30px;" src="misc/TerminalLogo.svg"> Standard
Start the game with the `vkpost` launcher. It works for every game, Vulkan, DirectX through DXVK and VKD3D-Proton, and OpenGL, and the effects come from whatever the game draws with:
```ini
vkpost yourgame
```

For Vulkan and DirectX games the environment variable works as well (it's also what tools like GOverlay set):
```ini
ENABLE_VKPOST=1 yourgame
```
It doesn't reach OpenGL games, see [why](#why-doesnt-enable_vkpost1-work-for-opengl-games).

If you've enabled vkPost globally with `ENABLE_VKPOST=1`, you can disable it for a specific application using:

```ini
DISABLE_VKPOST=1 yourgame
```

### <img style="width: 30px; height: 30px;" src="misc/SteamLogo.svg"> Steam
With Steam, edit your launch options (right click the game > Properties > Launch Options) and add:
```ini
vkpost %command%
```
That's the same for native and Proton games, Vulkan, DirectX and OpenGL. With the [portable install](#-steam-deck-and-other-distros) use the full path the installer shows, e.g. `/home/deck/.local/bin/vkpost %command%`. `ENABLE_VKPOST=1 %command%` works too, for Vulkan and DirectX games, but not for [supersampling](#supersampling) in Windows games. For Flatpak Steam, install vkPost [for Flatpak](#flatpak-flatpak-steam-faugus-launcher-and-other-flatpak-apps).

Together with MangoHud (the order doesn't matter, MangoHud is drawn over the effects):
```ini
mangohud vkpost %command%
```

### <img style="width: 30px; height: 30px;" src="misc/LutrisLogo.svg"> Lutris
With Lutris, right click on a game, press `Configure` and go to the `System options` tab (with `Show advanced options` on). Put `vkpost` into `Command prefix`.

Or, for Vulkan and DirectX games, scroll down to `Environment variables`, press `Add`, and add `ENABLE_VKPOST` under `Key` and `1` under `Value`.

### <img style="width: 35px; height: 35px;" src="misc/HeroicGamesLauncherLogo.svg">Heroic Games Launcher
With Heroic Games Launcher, add `vkpost` as a wrapper: for one game right click it > `Settings` > `ADVANCED` tab > `Wrapper`, for all games `Settings` > `Game Defaults` > `ADVANCED` tab > `Wrapper`. With the portable install use the full path, e.g. `/home/deck/.local/bin/vkpost`. For the Flatpak version of Heroic, install vkPost [for Flatpak](#flatpak-flatpak-steam-faugus-launcher-and-other-flatpak-apps).

Or, for Vulkan and DirectX games, set the environment variable:

For All Games:
1. Go to `Settings` tab, then click `Game Defaults`
2. Go to `ADVANCED` tab and scroll down to `Environment Variables`
3. Add `ENABLE_VKPOST` to `Variable Name` and `1` to `Value`

Per Game Basis
1. Right click on a game, then click on `Settings`
2. Go to `ADVANCED` tab and scroll down to `Environment Variables`
3. Add `ENABLE_VKPOST` to `Variable Name` and `1` to `Value`

### Check Your Setup

```sh
vkpost doctor                  # the installation, the driver, the config and the last games
vkpost doctor "Hades"          # why this game has no effects
```

`vkpost doctor` says what is wrong and what to do about it: vkPost or its 32-bit version missing for the Vulkan loader or for OpenGL games, two installations or two versions, a missing Vulkan driver (also the 32-bit one), effects in the config whose files are gone, variables that turn vkPost off. For a game, by the name of its program or a part of its name on Steam, it says whether vkPost was ever loaded into it, when, with which version, driver and effects, what failed, and what to change in its Steam launch options. Games leave that record in `~/.cache/vkPost/games` when they start (a small text file per game, nothing leaves your computer).

`vkpost doctor --report` prints the same with the versions of your system, the config and the last crash log as text for a [bug report](https://github.com/KowabungaOfficial/vkPost/issues/new/choose), without your user name.

### OpenGL Games
OpenGL games (native Linux games, Minecraft, emulators, older games through Wine without DXVK) work with the `vkpost` launcher, with the same config, effects, ReShade shaders, keys, presets, on-screen messages, screenshots and before/after view as Vulkan games, and with [upscaling](#upscaling), [supersampling](#supersampling), [frame generation](#frame-generation), black frames and the CRT beam. The launcher loads vkPost's OpenGL library into the game, which draws the effects right before each frame is shown, in the game's own OpenGL context, leaving the game's OpenGL state as it was. It needs OpenGL 4.3, which every current Mesa and NVIDIA driver has, or OpenGL ES 3.2 for OpenGL ES games, and works with GLX and EGL, X11 and native Wayland, and games that load OpenGL themselves like SDL games do.

OpenGL ES games get everything desktop OpenGL games get: the built-in effects and ReShade shaders (compiled to GLSL ES), compute shaders, depth and GPU times. ES has no 1D textures, so ReShade's 1D textures are 2D textures one texel high there, and storage textures in other formats than RGBA8, RGBA16F, RGBA32F and the 32-bit ones need the driver's `GL_NV_image_formats` (Mesa has it). The one thing GLSL ES can't do is read and write an RGBA8 storage texture in the same pass, which Lilium's HDR analysis does; vkPost says so in the log and runs the other effects.

When a game's OpenGL runs on Vulkan with Mesa's Zink driver (the default on some drivers, like NVK), the Vulkan layer applies the effects and the OpenGL library stays out of the way, so they're applied once.

`vkpost --zink %command%` makes the game's OpenGL run on Zink and applies the Vulkan layer, without the OpenGL library. That's for OpenGL games the OpenGL library doesn't work with, such as games on a driver older than OpenGL 4.3 (or OpenGL ES 3.2); it needs Mesa with Zink and a Vulkan driver.

The launcher sets `ENABLE_VKPOST=1` and puts `/usr/$LIB/libvkpost-gl.so` in front of `LD_PRELOAD`: the dynamic loader picks the 64 or 32-bit library for every program. `VKPOST_GL_DLSYM=0` turns off the hook of `dlsym` (how SDL and Wine find OpenGL's functions), should a program not get along with it.

### Web Browsers
Videos, browser games and every other page get the effects too ([vkBasalt#236](https://github.com/DadSchoorse/vkBasalt/issues/236)). They apply to the whole window, the browser's toolbars included.

* **Firefox:** `vkpost firefox`, on X11 and Wayland. Firefox draws pages with OpenGL on most GPUs, which the OpenGL library puts the effects on. If `about:support` says "WebRender (Software)" under Compositing, Firefox draws without the GPU and there's nothing to put the effects on: set `gfx.webrender.all` to `true` in `about:config`.
* **Chrome, Chromium and browsers and apps built on them (Brave, Vivaldi, Edge, Electron apps):** `vkpost google-chrome --ozone-platform=x11`. They draw with OpenGL; with `--use-vulkan --enable-features=Vulkan,VulkanFromANGLE,DefaultANGLEVulkan --use-angle=vulkan` they draw with Vulkan, and the Vulkan layer applies the effects. `--ozone-platform=x11` is for Wayland sessions (the browser then runs on XWayland): as a Wayland program it hands its pictures to the compositor without showing them in a window of its own, where vkPost would put the effects on them.
* The snap packages (Ubuntu's Firefox and Chromium) can't load vkPost: a snap only sees its own files. Mozilla's and Google's packages work.

A per-browser config goes into `~/.config/vkPost/apps/` with the name `vkpost status` shows, e.g. `firefox-bin.conf` or `chrome.conf`. CI runs Firefox and Chrome with vkPost (Chrome with its sandbox too, in OpenGL and Vulkan).

### Configuration Environment Variable
To override config options for one game use `VKPOST_CONFIG` (`VKBASALT_CONFIG` works too). Options are separated by `;` and effects by `:`, for example:

```ini
VKPOST_CONFIG="effects=smaa:cas;casSharpness=1.0" %command%
```

---------------------------------------------------------

## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> Configure

Settings like the CAS sharpening strength are set in the config file. Every option is explained in the [default config](config/vkPost.conf).

**Changes apply while the game is running**: save the file and vkPost reloads it and rebuilds the effects, usually in a few milliseconds. This works with editors that save by replacing the file too. It can be turned off with `reloadOnConfigChange = False`, and `reloadKey` sets a key to reload by hand.

The config file is searched for in the following locations, the first one found is used:
* a file set with the environment variable `VKPOST_CONFIG_FILE=/path/to/vkPost.conf`
* `vkPost.conf` in the working directory of the game (useful for per game configs)
* `$XDG_CONFIG_HOME/vkPost/vkPost.conf` or `~/.config/vkPost/vkPost.conf` if `XDG_CONFIG_HOME` is not set (in a Flatpak app: `~/.var/app/<app id>/config/vkPost/vkPost.conf`, then `~/.config/vkPost/vkPost.conf` if the app can read it)
* `$XDG_DATA_HOME/vkPost/vkPost.conf` or `~/.local/share/vkPost/vkPost.conf` if `XDG_DATA_HOME` is not set
* your vkBasalt config, in the same places (`VKBASALT_CONFIG_FILE`, `vkBasalt.conf`, `~/.config/vkBasalt/vkBasalt.conf`, ...), e.g. one written by GOverlay
* `/etc/vkPost.conf` (installed by the Arch packages)
* `/etc/vkPost/vkPost.conf`
* `/usr/share/vkPost/vkPost.conf`
* a system-wide vkBasalt config (`/etc/vkBasalt.conf`, ...)

**Settings that do nothing are told**: a name that is none of vkPost's settings but nearly one (`casSharpnes`), or a value that a setting can't have (`casSharpness = 0,8`, `osdPosition = middle`), shows a message in the game when it starts and when the config is saved, with what was probably meant. `vkpost doctor "the game's name"` lists them afterwards, and `vkpost set` says it right away.

Your own configs always come before the system-wide ones, so a `~/.config/vkPost/vkPost.conf` or a vkBasalt config of yours is used even when the AUR package's `/etc/vkPost.conf` is installed. To see which file is used, start the game with `VKPOST_LOG_LEVEL=info`, vkPost prints `config file: ...`.

### Per-Game Configs

A config in `~/.config/vkPost/apps/<game>.conf` (or `/etc/vkPost/apps/<game>.conf`) overrides options of the main config for one game, so the main config can keep the shader paths and the per-game config only says what is different:

```ini
# ~/.config/vkPost/apps/Cyberpunk2077.conf
effects = smaa:cas
casSharpness = 0.8
```

`<game>` is the name of the executable: `vkcube` for `/usr/bin/vkcube`, and for Proton and Wine games the Windows executable without `.exe`, e.g. `Cyberpunk2077` for `Cyberpunk2077.exe`. Upper and lower case both work (`cyberpunk2077.conf`). Start the game with `VKPOST_LOG_LEVEL=info` and vkPost prints `application: <name>`; `VKPOST_APP_NAME=name` sets the name by hand. A per-game config is reloaded when saved and picked up when created while the game runs. `VKPOST_CONFIG` still overrides both files.

### Presets

Presets are named sets of options to switch between while playing. A `[name]` line starts a preset, and every option after it belongs to that preset until the next one, so presets go at the end of the file. Options a preset doesn't set come from the rest of the config:

```ini
effects = cas
presetKey = End
preset = sharp     # optional: the preset to start with

[sharp]
effects = smaa:cas
casSharpness = 1.0

[cinematic]
effects = deband:color:vignette
colorContrast = 1.1
vignette = /opt/reshade/shaders/Vignette.fx
```

`presetKey` goes through `sharp`, `cinematic` and back to the settings without a preset. Per-game configs can have presets too, they are added to the main config's (a preset with the same name in both is merged). The active preset is kept when the config is reloaded.

### Sharing Presets

A preset can be shared as one file, and vkPost comes with presets ready to import:

```sh
vkpost presets list                       # your config's presets, and the ones that come with vkPost
vkpost presets import sharpen             # adds [sharpen] to your vkPost.conf, then: vkpost preset sharpen
vkpost presets import retro-crt --install-shaders   # downloads the CRT-Royale shaders it needs too
vkpost presets export mylook mylook.conf  # [mylook] of your config, to share
vkpost presets import mylook.conf --as theirs
```

| Preset | |
|---|---|
| `sharpen` | Sharper textures for games blurred by their TAA or upscaling: CAS, without halos |
| `clean-aa` | Smooth edges for games with no or poor anti-aliasing: SMAA, then a little sharpening |
| `vivid` | Livelier colors, like digital vibrance |
| `cinematic` | A film look: warmer colors, more contrast, a soft vignette and fine grain |
| `old-games` | Older games with banding and jaggies: deband, SMAA, RCAS |
| `colorblind-protanopia`, `-deuteranopia`, `-tritanopia` | Colors that are easier to tell apart |
| `autohdr` | HDR for SDR games on an HDR screen |
| `performance` | More frames on a slower GPU: the game renders at 67% and FSR 1 upscales it |
| `retro-crt` | The look of a CRT for retro and pixel art games, with CRT-Royale |

An exported file has the preset's options and the ones of the settings outside of the presets that its effects use (the effects, their shader files and settings), and leaves out what belongs to you and your computer: keys and buttons, folders, the screen's brightness and profile, the frame rate limit. The shader collections it needs are listed in it (`# needs: SweetFX`), so that `vkpost presets import` can say which are missing, or download them with `--install-shaders`. Importing adds the options as a `[name]` section of your config (`~/.config/vkPost/vkPost.conf`, made from the system's if you have none), replacing a preset of that name. The presets that come with vkPost are in `/usr/share/vkPost/presets` (or `~/.local/share/vkPost/presets` with `install.sh`); each runs in vkPost's tests.

### Settings App

`vkpost-settings`, or "vkPost" in your desktop's menu, sets vkPost up outside of the game: pick a game, choose its effects, save. No config file to edit.

![The settings app: the games at the left, the effects of one of them with the options of the sharpening at the right](misc/screenshots/settings-app.png)

* The list has the games that were started with vkPost, with their names from Steam, and the ones with a config of their own. "+" adds another.
* "All games" is your `vkPost.conf`. A game follows it until you change something for that game, which goes into its [own config](#per-game-configs); the arrow next to an option takes that back.
* Effects are added, moved, removed and set with sliders: the built-in ones, installed ReShade shaders, and shader or preset files (ReShade, RetroArch).
* A game that runs gets the changes when you save. Comments, presets and everything the app doesn't know stay in the file as they are.
* "Check" shows what [`vkpost doctor`](#check-your-setup) says about the game.

It is in the packages and the Steam Deck installer (not in the Flatpak extension) and needs GTK 4 and libadwaita for Python. The Debian, Ubuntu, Fedora and openSUSE packages bring them along; on Arch they are optional dependencies (`sudo pacman -S --needed python-gobject gtk4 libadwaita`). `vkpost gui Cyberpunk2077` opens it with that game.

### Settings Menu

`menuKey` (`End` by default) opens a menu of the settings of the effects in use: the built-in effects' options, the uniforms of ReShade shaders with their names, ranges and steps from the shader (`ui_label`, `ui_min`, `ui_max`, `ui_step`, `ui_items`, `ui_tooltip`), and the parameters of [RetroArch presets](#retroarch-shaders). Under "vkPost" at the end are settings for every game, like the [frame rate limit](#frame-rate-limit), the [depth buffer](#depth-buffer), [upscaling](#upscaling), [supersampling](#supersampling) and the [frames shown in between](#frame-generation). Below them is the effect chain, where effects are added, moved and removed.

![The settings menu with the built-in effects smaa, cas and color, casSharpness selected and a changed smaaDepthThreshold marked with a red star](misc/screenshots/menu-built-in-effects.png)

| A ReShade shader (prod80's contrast, brightness and saturation) | A RetroArch preset (crt-geom) | An OpenGL game |
|---|---|---|
| ![The menu with the settings of a ReShade shader, by their labels from the shader](misc/screenshots/menu-reshade-shader.png) | ![The menu with the parameters of RetroArch's crt-geom preset over the curved CRT picture](misc/screenshots/menu-retroarch-preset.png) | ![The menu in an OpenGL program, with cas and color](misc/screenshots/menu-opengl-game.png) |

* **Up/Down** select a setting, **PgUp/PgDn** jump to the previous or next effect.
* **Left/Right** change it, with **Shift** ten steps at a time. Held down, the keys repeat. The effect is built again with the new value right away, the others stay as they are.
* **Backspace** sets it back to its default, **Enter** saves all changed settings into the config file.
* The effect chain at the end lists the effects in their order (`1. smaa`, `2. cas`, ...). **Left/Right** on one moves it up or down the chain, **Backspace** removes it. On **`+ add`**, **Left/Right** pick from the built-in effects and the ReShade shaders vkPost finds (`reshadeIncludePath`, the folders of [`vkpost shaders`](#reshade-fx-shaders)), with **Shift** ten at a time, and **Enter** adds it at the end. The chain is built again at once; Enter on a setting saves the new `effects` line with the rest (and `Vibrance = Vibrance.fx` for a shader that needs it).
* `menuKey` closes the menu. Changes that weren't saved stay until the game ends or the config is reloaded with other values, marked `*` in the menu.
* **The mouse**: a click on a row selects it, a click on the selected row changes it like Right (the next value, an effect one down, adds the effect on `+ add`), a right click like Left, and the wheel moves the selection. A click on the line with the save key saves. It works on X11 and XWayland (with XInput 2 for the wheel and clicks shorter than a frame, which every desktop has) and in native Wayland windows, also on screens with a scale.
* **The language** of the menu and the messages follows the system's (`LANG`), or `language = de` (English `en`, Spanish `es`, Portuguese `pt`, French `fr`, German `de`, Italian `it`). Setting names stay the config's, so that what the menu shows is what goes into the file, and the log keeps errors in English.

Saving keeps the rest of the file as it is: comments, the order, other options. An option that is already there gets its new value, one that is only there commented out (`#lutDither = on`) is uncommented, and others are added at the end. With a preset active they go into the preset's section. A per-game config is written if the game has one. A config that can't be written, like the system-wide `/etc/vkPost.conf` of a package, is copied to `~/.config/vkPost/vkPost.conf` with the changes.

A RetroArch preset's parameters are saved as `<effect>.<PARAMETER>`, e.g. `crt.CRT_GAMMA = 2.4`. A ReShade shader's settings are saved as `<effect>.<uniform>`, e.g. `Vibrance.Vibrance = 0.3` for `effects = Vibrance`. That's for this shader only, and it wins over a ReShade preset's value and over `Vibrance = ...` without the effect's name (vkBasalt's way, which still works and sets every shader's uniform of that name).

**The game doesn't get the menu's keys and clicks** while the menu is open, on X11, XWayland (all Proton and Wine games by default) and in native Wayland windows (`PROTON_ENABLE_WAYLAND=1`, some native games): the arrow keys, `Enter` and the others the menu uses go to vkPost only, and so does the mouse over the game's window, which has a pointer there even if the game hides it. Every other key still reaches the game, and so do the desktop's shortcuts. The controller is vkPost's too as long as the menu is open, if it's [used for the menu](#controller-buttons). `menuBlocksGame = off` lets the game have all of it as well.

One thing can't be taken away on X11 and XWayland: a game that holds the mouse itself (the camera of a first-person game) still gets its movements and clicks, so open the game's own pause menu first. In native Wayland windows the camera stays still too, and the mouse works in the menu: vkPost draws a pointer for it there.

### Before/After View, Screenshots And Messages

* **`splitKey`** shows the frame without effects left of a line and with effects right of it, labeled "original" and "vkPost". `splitPosition` moves the line (0.0 to 1.0) and `splitViewOnLaunch = on` starts with it.
* **`toggleMode = hold`** makes the toggle key switch the effects only while it is held, for a quick look at the original.
* **`screenshotKey`** saves the frame with the effects as a PNG in `screenshotDir` (default: your pictures folder + `/vkPost`, e.g. `~/Pictures/vkPost/Cyberpunk2077_2026-12-24_18-30-05-123.png`). With `screenshotOriginal = on` the frame without effects is saved next to it (`..._original.png`), for comparisons. On-screen messages are never in screenshots. The PNG is written on a separate thread. Frames of HDR games (HDR10 and scRGB) are saved twice: as an HDR AVIF (`..._hdr.avif`, 12-bit PQ in BT.2020 with its content light level, which HDR viewers, browsers and image editors show as HDR, a fraction of the size of an HDR PNG) and as an SDR PNG for everything else, with highlights rolled off instead of clipped. The AVIF needs libavif 1.x with an AV1 encoder installed; without it, and in games that run in Steam's Linux runtime container (most Proton games) when the container has no libavif, the HDR file is an HDR PNG (`..._hdr.png`, 16-bit PQ with the `cICP` and `cLLi` chunks). `screenshotHdrFormat = png` always saves the PNG, `screenshotHdr = off` only the SDR one. `screenshotClipboard = on` also puts the screenshot (the PNG with the effects) into the clipboard, on X11 (also XWayland) and Wayland, ready to paste into a chat; it stays there while the game runs, or as long as a clipboard manager keeps it. With [Auto HDR](#auto-hdr) the screenshot is the SDR picture with the effects, before the conversion to HDR. `screenshotAtFrame = 300:600` takes screenshots at those frames, e.g. to compare presets in a script.
* **On-screen messages**, in vkPost's red and white like the logo, show what happens: effects on/off, the preset and its effects, reloads, screenshots, and effects that failed to load (also at startup, the most common reason for "vkPost does nothing"). `osd = off` turns them off, `osdDuration`, `osdPosition` (`top-left`, `top-right`, `bottom-left`, `bottom-right`) and `osdScale` change them, `osdOnLaunch = on` shows the effects when the game starts.
* **GPU times**: `showTimings = on` shows how long each effect takes on the GPU, averaged over half a second, below the messages; `timingsKey` shows and hides them in game. Vulkan games measure them with timestamp queries and OpenGL games with timer queries, read a few frames later so that the game never waits for them.

![The before/after view: the original in color left of a red line, with effects (gray) right of it, labeled original and vkPost, and the message vkPost 1.0.0: color at the top left](misc/screenshots/before-after-view.png)

These are drawn with copies, without shaders, in formats `B8G8R8A8`, `R8G8B8A8`, `A2B10G10R10`, `A2R10G10B10` and `R16G16B16A16_SFLOAT` (the formats games use), with the brightness adjusted for HDR.

### Shader Cache
Compiled shaders are kept in `~/.cache/vkPost` (or `$XDG_CACHE_HOME/vkPost`): the Vulkan layer's pipelines per GPU and driver, and the OpenGL version's compiled programs. Games with many ReShade shaders start faster the second time, also with drivers that don't cache compiled shaders themselves or have their cache turned off. Decoded textures (some shader collections have LUT images that take a few hundred milliseconds to decode) are kept while a game runs, so reloads, preset switches and window resizes are faster. The cache is kept below a few hundred megabytes, and `shaderCache = off` turns all of it off. Deleting the folder is always safe.

### Frame Rate Limit

`fpsLimit = 60` limits the frame rate of every game with vkPost (Vulkan and OpenGL), `0` (default) turns it off. Like other options it can be set per game, per preset, in the [settings menu](#settings-menu) and with `vkpost set fpsLimit=40`, and it changes at once, without building the effects again. vkPost waits with a precise sleep and a short busy wait at the end, so frames come at even intervals. `fpsLimitMethod = late` (default) holds each finished frame back until its time and then shows it, which gives the smoothest frame times; `early` shows the frame at once and makes the game wait before it starts the next one, so that frame is made from newer input, for the lowest input latency. Each window has its own pace, so a program with two windows shows both at the limit. In Proton games, DXVK's `dxgi.maxFrameRate` and gamescope's `-r` are alternatives; set only one of them.

`fpsLimitBackground = 10` is another limit, while another window is active: the game needs less power then and the fans get quiet. It's off by default (`0`). The game is as fast as before as soon as you go back to it, and a game that hasn't been the active window yet, while it starts, isn't limited. vkPost looks at the keyboard focus for that, on X11, XWayland and native Wayland. With [frame generation](#frame-generation) the generated frames come on top.

### Performance Mode

`performanceTarget = 60` keeps the game above that frame rate where the effects make the difference: when it stays below 60 fps, vkPost leaves out the most expensive effect, then the next one, until the game is fast enough, and brings them back when there's time for them again. `0` (default) turns it off. It measures how long each effect takes on the GPU, waits a second after each change until its result shows, and doesn't touch effects that cost next to nothing.

Effects that aren't there for the looks always stay: `color`, `lut`, `colorblind`, `screenprofile`, `hdrtonemap`, `autohdr` and `oled`. `performanceKeep = cas:smaa` keeps others too. At the target with vsync or a frame rate limit nobody can see whether there's time to spare, so vkPost tries: an effect comes back after 10 seconds, and if that was too much, the next try takes longer each time, up to two minutes. When leaving effects out doesn't make the game faster, they aren't what slows it down (usually the processor does): then they come back and stay for a minute or more.

The first time it happens a message says so, `showTimings` marks the effects that are left out with `(off)`, and the log has every change. It works in Vulkan and OpenGL games, per game and per preset, and in the [settings menu](#settings-menu). [Upscaling](#upscaling) is what helps when the game itself is too slow for the graphics card.

### Low Latency Mode

`maxFrameLatency = 1` makes the game wait for the GPU to finish a frame before it starts the next one, instead of rendering frames ahead into a queue. Fewer frames in the queue mean less time between your input and the picture, like the low latency modes of the GPU drivers. `1` is the lowest latency, `2` and `3` allow one or two frames in the queue (smoother when the GPU is the bottleneck), `0` (default) leaves it to the game and the driver. It works in Vulkan and OpenGL games, changes at once (menu, `vkpost set maxFrameLatency=1`), and goes well with `fpsLimitMethod = early`. When the GPU is the limit, `1` can cost a few frames per second.

### Controller Buttons

Every key action has a controller button setting, for a combination of buttons on one controller:

```ini
toggleButton = Back+RB       # effects on/off
menuButton = Back+LB         # the settings menu
screenshotButton = Back+X
```

`toggleButton`, `menuButton`, `screenshotButton`, `splitButton`, `presetButton`, `reloadButton` and `timingsButton`; all are off unless set. The names are those of an Xbox controller: `A`, `B`, `X`, `Y`, `LB`, `RB`, `LT`, `RT`, `Back`, `Start`, `Guide`, `LS` and `RS` (the sticks pressed), `DpadUp`, `DpadDown`, `DpadLeft`, `DpadRight`; PlayStation names work too (`Cross`, `Circle`, `Square`, `Triangle`, `L1`, `R1`, `L2`, `R2`, `Select`, `Options`, `PS`). While the settings menu is open, the D-pad selects and changes settings, `LB` and `RB` jump between effects, `Y` sets a setting back to its default and `Start` saves, and the game doesn't get the controller (from when all buttons are up and the sticks in the middle, until that is so again after the menu closed). The combination that opens the menu, and the other ones, reach the game too, so pick ones the game doesn't use (Steam's `Guide` button opens Steam's overlay).

vkPost reads the controllers' input devices (`/dev/input/event*`), which the user at the computer can read on most distributions; a controller can be plugged in while the game runs. With Steam Input the buttons work as they are on the controller. On the Steam Deck, the [Decky plugin](decky/README.md) and Steam's own button bindings (to the `vkpost` command) are alternatives.

### Upscaling

`upscale = fsr` makes games render at a smaller size and upscales their picture to the window with AMD FidelityFX Super Resolution 1 (EASU, then the RCAS sharpening with `upscaleSharpness`, 0.0 to 1.0, default 0.8, 0 for none). The game is told that its window is `renderScale` times its size (0.25 to 1.0, default 0.75; FSR's "Quality" is 0.67, "Ultra Quality" 0.77), or `renderResolution = 1280x720`, so it renders fewer pixels and runs faster. `upscale = nis` uses the upscaler of NVIDIA Image Scaling instead (with its own sharpening, `upscaleSharpness` 0.5 is NIS's default). `upscale = temporal` is a temporal upscaler: each frame is upscaled and combined with the frames before it, moved along the motion vkPost estimates (the block matching of its [TAA](#anti-aliasing)), where they still fit what is in the frame now, then sharpened with `upscaleSharpness` (default 0.5). When the picture moves (the camera turns or pans) the earlier frames add detail between the pixels the game rendered, and the shimmer of edges calms down as it does with TAA. On a picture that doesn't move at all it is like a sharp spatial upscaler. It doesn't have the game's own motion vectors and depth like DLSS, FSR 2 and later or XeSS have, so fast motion and transparency can show some trails: for games that have one of those, theirs is better. The other upscalers are `sharp` (sharp bilinear: pixels stay sharp squares, only their edges are blended, for pixel art at any factor), `integer` (the largest whole factor that fits, centered with black borders, default `renderScale` 0.5) and `bilinear`. The effects run at the smaller size, before the upscaling; on-screen messages and screenshots are of the window's size. Textures get as sharp as they are at the full resolution by themselves, see [Sharper Textures](#sharper-textures).

**Vulkan games** take the smaller size on X11 and XWayland and in **native Wayland windows**, also when you change it while the game runs: the game is asked to make its swapchain again. In a native Wayland window the game chooses the size itself: vkPost learns it from the game's first picture and asks the game to go on at the smaller size, again whenever the window is resized. A game that keeps to its own size whatever it is told is left alone after three tries, and the log says so.

**OpenGL games made for Linux** see a screen with fewer pixels, so they render at them, and vkPost upscales the picture to the real one. Start the game with [`vkpost %command%`](#-how-to-enable). The upscaler and `upscaleSharpness` can be changed while it runs; turn upscaling on, or change `renderScale`, and start it again.

- If the game has a resolution in its settings, choose the new, smaller one (1440x810 on a 1920x1080 screen with `renderScale = 0.75`).
- A window stays as large on the screen as the game makes it, and the game is told that it's smaller. Some games draw at the size they wanted whatever they're told: they aren't upscaled in a window (the log says so), but in fullscreen.
- On Wayland the game uses XWayland while upscaling is on, as with [supersampling](#supersampling), and it works in the same games.

**DirectX and Vulkan games for Windows** in Proton's native Wayland mode (`PROTON_ENABLE_WAYLAND=1`): set the game to fullscreen at a lower resolution and `renderResolution` to the same: vkPost upscales it to the screen's size instead of Proton or the desktop (to the largest screen's; `outputResolution = 2560x1440` if it is another one). Start the game with [`vkpost %command%`](#-how-to-enable) for it: with `ENABLE_VKPOST=1` alone, new versions of GE-Proton upscale the picture themselves, before vkPost gets it.

On X11 and XWayland, which Proton uses otherwise, DXVK and VKD3D-Proton games render at the resolution set in the game and stretch it to their swapchain: set the game to fullscreen at a lower resolution and `renderResolution` to the same size, and vkPost upscales it with FSR instead of the plain stretch.

**OpenGL games for Windows**: only set the game to fullscreen at a lower resolution than your screen's, and start it with `vkpost %command%`. vkPost upscales the picture where Proton would stretch it, on X11, XWayland and in Proton's native Wayland mode; `renderScale` and `renderResolution` aren't needed.

The log says what it did: `upscale: the game renders at 1280x720, upscaled to 1920x1080`, or in OpenGL games `upscaling (fsr): the game renders at 1280x720, the window is 1920x1080`.

### Supersampling

`supersampling = 2` is the opposite, for older games that are easy to run and have bad or no anti-aliasing: the game renders at **more** pixels than your screen has (two times the width and the height, so 3840x2160 for a 1920x1080 screen) and the picture is scaled down to it. Edges get smooth, and wires, leaves and far away detail stop flickering, like with NVIDIA's DSR and AMD's VSR. `1.25` to `4` are possible, or a resolution (`supersampling = 3840x2160`). It costs as much as playing at that resolution: 2 is four times the pixels. It works in fullscreen, in borderless windows and in normal windows.

**Vulkan games made for Linux** take the larger size by themselves, on X11, XWayland and in native Wayland windows, also when you change it while the game runs. vkPost scales the picture down in linear light, so a bright line on a dark wall stays as bright as it is, with a filter that leaves no halos around edges; `supersamplingSharpness` makes it softer or sharper (0.0 to 1.0, default 0.7; `1.0` is sharper than DSR without its smoothness). The effects run afterwards, on your screen's pixels: they look and cost the same as without it.

**OpenGL games made for Linux** see a screen with that many pixels, so they render at them, and vkPost scales the picture down in the same way. Start the game with [`vkpost %command%`](#-how-to-enable), and start it again after you changed `supersampling`.

- If the game has a resolution in its settings, choose the new, larger one.
- A window stays as large on the screen as the game makes it, and the game is told that it has become larger by the factor. A few games draw at the size they wanted whatever they're told: they aren't supersampled in a window (the log says so), but in fullscreen.
- On Wayland the game uses XWayland while supersampling is on. Without XWayland it runs as before, and the log says so.
- It works in games that open their window with SDL, GLFW or X11, which is nearly every one: tested with SuperTuxKart, OpenArena, SuperTux, Teeworlds, Extreme Tux Racer and programs made with SDL 1.2 to 3, GLFW, Godot, LWJGL 2 and 3 (Minecraft's libraries), Allegro, SFML, freeglut, Irrlicht, Panda3D and OpenSceneGraph. The mouse, the settings menu and overlays like MangoHud work as before.
- The mouse turns you as far as without supersampling. Only in Java games with LWJGL 2 (Minecraft up to 1.12) it gets faster by the factor: make it slower in the game's settings.
- OpenGL games written in Rust (with winit) stay as they are: they talk to the X server in a way of their own. In Vulkan they work like all others.

**Windows games** (Direct3D, Vulkan or OpenGL) with Proton 10 or later find a screen with that many pixels: Proton's Windows desktop has 3840x2160 on a 1920x1080 screen. In fullscreen and in borderless windows most games use the size of the desktop, so they render at it by themselves.

1. Set `supersampling = 2` in the config, for all games or for this one.
2. Start the game with [`vkpost %command%`](#-how-to-enable) in the launch options (`ENABLE_VKPOST=1` isn't enough for this).
3. If the game keeps its old resolution, it has saved it: choose the larger one in its settings. If it's back to the old one with every start, the game can't save: its settings file is write-protected. Some modding tools do that, for example Mirror's Edge Tweaks. Set the resolution in the tool or in the file then, or make the file writable and choose it in the game once more (Mirror's Edge: `ResX` and `ResY` in `Documents/EA Games/Mirror's Edge/TdGame/Config/TdEngine.ini`).

vkPost scales the picture down in Direct3D, Vulkan and OpenGL games, with the same filter as above and `supersamplingSharpness`, and the effects run on your screen's pixels.

- **In a window:** Proton shows everything smaller by as much as the desktop is larger, so with `supersampling = 2` a window would be half as wide and high. One that can be resized gets larger by itself, as if you had done it with the mouse: it's as large on the screen as without supersampling, and the game renders more pixels. For one that can't, choose a resolution in the game that is larger by the factor: 2560x1440 for a window as large as 1280x720 before. vkPost shows you which one, and the game's list has larger ones for that.
- Windows without 3D graphics, like some launchers, stay smaller.
- With several screens each one gets larger. In Proton's native Wayland mode the desktop environment then chooses the screen a game opens on.
- Programs that keep running in the same prefix, like a launcher, keep the desktop's size: close them after you changed `supersampling`.
- In gamescope, which the Steam Deck's Gaming Mode uses, set the resolution of Windows games there instead: "Game Resolution" in the game's properties in Steam, or gamescope's own options, e.g. `gamescope -w 3840 -h 2160 -W 1920 -H 1080 -f -- vkpost %command%`.

The HUD and text of some games get small at high resolutions; try 1.5 there. `supersampling` and `upscale` don't go together, `supersampling` wins.

### Sharper Textures

`anisotropicFiltering = 16` keeps roads, floors and walls sharp far away, in games that don't have that setting or have only a weak one: many older games blur everything that is seen at an angle. `2`, `4`, `8` or `16`, `off` (default) leaves it to the game. It costs little on most graphics cards. vkPost only changes textures that the game smooths between their sizes anyway, so pixel art, shadow maps and the game's own data stay as they are.

`textureLodBias = -0.5` makes the textures of the game's surfaces sharper (-3.0 to 3.0, default 0). Values much below 0 can make them shimmer when you move.

With `upscale = fsr`, `nis` or `temporal` textures get sharper by themselves, by as much as the game renders fewer pixels: a game takes its blurrier textures for a smaller picture, which would stay blurry after the upscaling. `textureLodBias` is added to that. (In DirectX and OpenGL games for Windows that needs `renderResolution`: vkPost doesn't know the resolution set in the game when its textures are made.)

Both work in Vulkan, DirectX and OpenGL games, and are for the start of the game: change them in the [settings menu](#settings-menu) or the config, then start the game again. If a game looks wrong with them, turn them off for that [game](#per-game-configs).

### Frame Generation

`frameGeneration = on` shows a frame between each two of the game's: the motion of the picture is estimated from the frames (the block matching of vkPost's [TAA](#anti-aliasing)), and each pixel of the frame in between is taken half way along it from both frames. `frameGeneration = 3` and `4` show two or three generated frames between each two of the game's, at a third (a quarter) of the way each, for 3x and 4x the frames: a game at 60 frames per second shows 180 on a 180 Hz screen, or 240 on a 240 Hz one. `frameGeneration = adaptive` picks 1x to `frameGenerationMax`x (2 to 4, default 4) by itself, once a second, so that the game's frames fill the screen's refresh rate: none while the game reaches the refresh rate, 2x when it makes half of it, and so on, with a little margin so it doesn't switch back and forth. The refresh rate comes from the screen the window is on (RandR, X11 and XWayland) or the fastest screen (native Wayland); `refreshRate = 144` sets it where that is wrong. The log says what it picked: `adaptive frame generation: 3x (the game makes 48 frames a second, the screen shows 144)`. Where nothing matches (something appears or disappears) the newer frame is taken. A game at 60 frames per second then shows 120 on a 120 Hz screen. The frames in between are shown before the game's frame, so the game's frame comes up to a frame later: frame generation adds a little latency, like every frame generation. It works best when the game runs at half the refresh rate (`fpsLimit = 60` on a 120 Hz screen) with vsync. Without vsync vkPost spaces the generated frames and the game's evenly over the game's frame time and the game waits meanwhile, so set `fpsLimit` to a rate the game reaches easily. Fast motion (more than about 30 pixels per frame), transparency and things that move differently in front of each other can show artifacts. On-screen messages are only in the game's frames.

### Black Frame Insertion And CRT Beam Simulator

On a screen with a higher refresh rate than the game's frame rate, a frame that stays on the screen looks blurred while your eyes follow something that moves. Two ways show each frame for a shorter time, for the sharp motion of a CRT:

* **`bfi = on`**: black frame insertion, `bfiFrames` black frames after each frame (1 to 3: 1 for 60 frames per second on 120 Hz, 3 on 240 Hz). The sharpest, but the picture is darker and can flicker.
* **`crtBeam = on`**: a CRT beam simulator, each frame shown as `crtBeamFrames` subframes (2 to 8: the refresh rate divided by the frame rate) in which a band of rows moves down like the beam of a CRT and lights up the picture, which then fades. Dark pixels are lit in one subframe, bright ones in as many as they need, so the picture keeps its brightness and flickers less than with black frames. `crtBeamGamma` (default 2.2) is the screen's gamma.

Both need the game to run at exactly the refresh rate divided by the number of frames shown per game frame, use `fpsLimit` (60 for 120 Hz with `bfiFrames = 1` or `crtBeamFrames = 2`). vkPost turns vsync on for them and shows the extra frames itself. Only one of `frameGeneration`, `crtBeam` and `bfi` is used at a time.

Frame generation, black frames and the CRT beam work in Vulkan, DirectX and OpenGL games and can be turned on and off while the game runs. In Vulkan and DirectX games the extra frames go into swapchain images that vkPost acquires (the swapchain gets as many more images), and the game is asked to make its swapchain again when they are turned on or off.

### Depth Buffer

Effects that use depth (SMAA's `smaaEdgeDetection = depth`, ReShade's depth of field, ambient occlusion, fog and the like) read the game's depth buffer with `depthCapture = on`. It can be turned on and off while the game runs, in the [settings menu](#settings-menu) under "vkPost", with `vkpost set depthCapture=on` or in the config, in Vulkan and OpenGL games.

Games have more than one depth buffer: the scene's, and often one for the UI, the weapon, reflections or shadow maps. In Vulkan games vkPost follows the depth buffers the game creates and how its render passes use them, and takes the one of the window's size that its render passes use the most in a frame, one whose depth they keep before one they discard (for games that render at a lower resolution, the most used one of the window's aspect ratio). A new one has to win for 30 frames in a row before it replaces the one in use, so the effects don't flicker between two. vkPost also follows the layouts the game's barriers and render passes leave the depth buffer in, in the order the game submits its work, and gives it back in the same layout. This works with render passes, imageless framebuffers and dynamic rendering (DXVK, VKD3D-Proton and newer engines). The log says which one it took: `depth buffer: 1920x1080 D32_SFLOAT, used by 12 render passes in the last frame, left in DEPTH_STENCIL_ATTACHMENT_OPTIMAL`.

So that it can be turned on later, vkPost creates the game's depth buffers readable by shaders from the start (`depthCaptureLive = on`, the default). If a game runs worse or has problems with that, `depthCaptureLive = off` leaves its depth buffers alone unless `depthCapture = on` when the game starts, as before; turning it on later then needs a restart of the game.

In OpenGL games vkPost takes the depth buffer of the framebuffer the game drew into last that has the window's aspect ratio (games draw the 3D scene into one and copy it into the window), or else the window's own depth buffer.

Some games store depth reversed or upside down. For ReShade shaders: `reshadeDefines = RESHADE_DEPTH_INPUT_IS_REVERSED=0` and the like, see [ReShade FX Shaders](#reshade-fx-shaders). For SMAA's `smaaEdgeDetection = depth`:

| Option | Does |
|---|---|
| `smaaDepthThreshold` | How far apart two pixels have to be for an edge, as a part of the distance to the far plane (default 0.01; lower finds more) |
| `depthInputIsReverse` | `on`: near is 1 and far is 0, as in most newer games (default `off`) |
| `depthInputIsUpsideDown` | `on`: the picture of the depth is upside down (default `off`) |
| `depthInputIsLogarithmic` | `on`: the depth is stored on a logarithmic scale (default `off`) |
| `depthMultiplier` | The depth is multiplied by this (default 1.0) |
| `depthLinearizationFarPlane` | How much farther the far plane is than the near one (default 1000) |

**Games that clear the depth buffer in the middle of a frame**: many draw the scene, clear its depth and then draw the weapon, the HUD or a 3D menu with new depth, so that at the end of the frame only that is left. vkPost notices it (it counts what is drawn between the clears) and copies the depth right before that clear, once per frame, so that ambient occlusion, depth of field and the like see the scene. This works with render passes, clears in the middle of a dynamic rendering (how DXVK does it) and `vkCmdClearDepthStencilImage` in Vulkan games, all Direct3D versions with DXVK and VKD3D-Proton, and in OpenGL games. The log says `the game clears its depth buffer before the end of the frame` then. It needs `depthCapture = on` when the game starts, since counting costs a few nanoseconds per draw call; `depthBeforeClear = off` turns it off.

### Desktop Effects

`vkpost desktop on` puts the effects of `desktopEffects` on the whole desktop, for every window: `color`, `colorblind` and `vignette` (the effects that need no frames before and no neighbors), with the config's settings. Options starting with `desktop.` are for the desktop only:

```ini
desktopEffects = colorblind:color
colorblindType = protanopia
desktop.colorSaturation = 1.1   # the desktop only; games keep colorSaturation
```

`vkpost desktop off` takes them away, `vkpost desktop status` shows whether they are on, and `vkpost desktop on` again applies a changed config. They stay on until `off` or the end of the session. How it works depends on the desktop, `vkpost desktop on --backend NAME` chooses by hand:

| Desktop | How | Notes |
|---|---|---|
| Hyprland (`hyprland`) | Hyprland's `decoration:screen_shader` | A screen shader you set yourself (e.g. a blue light filter) is replaced, and comes back with `vkpost desktop off` |
| KDE Plasma 5 and 6 (`kde`) | A KWin effect, installed into `~/.local/share/kwin/effects` | Per window, so `vignette` is left out. From Plasma 6.2 on it goes through KWin's color management, so it also works with HDR and color profiles |
| GNOME 45 and newer (`gnome`) | A GNOME Shell extension, installed into `~/.local/share/gnome-shell/extensions` | The first time: log out and in once, so GNOME Shell finds the extension |
| Other X11 desktops (`x11`) | The compositor picom, started with the effects | picom must be installed; if picom already runs, vkPost prints the line to add to `picom.conf` |

Games with vkPost get the desktop effects on top of their own effects; with the same effects in both, turn them off in the game (or in its per-game config).

### Excluding Games

With `ENABLE_VKPOST=1` set for everything (e.g. in `~/.config/environment.d`), `bypassApps = steamwebhelper:obs:SomeGame` in the main config or `bypass = on` in a per-game config keeps vkPost out of the way completely for those programs: no effects, no keys, no extra copies, no changes to their Vulkan device. Names are the same as for per-game configs, upper and lower case don't matter.

### Effects

Effects are applied in the order they are listed, the same effect can be used several times:
```ini
effects = smaa:cas
```
`effects = none` disables all effects. If an effect can't be loaded (unknown name, missing file, shader that doesn't compile) it is skipped and the reason is printed, the other effects keep working.

| Effect | Options |
|---|---|
| `cas` | `casSharpness`, `casAntiHalo`, `casLumaOnly`, `casDenoise`, see [Sharpening](#sharpening) |
| `dls` | `dlsSharpness`, `dlsDenoise` |
| `fxaa` | `fxaaQualitySubpix`, `fxaaQualityEdgeThreshold`, `fxaaQualityEdgeThresholdMin` |
| `smaa` | `smaaEdgeDetection` (`luma`, `color`, `depth`), `smaaThreshold`, `smaaDepthThreshold`, `smaaMaxSearchSteps`, `smaaMaxSearchStepsDiag`, `smaaCornerRounding`, `depthInput...` |
| `lut` | `lutFile`: a 3D `.cube` file or a `.png` with width = height × height. `lutInterpolation` (`tetrahedral` or `trilinear`), `lutDither`, `lutStrength` (0.0 to 1.0, default 1.0: how much of the LUT's look is used) |
| `deband` | `debandThreshold` (0.0 to 16.0 brightness steps of 8 bits, default 2.0), `debandWeber` (0.0 to 0.5, default 0.05), `debandRange` (1 to 64 pixels, default 16), `debandIterations` (1 to 4, default 2), see [Debanding](#debanding) |
| `color` | `colorBrightness`, `colorContrast`, `colorGamma`, `colorSaturation`, `colorVibrance`, `colorTemperature`, `colorTint` (-1.0 green to 1.0 magenta) |
| `rcas` | `rcasSharpness` (0.0 to 1.0, default 0.8), `rcasDenoise`: the sharpening of AMD FidelityFX Super Resolution 1, without upscaling |
| `grain` | `grainIntensity` (0.0 to 1.0, default 0.25), `grainSize` (1.0 to 4.0 pixels), `grainColored`: film grain, new every frame and strongest in the mid tones |
| `vignette` | `vignetteStrength` (0.0 to 1.0, default 0.4), `vignetteRadius`, `vignetteSoftness`: darker corners, round on every aspect ratio |
| `nis` | `nisSharpness` (0.0 to 1.0, default 0.5): the sharpening of NVIDIA Image Scaling 1.0.3, without upscaling |
| `taa` | `taaBlend` (0.0 to 0.95, default 0.85), `taaMotionEstimation` (default on), `taaSharpen` (0.0 to 1.0, default 0.25), see [Anti-Aliasing](#anti-aliasing) |
| `cmaa2` | `cmaa2Quality` (`low`, `medium`, `high`, `ultra`, default `high`), `cmaa2ExtraSharpness`, see [Anti-Aliasing](#anti-aliasing) |
| `hud` | `hudDetect` (default on), `hudSensitivity` (0.0 to 1.0, default 0.5), `hudAreas`, `hudExceptAreas`, `hudShow`: keeps the effects before it off the game's HUD, see [The HUD](#the-hud) |
| `oled` | `oledDimming` (0.0 to 0.9, default 0.4), `oledDelay` (5 to 600 seconds, default 60), `oledShow`: dims what never moves, against burn-in, see [OLED Protection](#oled-protection) |
| `colorblind` | `colorblindType` (`protanopia`, `deuteranopia`, `tritanopia`, `achromatopsia`, default `deuteranopia`), `colorblindMode` (`correct` or `simulate`), `colorblindStrength` (0.0 to 1.0, default 1.0), see [Colorblind Filters](#colorblind-filters) |
| `hdrtonemap` | `hdrPeakBrightness` (80 to 10000 nits, default 1000), `hdrGamePeak` (default 10000), `hdrBlackLevel` (0 to 5 nits, default 0), `hdrSaturation` (0.0 to 2.0, default 1.0), `hdrBrightness` (0.1 to 4.0, default 1.0), see [HDR Tone Mapping](#hdr-tone-mapping) |
| `autohdr` | `autoHdrPeakBrightness` (200 to 4000 nits, default 1000), `autoHdrPaperWhite` (80 to 500 nits, default 200), `autoHdrHighlights` (1.0 to 8.0, default 2.75), `autoHdrGamma` (1.8 to 2.6, default 2.2), `autoHdrFormat` (`hdr10` or `scrgb`), see [Auto HDR](#auto-hdr) |

#### The HUD

Sharpening, film grain and CRT shaders also hit the game's health bars, maps and text. `hud` keeps them off: it goes after the effects that should leave the HUD alone, and shows the game's own picture where the HUD is.
```ini
effects = cas:grain:hud
```
Effects after `hud` still work on everything, which is right for `colorblind` and other corrections for your eyes or your screen (`effects = cas:hud:colorblind`). In the settings menu "+ add" puts `hud` at the end, and effects that are added later before it.

vkPost isn't told by the game what its HUD is, so it finds it: what stays where it is while the scene behind it moves is the HUD. After a start it needs a few seconds of moving around. Nothing is taken for the HUD while the scene stands still, nor in the middle of the picture (your character, car or crosshair).

This can't work by itself in every game. Turn on `hudShow` in the menu to see in red what it found, and correct it with the mouse, next to the menu:

- two left clicks on opposite corners: always HUD, for example a see-through map or a radar that changes all the time
- two right clicks: never HUD, for example a cockpit or a weapon that is held still
- a click of the other button into such an area takes it away

Enter or Start in the menu saves them for the game, as `hudAreas` and `hudExceptAreas`.

| Option | What it does |
|---|---|
| `hudDetect` | `on` (default) or `off`: only the areas of `hudAreas` |
| `hudSensitivity` | 0.0 to 1.0, default 0.5: higher finds the HUD sooner and smaller parts of it, and more that isn't the HUD |
| `hudAreas` | Areas that are always HUD: `x,y,width,height` in percent of the picture from its top left corner, several with `:` between them (`hudAreas = 0,85,25,15:80,0,20,25`) |
| `hudExceptAreas` | Areas that never are, in the same way |
| `hudShow` | `on` shows the HUD in red |

With [frame generation](#frame-generation) and `upscale = temporal` the HUD also stays sharp: its place isn't mixed with what moves behind it. It works in Vulkan, DirectX and OpenGL games, in SDR and HDR.

#### OLED Protection

On OLED screens, parts of a picture that are the same for many hours can leave a trace: health bars, maps, scores, the frames of a menu. `oled` makes them wear the screen less: what stands still for a while is slowly dimmed, and the rest of the picture stays as it is. It goes last:
```ini
effects = cas:oled
```
As soon as something changes, it is as bright as before at once: a health bar that drops, a number that counts up. Only what has edges that stay in their place while the game's picture moves behind them is taken for a part that stands still, not a calm sky or a wall. When the whole picture stands still (the game is paused), all of it is dimmed, after five times as long.

| Option | What it does |
|---|---|
| `oledDimming` | How much less light these parts get: 0.0 to 0.9, default 0.4 |
| `oledDelay` | After how many seconds: 5 to 600, default 60 |
| `oledShow` | `on` shows in red what is dimmed |

It works in Vulkan, DirectX and OpenGL games, in SDR and HDR, and can't undo a trace that is there already. Your screen's own protection (pixel shift, panel refresh) is still needed.

#### HDR

Every built-in effect works in HDR games, in 10-bit HDR10 and 16-bit float (scRGB) swapchains, the two kinds games use. The effects work on the HDR10 signal (PQ), in which their settings mean about what they mean for an SDR image: HDR10 swapchains hold it already, and scRGB images are converted to it and back, so highlights above SDR white are never clipped and colors outside of sRGB stay. `lut` therefore gets the HDR10 signal, like LUTs made for HDR10, in both kinds of HDR games; LUTs are kept at 16 bits, finer than the steps of HDR10. `deband` dithers at the 10 bits of HDR swapchains, `vignette` darkens HDR light as much as it darkens SDR. `tests/effect_tests.cpp` runs every effect on SDR, HDR10 and scRGB images in CI and checks the pixels.

#### Sharpening

`cas` is AMD's Contrast Adaptive Sharpening: it sharpens soft details more than edges that already have contrast. `casSharpness` from 0.0 to 1.0 gives exactly AMD's CAS, as before. vkPost adds:

| Option | What it does |
|---|---|
| `casSharpness` above 1.0 | Stronger than CAS can go, up to 3.0, for very soft games (TAA, upscaling, FSR/DLSS at low quality) |
| `casAntiHalo` | 0.0 to 1.0: limits how far a pixel may get brighter or darker than its neighbors. That overshoot is what shows as bright and dark outlines (halos) when sharpening strongly. 1.0 removes it completely |
| `casLumaOnly` | Sharpens the brightness only, so edges don't get color fringes and colors don't get more saturated |
| `casDenoise` | 0.0 to 1.0: differences as small as noise or film grain aren't sharpened, edges still are. About 0.3 for light grain, 1.0 for heavy grain |

All of them are off by default, so existing configs look exactly the same. A good starting point for a soft game:

```ini
effects = cas
casSharpness = 2.0
casAntiHalo = 0.5
casLumaOnly = on
casDenoise = 0.3   # only if the game has film grain
```

Measured on a vkcube frame (CI checks the same things with `tests/check_sharpening.py`): at `casSharpness = 2.0`, `casAntiHalo = 1.0` brings the largest overshoot from 141 brightness steps to 0; `casLumaOnly` changes colors more than 4 times less with the same edge contrast; with `casDenoise = 1.0`, CAS at 1.0 leaves added film grain as it is (x1.05 instead of x3.5) while edges keep 97% of their sharpening. On a blurred copy of the frame, `casSharpness = 2.0` with `casAntiHalo = 0.5` gets closer to the sharp original than CAS at 1.0 (37.3 instead of 36.7 dB PSNR).

Sharpening works in HDR too: in 10-bit HDR10 swapchains like in SDR, and in scRGB (16-bit float) swapchains highlights above SDR white are sharpened and never clipped to it.

`dls` (NVIDIA's denoised luma sharpening) sharpens brightness only; `dlsDenoise` reduces it on film grain.

`rcas` is the sharpening pass of AMD FidelityFX Super Resolution 1: it sharpens as much as it can without clipping, from the 4 direct neighbors of each pixel, which makes it cheaper than `cas`. `rcasSharpness = 1.0` is the strongest; FSR's sharpness given in stops (0 is the strongest) is `2^-stops` here, so 0.2 stops is about 0.87.

SMAA with `smaaEdgeDetection = depth` and ReShade shaders that use depth need `depthCapture = on`, see [Depth Buffer](#depth-buffer).

`nis` is the sharpening of NVIDIA Image Scaling (NIS SDK 1.0.3), without its upscaling: it finds the direction of edges and sharpens along them, and leaves lone hard edges alone so they don't ring. It suits games with fine detail (foliage, textures) more than `cas`.

#### Anti-Aliasing

| Effect | For | Cost |
|---|---|---|
| `fxaa` | The cheapest, softens the whole picture a bit | Lowest |
| `smaa` | Sharp edges, with depth edge detection for games whose UI it shouldn't touch | Low |
| `cmaa2` | Sharp edges and thin lines (wires, fences, power lines) that SMAA misses; doesn't blur text | Low, about like SMAA |
| `taa` | Shimmering and flickering that the others can't fix (specular highlights, foliage, thin lines in motion) | Moderate |

`cmaa2` is Intel's Conservative Morphological Anti-Aliasing 2.3, ported to vkPost's ReShade compiler: it only changes pixels on edges it is sure about, so textures and text stay sharp. `cmaa2Quality` sets how faint an edge may be to be smoothed (`ultra` the faintest), `cmaa2ExtraSharpness` keeps even more of the image as it is.

`taa` is temporal anti-aliasing for games that have none: it blends each frame with the frames before it, so edges and highlights that flicker from frame to frame settle. A layer doesn't get the motion vectors that a game's own TAA uses, so vkPost estimates them itself from the frames: a block search on a smaller copy of the image, refined at full size to a fraction of a pixel. Old frames are only used where they match the new one (their colors must be within the range of the pixel's neighbors), which keeps ghosting down when things move. `taaBlend` is how much of the old frames is kept (higher: smoother, but more ghosting), `taaSharpen` brings back the sharpness that blending takes away, and `taaMotionEstimation = off` is cheaper for games where little moves. TAA from a layer still sees the UI as part of the picture; use it with games whose UI is mostly static. For games with their own TAA, DLSS or FSR 2/3, leave it off: they do it better with the game's motion vectors.

#### Debanding

`deband` smooths the steps of smooth gradients (skies, fog, dark scenes) and adds a little noise there, so no new steps show. It compares each pixel with pixels in rings around it (`debandRange` pixels far, `debandIterations` rings) and only smooths where they differ by less than `debandThreshold` steps of an 8-bit image, and by less than `debandWeber` of their brightness: like the eye, it allows more change in bright areas than in dark ones, which keeps detail in dark scenes. It dithers only the pixels it changed, at the bit depth of the swapchain. The old options of vkBasalt's deband (`debandAvgdiff`, `debandMaxdiff`, `debandMiddiff`) are no longer used, vkPost says so once.

#### Colorblind Filters

`colorblind` helps players with color vision deficiencies, or shows others what the game looks like to them:

* `colorblindMode = correct` (default) shifts the colors that one can't tell apart into colors one can (daltonization): with protanopia and deuteranopia, red-green differences move into brightness and blue, with tritanopia blue-yellow differences move into red and green.
* `colorblindMode = simulate` shows the game as someone with that deficiency sees it, for developers and modders checking that their colors work.

`colorblindType` is `protanopia` (red), `deuteranopia` (green, the most common), `tritanopia` (blue) or `achromatopsia` (no color), with the models of Machado, Oliveira and Fernandes (2009). `colorblindStrength` from 0.0 to 1.0 is for weaker forms (protanomaly, deuteranomaly, tritanomaly). It works in HDR too, in linear light, and on the [whole desktop](#desktop-effects).

#### Auto HDR

`autohdr` shows SDR games in HDR on HDR screens, like Windows' Auto HDR: the game draws SDR as always, vkPost gives its window an HDR10 (or scRGB) swapchain and converts the game's picture at the end, after all other effects. Everything up to SDR white is shown at `autoHdrPaperWhite`, as bright as the desktop's SDR white should be; the brightest parts (sky, lights, fire, reflections) go up to `autoHdrPeakBrightness`, set to what your screen can show. `autoHdrHighlights` sets how much of the picture counts as highlights (higher: only the brightest), `autoHdrGamma` the gamma the game was made for (2.2 for most PC games, 2.4 for some ports from consoles).

```ini
effects = cas:autohdr     # autohdr is always applied last, wherever it is in the list
autoHdrPeakBrightness = 800
autoHdrPaperWhite = 203
```

It needs a window that can get HDR swapchains: HDR turned on in the desktop's display settings (KDE Plasma 6, GNOME 48 and newer, Hyprland) and a native Wayland window with Mesa 25.1 or newer, or with other drivers the [Vulkan HDR layer](https://github.com/Zamundaaa/VK_hdr_layer) (`ENABLE_HDR_WSI=1`). Proton and Wine games need Wine's Wayland mode (`PROTON_ENABLE_WAYLAND=1` in Proton 10 and newer) or gamescope with `--hdr-enabled`; games in X11 or XWayland windows get no HDR swapchains. If the window can't show HDR, vkPost says so and the other effects keep working. Turning `autohdr` on or off while the game runs asks the game to create its swapchain again, which most games do at once; vkPost asks again every two seconds or so for games that wait, and a game that never does gets the change when its window is resized or the game restarts. In the before/after view the original is the game's SDR picture at paper white. It is for Vulkan games (native, DXVK and VKD3D-Proton); OpenGL games get no HDR swapchains on Linux. Games that have HDR of their own look better with it.

#### HDR Tone Mapping

`hdrtonemap` fixes how HDR games look on your screen. Many HDR games send highlights far brighter than the screen can show (up to 10000 nits) and leave it to the screen to clip them, which loses detail in skies, lights and fire; some have blacks that are dark gray, or look washed out. `hdrPeakBrightness` is what your screen shows: highlights above it are rolled off smoothly to it (the EETF of ITU-R BT.2390, as HDR TVs do), on the brightest channel so that colors keep their hue, and everything well below it stays as it is. `hdrGamePeak` is the brightest the game sends, if it is less than 10000 nits (often a setting of the game's own HDR menu). `hdrBlackLevel` is what the game sends as black, in nits: it becomes black and the rest keeps its range. `hdrSaturation` and `hdrBrightness` adjust the whole picture, in linear light.

```ini
effects = hdrtonemap:cas
hdrPeakBrightness = 600   # an HDR600 monitor
hdrBlackLevel = 0.3       # the game's blacks are gray
```

It works in HDR10 and scRGB games (Vulkan, DXVK and VKD3D-Proton), and passes SDR games on as they are. For SDR games on an HDR screen, see [Auto HDR](#auto-hdr). Without `hdrPeakBrightness` it uses your screen's from the [HDR calibration](#hdr-calibration).

#### HDR Calibration

Auto HDR and `hdrtonemap` need to know how bright your screen gets, which is hard to guess. The settings menu shows test patterns for it, like Windows' HDR calibration app, in any game with an HDR picture (an HDR game, or `autohdr` in the effects):

1. Turn off the screen's own dynamic tone mapping first (on many TVs: HGIG on), or the pattern never disappears.
2. In the menu under "vkPost", set **`hdrCalibration`** to **`peak`**: the game is replaced by a square on black, with nine smaller squares in it at the brightest HDR signal. Raise **`hdrScreenPeak`** until the small squares disappear into the square around them: that is the brightest your screen shows.
3. Set `hdrCalibration` to **`paperwhite`**: a white page with gray bars, as an SDR app would show it. Set **`hdrScreenPaperWhite`** to how bright a white page should be, usually as bright as the desktop's white.
4. **Enter** saves `hdrScreenPeak` and `hdrScreenPaperWhite` into the config. The pattern goes away when the menu closes, and is never saved: a game always starts without it.

`hdrtonemap` uses `hdrScreenPeak` for `hdrPeakBrightness`, Auto HDR for `autoHdrPeakBrightness` (and the HDR metadata it gives the compositor), and `hdrScreenPaperWhite` for `autoHdrPaperWhite`, unless those are set in the config (then the menu says so). The same works from outside the game: `vkpost set hdrCalibration=peak hdrScreenPeak=800`, `vkpost save`. While the pattern is shown, frame generation and the frames in between are paused.

#### Screen Color Profile

A calibrated monitor has an ICC profile, made with DisplayCAL, an X-Rite or Datacolor meter or the monitor's maker, but most Linux desktops don't apply it to games. `screenProfile` does: after all other effects, the game's colors are converted from sRGB into what the profile says your screen shows (its primaries, so that a wide-gamut screen doesn't oversaturate everything, and its tone curve), with the profile's calibration curves (`vcgt`) applied too. A 3D LUT (`.cube`) works as well, e.g. one exported from DisplayCAL for a LUT-based profile, which vkPost doesn't read itself (it reads matrix/shaper profiles, what monitors and most calibration software make).

```ini
screenProfile = ~/.local/share/icc/my-monitor.icc
screenProfile.HDMI-A-1 = ~/.local/share/icc/tv.icc   # this monitor's own (X11, XWayland)
#screenProfileCurves = off   # when the desktop already loads the calibration curves into the graphics card
```

It is for SDR pictures in Vulkan and OpenGL games, and left out with Auto HDR and in HDR games. A window that moves to a monitor with another profile gets it within a few seconds. Some desktops color-manage games themselves once a profile is set in their display settings (KDE Plasma 6 on Wayland does): use one or the other there, not both.

#### Reshade Fx Shaders

`vkpost shaders install` downloads ReShade shader collections for every game: ReShade's own shaders, SweetFX, prod80, qUINT, FXShaders, AstrayFX, Marty's iMMERSE, Lilium's HDR shaders and the ReShade port of CRT-Royale, the versions vkPost's tests run every shader of. `vkpost shaders list` shows them, `vkpost shaders install SweetFX iMMERSE` downloads only those (and ReShade's own, whose include files the others need), `vkpost shaders update` gets the versions of a newer vkPost and `vkpost shaders remove NAME` deletes one. They go into `~/.local/share/vkPost/shaders` (or `$XDG_DATA_HOME/vkPost/shaders`), and games find them by file name:

```ini
effects = clarity:vibrance
clarity = Clarity.fx
vibrance = Vibrance.fx
```

Each collection keeps its license file; they're the work of their authors.

**Shader hot reload**: saving a shader, or a file it includes, rebuilds the effects while the game runs, like saving the config, also after a shader that didn't compile is fixed. RetroArch presets, their shaders and the presets they reference are watched too. `reloadOnShaderChange = off` turns it off (and `reloadOnConfigChange = off` both).

Shaders from anywhere else, e.g. the [reshade repo](https://github.com/crosire/reshade-shaders), work too: give a shader a name, set the name to the shader path and add the name to `effects` like every other effect:

```ini
effects = colorfulness:denoise

colorfulness = /home/user/reshade-shaders/Shaders/Colourfulness.fx
denoise = /home/user/reshade-shaders/Shaders/Denoise.fx
reshadeTexturePath = /home/user/reshade-shaders/Textures
reshadeIncludePath = /home/user/reshade-shaders/Shaders
```

`reshadeIncludePath` and `reshadeTexturePath` are optional when the `Shaders` and `Textures` folders are next to each other, like in the reshade-shaders repo. Textures in subfolders of `Textures` are found too. With the AUR package and [reshade-shaders-git](https://aur.archlinux.org/packages/reshade-shaders-git), `/etc/vkPost.conf` already sets both to `/opt/reshade/shaders` and `/opt/reshade/textures`.

A shader can also be given by its file name alone, e.g. `colorfulness = Colourfulness.fx`: vkPost looks for it in `reshadeIncludePath` and in the shaders downloaded with `vkpost shaders install`. Without a line for it, `effects = Colourfulness` is the `Colourfulness.fx` of those folders.

A shader file can have several techniques. vkPost runs the first one (and says which others there are in its log), `Technique@File.fx` picks another one, like ReShade writes it:
```ini
effects = maskbottom
maskbottom = UIMask_Bottom@/home/user/reshade-shaders/Shaders/UIMask.fx
```

##### ReShade Presets
A ReShade preset (`ReShadePreset.ini` or any other preset ReShade saved) can be used as it is: set an effect to the `.ini` file, and it runs the preset's techniques that are on, in the preset's order, with the preset's settings and preprocessor definitions:
```ini
effects = mypreset
mypreset = /home/user/Games/MyGame/ReShadePreset.ini
```
Presets of ReShade 3 (techniques without their file) work too. The shader files are searched for in `reshadeIncludePath`, next to the preset (also in the `reshade-shaders/Shaders` and `Shaders` folders a ReShade installation has in a game folder), and in the downloaded shaders. A preset can be combined with other effects, e.g. `effects = smaa:mypreset:cas`, and saving it reloads it like the config. The preset's settings of a shader come before the same settings in the config, so the config can set what the preset doesn't.

##### Preprocessor Definitions
`reshadeDefines` sets preprocessor definitions for every ReShade shader, like the ones in ReShade's UI, e.g. for games whose depth buffer is reversed or upside down:
```ini
reshadeDefines = RESHADE_DEPTH_INPUT_IS_REVERSED=0,RESHADE_DEPTH_INPUT_IS_UPSIDE_DOWN=1
```

To use several shader collections at once, separate the paths with `:`. A path ending in `**` also searches its subfolders, like ReShade does:

```ini
reshadeIncludePath = /home/user/reshade-shaders/Shaders:/home/user/SweetFX/Shaders/**
reshadeTexturePath = /home/user/reshade-shaders/Textures:/home/user/SweetFX/Textures/**
```

The built in compiler is ReShade 6.9.1, so shaders written for current ReShade work, including ones that use `BUFFER_COLOR_BIT_DEPTH`, `tex2Dgather`, `tex2Doffset`, render targets with their own blend states, **compute shaders** (storage textures, group shared memory, atomics), 1D and 3D textures, and passes that blend with, discard or leave parts of the screen as it is. Shaders made on Windows that include files with `\` or in other letter case than the files have (such as Marty's iMMERSE) work too. The settings of a shader (the sliders and checkboxes in the ReShade UI) can be set in the config with the name of the uniform in the `.fx` file, e.g. `Strength = 0.5`, `Tint = 1.0,0.8,0.6` or `UseDepth = true`. Settings you don't set keep the shader's default. Shaders with errors that ReShade also rejects are skipped with an error message.

Like ReShade, vkPost also runs a file's hidden techniques that are on by default (`hidden = true; enabled = true;`) along with the technique you chose: shaders use them to prepare data, and ones with a `timeout` (such as the lookup texture of iMMERSE SMAA or the start values of Lilium's HDR analysis) run only once. Without `Technique@` the first technique that isn't hidden runs.

#### RetroArch Shaders

RetroArch's slang shader presets (`.slangp`: CRT, NTSC, handheld screen and upscaling shaders) run as effects too, through [librashader](https://github.com/SnowflakePowered/librashader), in Vulkan and OpenGL games (not OpenGL ES). Install librashader (`pacman -S librashader` on Arch; packages for other distributions are on the [Open Build Service](https://software.opensuse.org//download.html?project=home%3Achyyran%3Alibrashader&package=librashader)), get the shaders (RetroArch's online updater, or `git clone https://github.com/libretro/slang-shaders ~/.local/share/vkPost/slang-shaders`) and give an effect a preset:

```ini
effects = crt
crt = crt/crt-royale.slangp
```

A preset is found by its full path, or relative to the folders in `retroarchShaderPath` (`:`-separated), RetroArch's own shader folder (also the Flatpak RetroArch's), `~/.local/share/vkPost/slang-shaders` and `/usr/share/libretro/shaders`. The parameters (RetroArch's shader menu) are set with the effect's name in front, `crt.CRT_GAMMA = 2.2`, or with the parameter's name alone for every preset that has it. They're in the [settings menu](#settings-menu), `vkpost settings` and the Steam Deck plugin, and change instantly, without building the preset again. A preset can be combined with other effects, e.g. `effects = crt:cas`.

librashader is looked for in the library path, next to vkPost's library, and in Steam's container runtime also in the system's folders; `retroarchLibrary = /path/to/librashader.so` sets another one. Without it, the effect is skipped with a message that says where to get it.

#### In-Game Input

The [HOME](https://en.wikipedia.org/wiki/Home_key) key toggles the effects on and off, change it with `toggleKey`. Combinations like `toggleKey = Ctrl+F12` work too. The other keys are off until you set them:

| Option | Does |
|---|---|
| `toggleKey` | Effects on/off (default `Home`), with `toggleMode = hold` only while held. `enableOnLaunch = off` starts games with the effects off |
| `menuKey` | The [settings menu](#settings-menu) (default `End`) |
| `reloadKey` | Re-read the config |
| `presetKey` | Next preset |
| `splitKey` | Before/after view on/off |
| `screenshotKey` | Save a screenshot |

`none` is no key. A key that you set for something is that only: with `presetKey = End` the menu has no key until you set `menuKey` to another one. And with `splitKey = F9` and `screenshotKey = Ctrl+F9`, Ctrl+F9 takes a screenshot and nothing else.

Each has a [controller button](#controller-buttons) setting too, e.g. `toggleButton = Back+RB`.

##### Control From Outside The Game
The `vkpost` command controls the games that run with vkPost, for scripts, keyboard shortcuts of the desktop, controller button bindings (Steam Input can run a command), or a second screen:

```sh
vkpost status                  # the games with vkPost and what they show
vkpost toggle                  # effects on/off (also: vkpost on, vkpost off)
vkpost preset next             # or previous, default, or a preset's name: vkpost preset sharp
vkpost split                   # before/after view on/off (vkpost split on, vkpost split off)
vkpost timings                 # GPU times on/off
vkpost screenshot
vkpost reload
vkpost settings                # the settings of the effects in use, their values and ranges
vkpost set casSharpness=0.8    # changes settings while the game runs (several: KEY=VALUE KEY=VALUE)
vkpost unset casSharpness      # back to the config's value (vkpost reset: all of them)
vkpost add grain hud           # adds effects while the game runs (vkpost remove grain: takes them out)
vkpost save                    # writes the changed settings into the config file
vkpost menu                    # the settings menu on/off
vkpost doctor                  # checks the installation and the games, see Check Your Setup
vkpost gui                     # the settings app
vkpost desktop on              # desktopEffects on the whole desktop (off, status), see Desktop Effects
```

`vkpost set` takes any option of the config, also ones that aren't in `vkpost settings` (a changed `effects` or `lutFile` builds all effects again). A ReShade shader's uniform is `<effect>.<uniform>`, e.g. `vkpost set Vibrance.Vibrance=0.3`. Each game also writes its settings into `settings` in its control folder, a tab-separated line per setting (effect, key, type, components, value, min, max, step, label, choices), for tools.

If something is wrong with a command (a setting that there isn't, a value it can't have, an unknown preset), `vkpost` prints it and ends with an error.

A command goes to every game with vkPost, `--app NAME` sends it to one (the name `vkpost status` shows). Games take it with their next frame, Vulkan and OpenGL games, native and Proton games, also in Steam's container runtime and in Flatpak apps. Each game has a folder in `~/.cache/vkPost/control` for that, which it removes when it ends; `remoteControl = off` in the config turns it off.

On the Steam Deck, the [Decky plugin](decky/README.md) does the same from the Quick Access menu, for the game that runs: sliders for sharpness, the frame rate limit, upscaling and the performance mode, adding and removing effects, presets, all settings, the before/after view, GPU times and screenshots. In Decky's developer settings, "Install Plugin From URL" with this address installs and updates it:
```
https://github.com/KowabungaOfficial/vkPost/releases/latest/download/vkPost-Decky-Plugin.zip
```

##### Key Names
`Home`, `End`, `Insert`, `Delete`, `PageUp`, `PageDown`, `F1` to `F12`, `Ctrl`, `Shift`, `Alt`, `Super`, `Esc`, `Enter`, `Space`, `Tab`, `Backspace`, `PrintScreen`, `Pause`, `ScrollLock`, `Numpad0` to `Numpad9`, letters (`a`) and digits (`1`), in any letter case. `Ctrl`, `Shift` and `Alt` are the left ones, the right ones are `RCtrl`, `RShift` and `RAlt`. All other keys have their X11 names, e.g. `KP_Add` or `minus`: the full list is in `/usr/include/X11/keysymdef.h` (without the `XK_` prefix).

Keys work in X11 and XWayland games (all Proton/Wine games) and in native Wayland games. On Wayland, vkPost listens to the keyboard of the game's own window through the game's Wayland connection, so keys only work while the game has focus, like in the game itself.

### Switching From vkBasalt
vkPost reads vkBasalt configs as they are. If you have no `vkPost.conf` of your own (e.g. `~/.config/vkPost/vkPost.conf` or one in the game's folder), your `vkBasalt.conf` is used, also when the AUR package's `/etc/vkPost.conf` is installed. This includes configs written by GOverlay. `VKBASALT_CONFIG` and `VKBASALT_CONFIG_FILE` work too.

The Steam Deck installer creates `~/.config/vkPost/vkPost.conf`, which is used instead of a `vkBasalt.conf`. Delete it to keep using your vkBasalt config.

Use `vkpost %command%` or `ENABLE_VKPOST=1` instead of `ENABLE_VKBASALT=1` and don't enable both layers at the same time, or the effects are applied twice.

`deband` is the newer Deband.fx 3.1 detection: vkBasalt's `debandAvgdiff`, `debandMaxdiff` and `debandMiddiff` aren't used, and `debandThreshold` and `debandWeber` take their place (the defaults work for most games).

---------------------------------------------------------
## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> Building From Source And Debugging

### Dependencies
Before building, you will need:
- GCC >= 11, or Clang with the C++ library of GCC >= 11 (libstdc++)
- Meson and Ninja
- X11 development files
- Wayland and xkbcommon development files (optional, for keys in native Wayland games; the libraries are loaded at run time, so the built vkPost doesn't need them installed)
- glslang
- SPIR-V Headers
- Vulkan Headers

### Building

**These instructions use `--prefix=/usr`, which is generally not recommended since vkPost will be installed in directories that are meant for the package manager. The alternative is not setting the prefix, it will then be installed in `/usr/local`. But you need to make sure that `ld` finds the library since /usr/local is very likely not in the default path.**

In general, prefer using distro provided packages.

```
git clone https://github.com/KowabungaOfficial/vkPost.git
cd vkPost
```

#### Docker

If you have Docker installed on your system, you can kick off the Docker build using: `./docker-build`. This will run both the 32 and 64-bit builds, and copy the results to the `out` directory.

If you don't have Docker installed or prefer not to use it, see the following sections.

#### 64bit

```
meson setup --buildtype=release --prefix=/usr builddir
ninja -C builddir install
```
#### 32bit

Make sure that `PKG_CONFIG_PATH=/usr/lib32/pkgconfig` and `--libdir=lib32` are correct for your distro and change them if needed. On Debian based distros you need to replace `lib32` with `lib/i386-linux-gnu`, for example.
```
ASFLAGS=--32 CFLAGS=-m32 CXXFLAGS=-m32 LDFLAGS=-m32 PKG_CONFIG_PATH=/usr/lib32/pkgconfig meson setup --prefix=/usr --buildtype=release --libdir=lib32 -Dwith_json=false builddir.32
ninja -C builddir.32 install
```

#### Build Options
- `-Dstatic_libstdcxx=true` links libstdc++ statically, for binaries that run on other distributions and the Steam Deck (the release tarballs are built like this)
- `-Dtests=true` builds the unit tests, run them with `meson test -C builddir`
- `-Dappend_libdir_vkpost=true` installs the library to `<libdir>/vkpost`. The layer manifest then has the library's full path and is named `vkPost.<arch>.json`, so 32 and 64-bit builds can be installed side by side (the Flatpak extension is built like this)
- `-Dwayland=disabled` builds without native Wayland key input (`auto` by default: used if wayland-client and xkbcommon are found)
- `-Dsystem_stb=enabled` uses the system's stb headers instead of the bundled ones, for distributions that unbundle libraries
- `-Doptimize_shaders=disabled` doesn't optimize the built in shaders with `glslangValidator -Os` (`auto` by default: used if glslang supports it)
- `-Dopengl=false` builds without the OpenGL version (`libvkpost-gl.so`) and the `vkpost` launcher; it needs no other dependencies, the OpenGL functions are loaded from the game
- `-Dgl_preload_path=/path/to/libvkpost-gl.so` sets the library path in the launcher, for installations outside of the system's library folders (default `<prefix>/$LIB/libvkpost-gl.so`)

#### Flatpak
The Flatpak extension is built from the checkout with:
```sh
flatpak-builder --user --install --install-deps-from=flathub --force-clean build-flatpak flatpak/org.freedesktop.Platform.VulkanLayer.vkPost.yml
```
`flatpak/test-in-sandbox.sh` then tests it inside a Flatpak sandbox (needs a display). `tests/test-install-flatpak.sh <bundle> <app id>` tests `install-flatpak.sh` with an installed app. `flatpak/make-flathub-submission.sh <tag>` writes the files for Flathub for a release.

#### Fedora and Debian Packages
The .rpm and .deb packages are built in containers of the distributions, for example with Docker:
```sh
docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src fedora:44 packaging/build-rpm.sh /out
docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src debian:bookworm packaging/build-deb.sh /out
docker run --rm -v "$PWD:/src:ro" -v "$PWD/packages:/out" -w /src i386/debian:bookworm packaging/build-deb.sh /out
```
`packaging/test-packages.sh /src/packages` installs them in a clean container (e.g. `ubuntu:24.04`) and checks that the 64 and 32-bit layers load with `/etc/vkPost.conf`.

#### Tests
`meson test -C builddir` runs the unit tests (config parsing, presets, per-game configs, LUTs, key names, text and pixel formats, screenshots), also in programs that are set to German and Turkish if the system has them (`sudo locale-gen de_DE.UTF-8 tr_TR.UTF-8`).

`tests/run-stress-tests.sh builddir` runs `vkpost-stress-test` without a window (it needs a driver with `VK_EXT_headless_surface`, e.g. lavapipe) under the validation layer with synchronization validation: many swapchain recreations at odd sizes from 1×1, several swapchains presented at once, devices presenting from several threads, the config rewritten while presenting, devices destroyed with their swapchains still alive, devices created like DXVK does, every surface format, on-screen messages, the before/after view and screenshots on every frame, and bypassed applications. Build with `-Db_sanitize=address,undefined` to run it, and the unit and runtime tests, with AddressSanitizer and UndefinedBehaviorSanitizer. `tests/fuzz/fuzz_parsers.cpp` is a libFuzzer harness for the config, `.cube` and key name parsers, the build command is at its top.

`tests/picture_test.py builddir` puts every effect on a picture, in a Vulkan and in an OpenGL program: the built-in effects have to do what they are for, and they and every shader of the collections in `RESHADE_SHADERS` the same in both (needs numpy and Pillow, and an X display). `tests/settings_app_test.py builddir` tests the settings app.

`tests/settings_test.py builddir` goes through every setting of every effect, in a Vulkan and in an OpenGL program: its lowest and highest value and each of its choices have to make a difference, its default written out must be the same as without it, a value that isn't one is the default, and changed while the program runs (`vkpost set`, a saved config) the picture has to be that of a fresh start. `tests/controls_test.py builddir` does the same for keys, controller buttons, messages, screenshots, reloading, the frame rate limit, the performance mode and the rest in games with a window, and `tests/check_settings.py builddir` compares the settings of the code with the config file and this README (all three need `-Dtests=true`).

`tests/run-gl-tests.sh builddir` tests the OpenGL version (build with `-Dtests=true`; the test programs need the OpenGL, EGL and X11 development files, and SDL2 for the SDL tests): GLX and EGL contexts, core, compatibility and legacy profiles, OpenGL ES 3.2 (also as if the driver had none of the optional ES extensions, with `VKPOST_GL_HIDE_EXTENSIONS`), OpenGL loaded directly or with `dlopen` and `dlsym` like SDL does, multisampled windows, resizes and framebuffer objects left bound, with debug contexts that report every OpenGL error vkPost would cause and a check of the program's OpenGL state after every frame. It checks what the window shows for every built-in effect, ReShade shaders (also the image orientation and passes that write the back buffer), the keys, screenshots, the before/after view, messages, presets, the launcher with OpenGL and Vulkan programs, OpenGL on Zink with both the OpenGL library and the Vulkan layer (the effects must be applied once), `--zink`, another overlay like MangoHud before and after vkPost, and SDL programs on X11 and on native Wayland (with sway), also ones that are quit while they draw or that start their window system again with OpenGL at another place in memory. It also checks depth from the window and from framebuffer objects, multisampled ones too, the control from outside with the `vkpost` command and the Decky plugin's backend, and `vkpost shaders` (CI downloads the collections it tests with it). `RESHADE_SHADERS` works like for the runtime tests, and runs every shader in desktop OpenGL and in OpenGL ES (`tests/reshade-expected-skips-es.txt` lists the ones ES can't run).

`tests/run-gl-supersampling-tests.sh builddir` tests supersampling for OpenGL games made for Linux: an SDL game says what it sees of its screen, its window and the mouse, and draws a pattern as fine as its pixels, which is an even grey on the screen if it was rendered larger and scaled down right. With GLX and EGL, core and old contexts, OpenGL ES, multisampled windows, several factors, clicks and mouse positions, windows that stay as large on the screen, that change their size, that the game saves and that it ignores, windows that the game resizes, moves, hides, opens again and puts into fullscreen by chance (`RANDOM_WINDOWS=50` for more of them), a program that asks the X server about everything in every way and has to see the same as on a screen that really is larger, threads with a window each, message boxes, crashes in vkPost, libraries that get between the game and vkPost, programs that use X11 in ways of their own (with xrandr installed), games that draw with Vulkan, Zink, and Wayland sessions with XWayland (with openbox, sway and Xwayland installed).

`tests/run-desktop-tests.sh builddir` checks `vkpost desktop`: the shaders it writes for Hyprland, KDE Plasma, GNOME and picom compile, the desktops' tools are called as they expect (with stand-ins), and with picom installed, on X11, that the screen really changes and changes back.

`tests/run-dx-tests.sh builddir` runs small Direct3D 9, 11 and 12 programs (`tests/windows/dxtest.c`, built with MinGW) under Wine with DXVK and VKD3D-Proton, the way Proton runs Windows games, and checks what their window shows without vkPost, with the layer, with the `vkpost` launcher, in a screenshot and with the toggle key, that the program doesn't get the settings menu's keys and clicks, and that it ends at once when it is quit while it draws (set `DXVK_DIR` and `VKD3D_DIR` to unpacked releases, `WINE` to the Wine binary).

`tests/run-gl-upscaling-tests.sh builddir` does the same for upscaling in OpenGL games: with whole factors every pixel of the game's has to be the same number of the screen's, with each kind of upscaler, GLX, EGL, OpenGL ES and old contexts, the mouse, windows, resolutions that the game has saved, games that draw with Vulkan, Zink and a Wayland session. `tests/gl_frames_test.py builddir` records every picture that an OpenGL program shows with frame generation, black frames and the CRT beam (a generated one has to be exactly half way between two of the game's), and which vsync vkPost asks a driver for (`tests/gl/swap_control.c`). `tests/run-texture-tests.sh builddir` checks anisotropic filtering and the level of detail, in Vulkan (also with descriptor heaps, as DXVK 3 uses them) and OpenGL, and that textures that must stay as they are do.

`tests/run-proton-wayland-tests.sh builddir [builddir32]` runs the same programs in GE-Proton's native Wayland mode (`PROTON_ENABLE_WAYLAND=1`) under a headless sway, 64 and 32-bit: what the screen shows without vkPost and with it, adaptive frame generation with the screen's refresh rate, a screenshot in the clipboard, upscaling of a game in fullscreen at a lower resolution (Direct3D and OpenGL), supersampling, which makes the program's desktop larger and has to turn lines as fine as its pixels into an even gray, in fullscreen, borderless and in windows, with Direct3D and OpenGL (also with Wine's X11 driver), each picture scaled once, by vkPost or with its filter in Proton, also with an overlay between them (`tests/overlay_test_layer.c` asks for what MangoHud and OBS do), two screens of different sizes that stay where they belong, what the game gets of the keys and the mouse while the settings menu is open (also one that has the mouse for itself), and crashes in vkPost while another thread of the program has Windows exceptions all the time (set `PROTON_DIR` to an unpacked GE-Proton release).

`tests/run-wayland-menu-tests.sh builddir` checks which keys, clicks and movements of the mouse reach a program in a native Wayland window while the settings menu is open, under a headless sway with a keyboard and a mouse of its own (build with `-Dtests=true`, with wayland-protocols; needs sway, grim and ImageMagick): Vulkan programs that listen to their input in the two ways there are, with the mouse locked, reading their events late, drawing slowly or making new input objects while the menu is open, two vkPosts in one process, the pointer over the menu, screens with a scale, a crash in vkPost while the menu is open, and SDL with OpenGL. It also quits programs while they draw.

`tests/run-crash-tests.sh builddir [every]` checks that games survive what goes wrong in vkPost (build with `-Dtests=true`): a test layer below vkPost (`tests/fault_test_layer.c`) lets its Vulkan calls fail, one at a time and all from there on, and crashes in them; the program has to go on without effects, and there has to be a crash log. Also while the program runs, with the settings menu open, when a thread's stack is used up, and in OpenGL. Then vkPost's requests for memory fail, one place of its code after the other (`tests/no_memory_library.cpp`). With `1` every single call is tried.

`tests/run-doctor-tests.sh builddir` runs `vkpost doctor` in a home folder of its own, in every shell there is (sh, dash, bash, busybox): installations that are fine and broken ones, games that ran, failed, crashed or never had vkPost, a Steam library with launch options, and what a report has in it and what not.

`tests/run-steam-runtime-tests.sh <SteamLinuxRuntime_sniper> builddir` runs programs in Steam's container runtime (Steam Linux Runtime 3.0 'sniper', which native Steam games and Proton use) the way `vkpost %command%` does in Steam, and checks that the OpenGL library and the Vulkan layer work inside the container (needs vkPost installed with the prefix `/usr`, and the runtime from `repo.steampowered.com`). CI also builds the Arch packages from every commit and installs them with `packaging/test-packages.sh`, like the Fedora, openSUSE, Debian and Ubuntu packages.

`tests/run-runtime-tests.sh builddir` runs vkcube with vkPost under the Vulkan validation layer (with synchronization validation) for every effect, broken configs, live reload, the toggle key, window resizes, presets, the before/after view, screenshots (and what they contain), on-screen messages, the performance mode, the settings menu with the keys and the mouse and what the game gets of them, hold to toggle, per-game configs, bypass, the frame limiter's timing and Auto HDR (with `tests/hdr_test_layer.c`, a layer that gives an X server of 10 bits an HDR10 surface, so the PQ signal on the screen can be measured in nits). It works on a real GPU or with Mesa's software renderer lavapipe, and starts Xvfb if there is no display. Set `RESHADE_SHADERS=/path/to/reshade-shaders:/path/to/SweetFX` to also test every ReShade shader in those folders; shaders listed in `tests/reshade-expected-skips.txt` must be skipped with a clean error, every other shader must run without validation errors. If sway, wtype, grim and vkcube-wayland are installed it also tests the toggle key, the clipboard and upscaling in a native Wayland window. CI runs all of it on every push, also with the sanitizers, fuzzes the parsers, with pinned versions of the reshade-shaders, SweetFX, prod80, qUINT, FXShaders and AstrayFX collections, builds the Flatpak extension and tests it inside a Flatpak sandbox, and builds the Fedora and Debian packages and installs them on several distributions.

#### Crashes

When something fails or crashes inside vkPost, it turns itself off, writes a crash log and lets the game go on without effects. The next start of the game is with vkPost again, as always.

- The crash log is `~/.cache/vkPost/crash/<game>.log` (Flatpak apps: `~/.var/app/<app>/cache/vkPost/crash/<game>.log`): what vkPost was doing, where it crashed, the GPU and driver, and vkPost's messages. It stays on your computer; please attach it to your [issue](https://github.com/KowabungaOfficial/vkPost/issues). Without a crash there is no log.
- An effect that only can't be set up (a shader with errors, for example) is left out, with a message on the screen; the others go on.
- vkPost can catch what happens in its own work, also when the driver crashes while vkPost calls it. It can't catch crashes of the game, Wine or the driver's own threads. A window that vkPost made HDR with `autohdr`, or upscales, can't always be given back to the game: there the game may have to be started again.
- `crashGuard = off` in the config (or `VKPOST_CRASH_GUARD=0`) turns the catching off, a crash in vkPost ends the game then.

#### Debug Output

The amount of debug output can be set with the `VKPOST_LOG_LEVEL` environment variable, e.g. `VKPOST_LOG_LEVEL=debug`.

Possible values are: `trace, debug, info, warn, error, none`.

By default the logger outputs to stderr, a file as output location can be set with the `VKPOST_LOG_FILE` env var, e.g. `VKPOST_LOG_FILE="vkPost.log"`.

If colors look wrong or the game shows garbage with vkPost, try `VKPOST_DISABLE_MUTABLE_FORMAT=1`. It makes vkPost copy the final image instead of rendering into the swapchain directly, which avoids driver bugs with `VK_KHR_swapchain_mutable_format`.

---------------------------------------------------------

## <img style="width: 18px; height: 18px;" src="misc/vkPostRightArrow.svg"> FAQ

#### Why is it called vkPost?
Based on vkBasalt, but takes the word Basalt out for Post, which hints at Post-Processing.
#### Does vkPost work with dxvk and vkd3d?
Yes.
#### Does it work on the Steam Deck?
Yes, see [Steam Deck And Other Distros](#-steam-deck-and-other-distros).
#### Does it work with Flatpak Steam or other Flatpak apps?
Yes, with one command, see [Flatpak](#flatpak-flatpak-steam-faugus-launcher-and-other-flatpak-apps).
#### Does it work with OpenGL games?
Yes, start them with the `vkpost` launcher like any other game, see [OpenGL Games](#opengl-games).
#### Why doesn't `ENABLE_VKPOST=1` work for OpenGL games?
Only the Vulkan loader reads it, to load the Vulkan layer, and OpenGL has no layers. vkPost gets into an OpenGL game by being loaded with the game (`LD_PRELOAD`), which is what the `vkpost` launcher does. Making `ENABLE_VKPOST=1` alone work would mean loading vkPost into every program on the computer (`/etc/ld.so.preload`), just to check the variable, so vkPost doesn't do that. `vkpost %command%` is the one thing to remember instead: it sets `ENABLE_VKPOST=1` for Vulkan games and loads the OpenGL version for OpenGL games.
#### Does it work in web browsers?
Yes, in Firefox and in Chrome and the browsers built on it, see [Web Browsers](#web-browsers).
#### A game has no effects, what now?
Run `vkpost doctor "the game's name"`, see [Check Your Setup](#check-your-setup).
#### Does it work on Wayland?
Yes. Effects and key bindings work in native Wayland games and in XWayland games.
#### Is there a GUI?
Two. The [settings app](#settings-app) (`vkpost-settings`) sets the effects of each game outside of it, and in the game the [settings menu](#settings-menu) (`menuKey`, `End` by default) changes them while you play. The config also reloads live, so any text editor works, and tools that write a `vkBasalt.conf` such as GOverlay work too. On the Steam Deck the [Decky plugin](decky/README.md) has the settings in the Quick Access menu. Anything else can control a game with the [`vkpost` command](#control-from-outside-the-game).
#### Do ReShade shaders work?
Yes, see [Reshade Fx Shaders](#reshade-fx-shaders). The built in compiler is ReShade 6.9.1, and compute shaders work too, in Vulkan, OpenGL and OpenGL ES games. Shaders that use depth need `depthCapture = on`.
#### Do RetroArch shaders work?
Yes, slang presets (`.slangp`) with librashader installed, see [RetroArch Shaders](#retroarch-shaders). The older GLSL and Cg presets (`.glslp`, `.cgp`) don't.
