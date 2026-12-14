# Changelog

## 0.5.0 (unreleased)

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
