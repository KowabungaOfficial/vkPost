{
  description = "vkPost: a Vulkan and OpenGL post-processing layer for games, the continuation of vkBasalt";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      lib = nixpkgs.lib;
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = f: lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
      # the version of meson.build: "    version: '1.4.0',"
      versionLine = lib.findFirst (line: lib.hasPrefix "version:" (lib.trim line)) "version: '0'" (
        lib.splitString "\n" (builtins.readFile ./meson.build)
      );
      version = builtins.elemAt (lib.splitString "'" versionLine) 1;
      src = lib.cleanSourceWith {
        src = ./.;
        # only what the build needs: not the build folders, the website or the other packaging
        filter =
          path: type:
          let
            relative = lib.removePrefix (toString ./. + "/") (toString path);
          in
          !(lib.hasPrefix "build" relative)
          && !(lib.elem relative [
            "site"
            "decky"
            "flatpak"
            "docker"
            "AUR"
            "tests"
          ]);
      };
      vkpostFor =
        pkgs: extra:
        pkgs.callPackage ./packaging/nix/package.nix (
          {
            inherit src version;
          }
          // extra
        );
    in
    {
      packages = forAllSystems (
        pkgs:
        let
          vkpost32 = if pkgs.stdenv.hostPlatform.isx86_64 then vkpostFor pkgs.pkgsi686Linux { } else null;
        in
        {
          # 64-bit, with the 32-bit layer on x86_64
          vkpost = vkpostFor pkgs { inherit vkpost32; };
          default = self.packages.${pkgs.stdenv.hostPlatform.system}.vkpost;
        }
        // lib.optionalAttrs (vkpost32 != null) { vkpost-32bit = vkpost32; }
      );

      overlays.default = final: prev: {
        vkpost = vkpostFor final {
          vkpost32 = if final.stdenv.hostPlatform.isx86_64 then vkpostFor final.pkgsi686Linux { } else null;
        };
      };

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ (vkpostFor pkgs { }) ];
          packages = with pkgs; [
            vulkan-tools
            vulkan-validation-layers
            clang-tools
            python3Packages.pillow
          ];
        };
      });

      formatter = forAllSystems (pkgs: pkgs.nixfmt);
    };
}
