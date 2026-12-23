subdir('shader')
subdir('reshade')

vkPost_src = [
    'buffer.cpp',
    'command_buffer.cpp',
    'app_info.cpp',
    'config.cpp',
    'descriptor_set.cpp',
    'effect_cas.cpp',
    'effect_color.cpp',
    'effect.cpp',
    'effect_deband.cpp',
    'effect_dls.cpp',
    'effect_fxaa.cpp',
    'effect_lut.cpp',
    'effect_reshade.cpp',
    'effect_simple.cpp',
    'effect_smaa.cpp',
    'effect_transfer.cpp',
    'fake_swapchain.cpp',
    'format.cpp',
    'framebuffer.cpp',
    'graphics_pipeline.cpp',
    'image.cpp',
    'image_view.cpp',
    'keyboard_input.cpp',
    'logger.cpp',
    'logical_swapchain.cpp',
    'lut_cube.cpp',
    'memory.cpp',
    'overlay.cpp',
    'pixels.cpp',
    'post.cpp',
    'renderpass.cpp',
    'reshade_uniforms.cpp',
    'sampler.cpp',
    'screenshot.cpp',
    'shader.cpp',
    'stb_image.c',
    'stb_image_resize.c',
    'stb_image_write.c',
    'util.cpp',
    'vkdispatch.cpp',
]

x11_dep = dependency('x11')

# stb: bundled in src/stb, or the system package for distributions that unbundle libraries
stb_dep = dependency('stb', required: get_option('system_stb'))
stb_c_args = []
if stb_dep.found()
    stb_c_args += '-DVKPOST_SYSTEM_STB=1'
    stb_deps = [stb_dep]
else
    stb_deps = [declare_dependency(include_directories: include_directories('stb'))]
endif

wayland_client_dep = dependency('wayland-client', required: get_option('wayland'))
xkbcommon_dep      = dependency('xkbcommon', required: get_option('wayland'))
wayland_deps       = []
vkPost_cpp_args    = []
if wayland_client_dep.found() and xkbcommon_dep.found()
    vkPost_src += 'keyboard_input_wayland.cpp'
    # only the headers: both libraries are loaded at run time (see keyboard_input_wayland.cpp)
    wayland_deps = [wayland_client_dep.partial_dependency(compile_args: true, includes: true),
                    xkbcommon_dep.partial_dependency(compile_args: true, includes: true),
                    dependency('dl')]
    vkPost_cpp_args += '-DVKPOST_WAYLAND=1'
endif

conf_paths = configuration_data()
conf_paths.set_quoted('SYSCONFDIR', join_paths(get_option('prefix'), get_option('sysconfdir')))
conf_paths.set_quoted('DATADIR', join_paths(get_option('prefix'), get_option('datadir')))
conf_paths.set_quoted('VKPOST_VERSION', meson.project_version())
api_version_parts = vulkan_api_version.split('.')
conf_paths.set('VKPOST_VULKAN_API_MAJOR', api_version_parts[0])
conf_paths.set('VKPOST_VULKAN_API_MINOR', api_version_parts[1])
conf_paths.set('VKPOST_VULKAN_API_PATCH', api_version_parts[2])

configure_file(output: 'config_paths.hpp',
               configuration : conf_paths)

# X11/X.h library contains many definitions (e.g. None)
# which conflicts with the rest codebase with with Meson --unity=on option
keyboard_input_x11_lib = static_library('keyboard_input_x11', 'keyboard_input_x11.cpp')

# Only vkPost_GetInstanceProcAddr and vkPost_GetDeviceProcAddr are exported. Symbols of the static libraries
# (ReShade compiler, libstdc++ when linked statically) stay local so they never mix with the game's own copies.
version_script = meson.current_source_dir() / 'vkpost.map'
vkPost_link_args = cpp.get_supported_link_arguments(['-Wl,--exclude-libs,ALL', '-Wl,--version-script=' + version_script])
if get_option('static_libstdcxx')
    vkPost_link_args += ['-static-libstdc++', '-static-libgcc']
endif

shared_library(meson.project_name().to_lower(),
    vkPost_src, shader_include,
    link_with: [keyboard_input_x11_lib],
    cpp_args: vkPost_cpp_args,
    c_args: stb_c_args,
    link_args: vkPost_link_args,
    link_depends: version_script,
    include_directories : vkPost_include_path,
    dependencies : [x11_dep, reshade_dep] + wayland_deps + stb_deps,
    gnu_symbol_visibility: 'hidden',
    install : true,
    install_dir : lib_dir)
