# Copyright 2026 KowabungaOfficial
# Distributed under the terms of the zlib license, like vkPost

EAPI=8

PYTHON_COMPAT=( python3_{11..14} )
inherit meson-multilib optfeature python-any-r1 xdg

DESCRIPTION="Vulkan and OpenGL post-processing layer for games, the continuation of vkBasalt"
HOMEPAGE="https://github.com/KowabungaOfficial/vkPost"

if [[ ${PV} == 9999 ]]; then
	inherit git-r3
	EGIT_REPO_URI="https://github.com/KowabungaOfficial/vkPost.git"
else
	SRC_URI="https://github.com/KowabungaOfficial/vkPost/archive/refs/tags/v${PV}.tar.gz -> ${P}.tar.gz"
	S="${WORKDIR}/vkPost-${PV}"
	KEYWORDS="~amd64 ~arm64"
fi

# vkPost (zlib), ReShade's compiler (BSD), stb (MIT or Unlicense), SMAA, FXAA and the other shaders (MIT), libavif's
# header (BSD-2), the menu's font (public domain)
LICENSE="ZLIB BSD BSD-2 MIT || ( MIT Unlicense ) public-domain"
SLOT="0"
IUSE="+opengl wayland"

# libxcb's RandR and XInput, Wayland, xkbcommon and libavif are loaded at run time when they are there
RDEPEND="
	x11-libs/libX11[${MULTILIB_USEDEP}]
	x11-libs/libxcb[${MULTILIB_USEDEP}]
	wayland? (
		dev-libs/wayland[${MULTILIB_USEDEP}]
		x11-libs/libxkbcommon[${MULTILIB_USEDEP}]
	)
"
DEPEND="
	${RDEPEND}
	dev-util/vulkan-headers
"
BDEPEND="
	${PYTHON_DEPS}
	dev-util/glslang
	virtual/pkgconfig
"

multilib_src_configure() {
	local emesonargs=(
		$(meson_feature wayland)
		$(meson_use opengl)
		$(meson_native_use_feature opengl settings_app)
		-Dsystem_stb=disabled
	)
	meson_src_configure
}

multilib_src_install() {
	meson_install
	# one launcher serves 64 and 32-bit games ($LIB in the library's path), the native ABI's (installed last)
	if ! multilib_is_native_abi; then
		rm -f "${ED}"/usr/bin/vkpost || die
	fi
}

DOCS=( README.md CHANGELOG.md )

multilib_src_install_all() {
	insinto /etc
	doins config/vkPost.conf
	if [[ -d presets ]]; then
		insinto /usr/share/vkPost/presets
		doins presets/*.conf
	fi
	einstalldocs
}

pkg_postinst() {
	xdg_pkg_postinst
	optfeature "HDR screenshots as AVIF" media-libs/libavif
	optfeature "the settings app, vkpost-settings" \
		"dev-python/pygobject gui-libs/gtk:4[introspection] gui-libs/libadwaita[introspection]"
	optfeature "downloading shaders with vkpost shaders install" net-misc/curl
	elog "Start a game with the vkpost launcher (in Steam: vkpost %command%), or with ENABLE_VKPOST=1 for"
	elog "Vulkan and DirectX games. The default config is /etc/vkPost.conf, your own goes into"
	elog "~/.config/vkPost/vkPost.conf."
}
