# vkPost for Nix: the Vulkan layer (with its manifest's full path, like the Flatpak's), the OpenGL library and the vkpost
# launcher. Built by the repository's flake.nix; vkpost32 (the i686 build) adds the 32-bit layer for 32-bit games.
{
  lib,
  stdenv,
  meson,
  ninja,
  pkg-config,
  python3,
  glslang,
  vulkan-headers,
  libx11,
  libxcb,
  wayland,
  libxkbcommon,
  libavif,
  patchelf,
  wrapGAppsHook4,
  gobject-introspection,
  gtk4,
  libadwaita,
  # the settings app, vkpost-settings (GTK 4 with Python); the 32-bit package doesn't need its own
  withSettingsApp ? stdenv.hostPlatform.is64bit,
  src,
  version,
  vkpost32 ? null,
}:

stdenv.mkDerivation {
  pname = "vkpost";
  inherit version src;

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
    python3
    glslang
    patchelf
  ]
  ++ lib.optionals withSettingsApp [
    wrapGAppsHook4
    gobject-introspection
  ];

  buildInputs = [
    vulkan-headers
    libx11
    libxcb
    wayland
    libxkbcommon
  ]
  ++ lib.optionals withSettingsApp [
    gtk4
    libadwaita
  ];

  # only the settings app is wrapped (postFixup), not the launcher, whose environment games get
  dontWrapGApps = true;

  mesonFlags = [
    # the library in lib/vkpost and its full path in the manifest (vkPost.x86_64.json): the Vulkan loader finds it on NixOS,
    # next to the 32-bit one (vkPost.x86.json)
    (lib.mesonBool "append_libdir_vkpost" true)
    (lib.mesonEnable "wayland" true)
    (lib.mesonEnable "settings_app" withSettingsApp)
  ];

  postInstall = ''
    install -Dm644 ../config/vkPost.conf $out/etc/vkPost.conf
    install -Dm644 -t $out/share/vkPost/presets ../presets/*.conf
  ''
  + lib.optionalString (vkpost32 != null) ''
    # the 32-bit layer, so that one package covers 32-bit games too
    ln -s ${vkpost32}/share/vulkan/implicit_layer.d/vkPost.x86.json $out/share/vulkan/implicit_layer.d/
  '';

  # what vkPost loads at run time by name (libxcb's RandR and XInput, libavif, Wayland and xkbcommon) is found through
  # the libraries' RUNPATH, there is no /usr/lib on NixOS
  postFixup = ''
    for library in $out/lib/vkpost/libvkpost.so $out/lib/vkpost/libvkpost-gl.so; do
      [ -f "$library" ] && patchelf --add-rpath ${
        lib.makeLibraryPath [
          libxcb
          libavif
          wayland
          libxkbcommon
        ]
      } "$library"
    done
  ''
  + lib.optionalString withSettingsApp ''
    wrapProgram $out/bin/vkpost-settings "''${gappsWrapperArgs[@]}" \
      --set VKPOST_PYTHON ${python3.withPackages (packages: [ packages.pygobject3 ])}/bin/python3 \
      --set-default VKPOST_LAUNCHER $out/bin/vkpost
  '';

  meta = {
    description = "Vulkan and OpenGL post-processing layer for games, the continuation of vkBasalt";
    homepage = "https://github.com/KowabungaOfficial/vkPost";
    changelog = "https://github.com/KowabungaOfficial/vkPost/blob/main/CHANGELOG.md";
    license = with lib.licenses; [
      zlib
      bsd3
      mit
      publicDomain
    ];
    platforms = [
      "x86_64-linux"
      "i686-linux"
      "aarch64-linux"
    ];
    mainProgram = "vkpost";
  };
}
