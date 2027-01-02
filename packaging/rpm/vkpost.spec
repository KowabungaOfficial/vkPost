# vkPost for Fedora and openSUSE.
# Builds the 64-bit package vkpost, and with "rpmbuild --target i686 --define 'name_suffix -32bit'" the 32-bit one,
# vkpost-32bit, for 32-bit games; install both. The 32-bit one has its own name because zypper can't install two
# architectures of one package, like openSUSE's own -32bit packages.
# packaging/build-rpm.sh builds both in a Fedora container and sets Version from meson.build.
Name:           vkpost%{?name_suffix}
Version:        1.7.0
Release:        1%{?dist}
Summary:        Vulkan post processing layer for games, the continuation of vkBasalt%{?name_suffix: (32-bit)}
License:        Zlib AND BSD-3-Clause AND (MIT OR Unlicense) AND LicenseRef-Fedora-Public-Domain AND MIT
URL:            https://github.com/KowabungaOfficial/vkPost
Source0:        %{url}/releases/download/v%{version}/vkPost-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  meson
BuildRequires:  glslang
BuildRequires:  vulkan-headers
BuildRequires:  pkgconfig(x11)
BuildRequires:  pkgconfig(wayland-client)
BuildRequires:  pkgconfig(xkbcommon)
# loaded at run time, for key bindings in native Wayland games
Recommends:     libwayland-client
Recommends:     libxkbcommon
Recommends:     curl
Recommends:     libavif
%if !0%{?name_suffix:1}
# the settings app, vkpost-settings (Fedora's names, or openSUSE's)
Requires:       hicolor-icon-theme
Recommends:     python3-gobject
Recommends:     (typelib(Gtk) = 4.0 or gtk4)
Recommends:     (typelib(Adw) or libadwaita)
%endif

%description
vkPost enhances the visuals of Vulkan games and of DirectX games through DXVK and
VKD3D-Proton: sharpening, anti-aliasing, color correction, LUTs, debanding and
ReShade FX shaders, also for OpenGL games. Start a game with the vkpost launcher
(in Steam: vkpost %%command%%), which works for Vulkan, DirectX and OpenGL games;
ENABLE_VKPOST=1 enables it for Vulkan and DirectX games. vkpost-settings is the
settings app.

The default config is /etc/vkPost.conf. Install vkpost-32bit as well for
32-bit games.

%prep
%autosetup -n vkPost-%{version}

%build
%ifarch %{ix86}
# 32-bit build on a 64-bit system: link 32-bit too, and find the i686 libraries
export LDFLAGS="%{build_ldflags} -m32"
export PKG_CONFIG_LIBDIR=%{_libdir}/pkgconfig:%{_datadir}/pkgconfig
%endif
%meson -Db_ndebug=true
%meson_build

%install
%meson_install
install -Dpm644 config/vkPost.conf %{buildroot}%{_sysconfdir}/vkPost.conf
%if 0%{?name_suffix:1}
# the launcher is the same for both architectures, the 64-bit package has it
rm %{buildroot}%{_bindir}/vkpost
%else
install -Dpm644 -t %{buildroot}%{_datadir}/vkPost/presets presets/*.conf
%endif

%files
%license LICENSE src/reshade/LICENSE.md
%doc README.md CHANGELOG.md
%{_libdir}/libvkpost.so
%{_libdir}/libvkpost-gl.so
%if !0%{?name_suffix:1}
%{_bindir}/vkpost
%{_bindir}/vkpost-settings
%{_datadir}/vkPost/presets/
%{_datadir}/vkPost/settings/
%{_datadir}/applications/io.github.KowabungaOfficial.vkPost.desktop
%{_datadir}/metainfo/io.github.KowabungaOfficial.vkPost.metainfo.xml
%{_datadir}/icons/hicolor/scalable/apps/io.github.KowabungaOfficial.vkPost.svg
%endif
# the same file in vkpost and vkpost-32bit: the library name in it is found for either architecture
%{_datadir}/vulkan/implicit_layer.d/vkPost.json
%config(noreplace) %{_sysconfdir}/vkPost.conf

%changelog
* Sat Jan 02 2027 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.7.0-1
- Upscaling, frame generation, black frames and the CRT beam in OpenGL games;
  sharper textures; protection for OLED screens; a lower frame rate in the
  background

* Fri Jan 01 2027 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.6.2-1
- Every setting was tested and the ones that did nothing or the wrong thing
  fixed; mistakes in the config are told in the game; keys by their usual names

* Fri Jan 01 2027 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.6.1-1
- Fixes for games in German and Turkish, for windows with supersampling and for
  full disks; more kinds of crashes in vkPost don't end the game

* Thu Dec 31 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.6.0-1
- Supersampling in windows, and vkPost's own filter for it in OpenGL games for Windows

* Thu Dec 31 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.5.3-1
- One command installs vkPost for Flatpak apps and sets them up, so vkpost works in Steam, Faugus Launcher, Heroic and Lutris
  from Flathub like everywhere else, with the user's normal config; see CHANGELOG.md

* Thu Dec 31 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.5.2-1
- Supersampling in Windows games: the game finds a larger desktop from its start, so games that refused the larger resolution
  take it, and edges get smooth on X11, where Proton left out pixels; see CHANGELOG.md

* Thu Dec 31 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.5.1-1
- The Flatpak extension has the vkpost command and the OpenGL version, so supersampling in Windows games and OpenGL games
  work in Flatpak apps, which also use ~/.config/vkPost when they can read it; see CHANGELOG.md

* Wed Dec 30 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.5.0-1
- Supersampling: games render at more pixels than the screen has, for smooth edges in older games, in Vulkan and OpenGL
  games made for Linux and in Windows games with Proton 10 or later. Upscaling, Auto HDR and frame generation come on in
  programs where they never did after a resize, and a game goes on when they can't be set up; see CHANGELOG.md

* Tue Dec 29 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.4.0-1
- A settings app (vkpost-settings), effects that stay off the game's HUD, a performance mode, vkpost doctor, upscaling in
  native Wayland windows, depth effects in more games, more in the Steam Deck plugin; the settings menu's keys and clicks
  don't reach the game; fixes for ReShade shaders in Vulkan games; see CHANGELOG.md

* Tue Dec 29 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.3.1-1
- Fixes games crashing in GE-Proton's native Wayland mode. When something fails or crashes inside vkPost, it turns itself
  off, writes a crash log and the game goes on; see CHANGELOG.md

* Tue Dec 29 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.3.0-1
- HDR calibration patterns, the screen's color profile (ICC or .cube, per monitor), AVIF HDR screenshots, screenshots
  into the clipboard, the mouse and five languages in the settings menu, presets to share, temporal upscaling, frame
  generation at 3x, 4x and adaptive; fixes found by fuzzing; see CHANGELOG.md

* Mon Dec 28 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.2.0-1
- Upscaling (FSR 1, NIS, sharp bilinear, integer), frame generation, black frame insertion, a CRT beam simulator, HDR
  tone mapping, HDR screenshots, a low latency mode, controller buttons, shader hot reload, effects added in the
  settings menu and the scene's depth buffer; see CHANGELOG.md

* Mon Dec 28 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.1.0-1
- Auto HDR, temporal anti-aliasing, CMAA2, colorblind filters, NIS sharpening, a frame rate limiter and effects for
  the whole desktop; deband, RCAS and FXAA updated; see CHANGELOG.md

* Mon Dec 28 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.0.1-1
- Saving settings into configs with a preset in them twice, an empty [] line, a link, or a folder that can't be
  written; vkpost set checks the values of effects that aren't in use; see CHANGELOG.md

* Mon Dec 28 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 1.0.0-1
- A settings menu in the game, vkpost set and settings in the Steam Deck plugin, RetroArch shader presets with
  librashader, web browsers, LUTs interpolated in the shader and dithered, see CHANGELOG.md

* Sun Dec 27 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.9.2-1
- The release files load on Ubuntu 22.04, installer and launcher fixes, see CHANGELOG.md

* Sat Dec 26 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.9.1-1
- ARM64 builds, ReShade shaders named like a built-in effect run again, release files with names that say what
  they're for, see CHANGELOG.md

* Thu Dec 24 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.9.0-1
- ReShade compute shaders, OpenGL ES games, depth in OpenGL games, HDR for the built-in effects, control from outside
  the game and shader downloads, see CHANGELOG.md

* Wed Dec 23 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.8.0-1
- OpenGL games and the vkpost launcher for every game, see CHANGELOG.md

* Tue Dec 22 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.7.0-1
- Presets, per-game configs, screenshots, before/after view and on-screen messages, see CHANGELOG.md

* Tue Dec 22 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.6.2-1
- First release with Fedora and openSUSE packages, see CHANGELOG.md

* Tue Dec 22 2026 Kowabunga <77234307+KowabungaOfficial@users.noreply.github.com> - 0.6.1-1
- RPM packages for Fedora
