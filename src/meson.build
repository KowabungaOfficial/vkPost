subdir('shader')
subdir('reshade')

# the built-in effects written as ReShade FX shaders (see shader/fx/embed_fx.py)
builtin_fx = custom_target('builtin_fx',
    input: files('shader/fx/TAA.fx', 'shader/fx/CMAA2.fx', 'shader/fx/FrameGen.fx', 'shader/fx/TemporalUpscale.fx',
                 'shader/fx/Hud.fx', 'shader/fx/Oled.fx'),
    output: 'builtin_fx.hpp',
    command: [find_program('python3'), files('shader/fx/embed_fx.py'), '@OUTPUT@', '@INPUT@'])

vkPost_src = [
    'buffer.cpp',
    'command_buffer.cpp',
    'app_info.cpp',
    'config.cpp',
    'crash_guard.cpp',
    'depth_tracker.cpp',
    'descriptor_set.cpp',
    'effect_cas.cpp',
    'effect_color.cpp',
    'effect.cpp',
    'effect_deband.cpp',
    'effect_dls.cpp',
    'effect_fxaa.cpp',
    'effect_grain.cpp',
    'effect_lut.cpp',
    'icc_profile.cpp',
    'effect_rcas.cpp',
    'effect_vignette.cpp',
    'effect_autohdr.cpp',
    'effect_params.cpp',
    'effect_reshade.cpp',
    'effect_simple.cpp',
    'effect_smaa.cpp',
    'effect_transfer.cpp',
    'effect_upscale.cpp',
    'texture_settings.cpp',
    'upscaling.cpp',
    'fake_swapchain.cpp',
    'format.cpp',
    'framebuffer.cpp',
    'graphics_pipeline.cpp',
    'image.cpp',
    'image_view.cpp',
    'keyboard_input.cpp',
    'gamepad_input.cpp',
    'logger.cpp',
    'logical_swapchain.cpp',
    'lut_cube.cpp',
    'memory.cpp',
    'overlay.cpp',
    'pixels.cpp',
    'presentation.cpp',
    'post.cpp',
    'program_end.cpp',
    'renderpass.cpp',
    'reshade_common.cpp',
    'reshade_preset.cpp',
    'retroarch_common.cpp',
    'effect_retroarch.cpp',
    'disk_cache.cpp',
    'pipeline_cache.cpp',
    'remote_control.cpp',
    'performance_mode.cpp',
    'run_record.cpp',
    'reshade_uniforms.cpp',
    'runtime_control.cpp',
    'frame_limiter.cpp',
    'sampler.cpp',
    'screenshot.cpp',
    'avif_writer.cpp',
    'settings.cpp',
    'setting_check.cpp',
    'proton_scale.cpp',
    'supersampling.cpp',
    'larger_screen.cpp',
    'wine_window.cpp',
    'translations.cpp',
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

# vkPost's own X11 connection for the mouse in the menu, monitor names and the clipboard: libxcb's header only, the
# library is loaded at run time (see x11_client.cpp)
xcb_args = []
if cpp.has_header('xcb/xcb.h')
    vkPost_src += 'x11_client.cpp'
    xcb_args += '-DVKPOST_XCB=1'
endif

wayland_client_dep = dependency('wayland-client', required: get_option('wayland'))
xkbcommon_dep      = dependency('xkbcommon', required: get_option('wayland'))
wayland_deps       = []
vkPost_cpp_args    = xcb_args
if wayland_client_dep.found() and xkbcommon_dep.found()
    vkPost_src += ['keyboard_input_wayland.cpp', 'wayland_hold.cpp']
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
# --gc-sections leaves out the parts of the static libstdc++ that vkPost doesn't use; random_device's needs glibc 2.36
# (arc4random), and the release files have to load with Ubuntu 22.04's 2.35 (packaging/check-glibc.sh checks it)
if get_option('static_libstdcxx')
    vkPost_link_args += ['-static-libstdc++', '-static-libgcc', '-Wl,--gc-sections']
endif

vkpost_layer = shared_library(meson.project_name().to_lower(),
    vkPost_src, shader_include, builtin_fx,
    link_with: [keyboard_input_x11_lib],
    cpp_args: vkPost_cpp_args + (get_option('tests') ? ['-DVKPOST_TESTS=1'] : []),
    c_args: stb_c_args,
    link_args: vkPost_link_args,
    link_depends: version_script,
    include_directories : vkPost_include_path,
    dependencies : [x11_dep, reshade_dep] + wayland_deps + stb_deps,
    gnu_symbol_visibility: 'hidden',
    install : true,
    install_dir : lib_dir)

# The OpenGL version: libvkpost-gl.so, loaded into games with LD_PRELOAD by the vkpost launcher (which also enables the
# Vulkan layer, so that it works for every game). It shares
# the config, the controls, the built-in effects' shaders and the ReShade compiler with the Vulkan layer.
if get_option('opengl')
    gl_common_src = [
        'app_info.cpp',
        'config.cpp',
        'crash_guard.cpp',
        'effect_params.cpp',
        'icc_profile.cpp',
        'keyboard_input.cpp',
    'gamepad_input.cpp',
        'logger.cpp',
        'lut_cube.cpp',
        'pixels.cpp',
        'reshade_common.cpp',
        'reshade_preset.cpp',
        'retroarch_common.cpp',
        'disk_cache.cpp',
        'remote_control.cpp',
        'performance_mode.cpp',
        'presentation.cpp',
        'run_record.cpp',
        'reshade_uniforms.cpp',
        'runtime_control.cpp',
        'frame_limiter.cpp',
        'screenshot.cpp',
        'avif_writer.cpp',
        'settings.cpp',
        'setting_check.cpp',
        'supersampling.cpp',
        'texture_settings.cpp',
        'translations.cpp',
        'upscaling.cpp',
        'stb_image.c',
        'stb_image_resize.c',
        'stb_image_write.c',
        'util.cpp',
    ]
    if wayland_client_dep.found() and xkbcommon_dep.found()
        gl_common_src += ['keyboard_input_wayland.cpp', 'wayland_hold.cpp']
    endif
    if xcb_args.length() > 0
        gl_common_src += 'x11_client.cpp'
    endif

    gl_src = [
        'gl/gl_api.cpp',
        'gl/gl_effects.cpp',
        'gl/gl_hooks.cpp',
        'gl/gl_reshade.cpp',
        'gl/gl_retroarch.cpp',
        'gl/gl_runtime.cpp',
        'gl/supersampled_modes.cpp',
        'gl/swap_interval.cpp',
        'gl/gl_state.cpp',
        'gl/offscreen.cpp',
        'gl/own_size.cpp',
        'gl/wine_scale.cpp',
        'gl/wine_wayland.cpp',
        'gl/real_function.cpp',
        'gl/texture_hooks.cpp',
        'gl/x11_screen.cpp',
        'larger_screen.cpp',
        'wine_window.cpp',
        'program_end.cpp',
    ]

    # the built-in shaders as OpenGL GLSL (see gl/embed_shaders.py)
    gl_shader_files = []
    foreach shader : shader_src
        gl_shader_files += files('shader' / shader)
    endforeach
    gl_shader_sources = custom_target('gl_shader_sources',
        input: gl_shader_files,
        output: 'gl_shader_sources.hpp',
        command: [find_program('python3'), files('gl/embed_shaders.py'), '@OUTPUT@', '@INPUT@'],
        depend_files: files('shader/smaa.h', 'shader/smaa_settings.h', 'shader/fxaa3_11.h'))

    gl_version_script = meson.current_source_dir() / 'gl/vkpost-gl.map'
    # -Bsymbolic-functions: the functions vkPost hands out are its own, also when another library that was preloaded before it
    # has some with the same names (MangoHud)
    gl_link_args = cpp.get_supported_link_arguments(['-Wl,--exclude-libs,ALL', '-Wl,-Bsymbolic-functions', '-Wl,--version-script=' + gl_version_script])
    if get_option('static_libstdcxx')
        gl_link_args += ['-static-libstdc++', '-static-libgcc', '-Wl,--gc-sections']
    endif

    shared_library('vkpost-gl',
        gl_common_src, gl_src, gl_shader_sources, builtin_fx,
        link_with: [keyboard_input_x11_lib],
        cpp_args: vkPost_cpp_args + (get_option('tests') ? ['-DVKPOST_TESTS=1'] : []),
        c_args: stb_c_args,
        link_args: gl_link_args,
        link_depends: gl_version_script,
        include_directories: [vkPost_include_path, include_directories('gl')],
        dependencies: [x11_dep, reshade_dep, dependency('dl')] + wayland_deps + stb_deps,
        gnu_symbol_visibility: 'hidden',
        name_prefix: 'lib',
        install: true,
        install_dir: lib_dir)

    # the vkpost launcher, with the library's path for the dynamic loader: <prefix>/$LIB/libvkpost-gl.so, where $LIB is the
    # library folder of each program, so that one launcher serves 64 and 32-bit games. That only works when the
    # library is installed into the system's library folders (libdir as the system has it), else the path is fixed.
    gl_library = get_option('gl_preload_path')
    if gl_library == ''
        gl_library = get_option('prefix') / '$LIB' / 'libvkpost-gl.so'
        if get_option('append_libdir_vkpost')
            gl_library = get_option('prefix') / lib_dir / 'libvkpost-gl.so'
        endif
    endif
    gl_launcher_conf = configuration_data()
    gl_launcher_conf.set('gl_library', gl_library)
    gl_launcher_conf.set('sysconfdir', get_option('prefix') / get_option('sysconfdir'))
    gl_launcher_conf.set('datadir', get_option('prefix') / get_option('datadir'))
    gl_launcher_conf.set('version', meson.project_version())
    configure_file(input: 'vkpost.in',
        output: 'vkpost',
        configuration: gl_launcher_conf,
        install: true,
        install_dir: get_option('bindir'),
        install_mode: 'rwxr-xr-x')
endif
