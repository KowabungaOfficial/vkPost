# Packaging

What the repository has for packaging vkPost. The release workflow (`.github/workflows/ci.yml`) builds the release
files from these; `.github/workflows/packaging.yml` builds the others from every change of them.

| Folder | What | Built by |
|---|---|---|
| `../AUR` | `vkpost` and `lib32-vkpost` for the AUR, and the Arch packages of a release | CI, and published to the AUR on a release |
| `rpm/` | the `.rpm` spec (Fedora, openSUSE), `build-rpm.sh` for a release's packages, `build-srpm.sh` for COPR | CI |
| `debian/` | the `.deb` packaging (Debian, Ubuntu), `build-deb.sh` for a release's packages | CI |
| `ppa/` | `build-source.sh`: the source package of an Ubuntu release, for a Launchpad PPA | you, on Ubuntu |
| `nix/` | `package.nix`, built by `../flake.nix` | Nix (and CI) |
| `gentoo/` | an overlay with `media-libs/vkpost`; `test-ebuild.sh` builds it in a Gentoo system | Portage (and CI) |
| `../flatpak` | the Flatpak extension of a release | CI |

## Fedora: COPR

[COPR](https://copr.fedorainfracloud.org) builds the rpm packages from this repository for every Fedora release, so
that they come with `dnf upgrade` (openSUSE keeps using the release's `.rpm`, the spec's build dependencies have
Fedora's names). `../.copr/Makefile` makes the source rpm
(`rpm/build-srpm.sh`); a commit after a release gets the version `<version>^<date>.git<commit>`.

Setting it up once, with a Fedora account:

1. Sign in at https://copr.fedorainfracloud.org and choose **New Project**: name `vkpost`; chroots: the
   `fedora-*-x86_64` and `fedora-*-i386` ones you want; tick
   **Multilib support** (so that 64-bit systems can install the 32-bit package from the i386 chroots).
2. In the project: **Packages**, **New package**, **SCM**: package name `vkpost`, clone URL
   `https://github.com/KowabungaOfficial/vkPost.git`, committish `main` (or leave it empty), spec file
   `packaging/rpm/vkpost.spec`, **Build SRPM with: make srpm**, and tick **Auto-rebuild** for builds on every push.
3. For the automatic builds: in the project's **Settings**, **Integrations**, copy the GitHub webhook URL, and add it
   to the repository on GitHub (**Settings**, **Webhooks**, **Add webhook**, content type `application/json`,
   just the push event).
4. Start the first build with **Rebuild** on the package.

Then everyone installs it with:
```sh
sudo dnf copr enable YOUR_FEDORA_NAME/vkpost
sudo dnf install vkpost vkpost.i686
```

## Ubuntu: a Launchpad PPA

Launchpad builds the `.deb` from a signed source package, for each Ubuntu release that you upload one for (24.04 and
newer). Setting it up once:

1. Make a Launchpad account at https://launchpad.net, add your GPG key to it (**Change details**, **OpenPGP keys**)
   and sign the Ubuntu Code of Conduct (on your Launchpad page).
2. On your Launchpad page, **Create a new PPA**: name `vkpost`. In the PPA's **Change details** you can add **i386**
   to the processors for 32-bit games, if the Ubuntu release builds the packages vkPost needs for it.

For every version, on Ubuntu with `devscripts` and `debhelper` installed, and `DEBFULLNAME` and `DEBEMAIL` of your
key:
```sh
packaging/ppa/build-source.sh noble          # Ubuntu 24.04; another upload of the same version: noble 2
dput ppa:YOUR_LAUNCHPAD_NAME/vkpost /tmp/vkpost-ppa-*/vkpost_*~noble_source.changes
```
and the same for the newer Ubuntu releases (each needs its own upload). Then everyone installs it with:
```sh
sudo add-apt-repository ppa:YOUR_LAUNCHPAD_NAME/vkpost
sudo apt install vkpost
```

## Nix

`nix build .#vkpost` (64-bit with the 32-bit layer on x86_64), `.#vkpost-32bit`, `nix develop` for a shell to build
vkPost in. `nix flake update` moves `flake.lock` to a newer nixpkgs.

## Gentoo

The ebuild for a new version is a copy of `vkpost-9999.ebuild` named `vkpost-<version>.ebuild`, then
`ebuild vkpost-<version>.ebuild manifest` for the `Manifest`. `test-ebuild.sh` builds this checkout with it for 64 and
32-bit in a Gentoo system (CI uses the `gentoo/stage3` container).
