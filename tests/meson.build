unit_tests = executable('vkpost-unit-tests',
    'unit_tests.cpp',
    '../src/app_info.cpp',
    '../src/config.cpp',
    '../src/crash_guard.cpp',
    '../src/depth_tracker.cpp',
    '../src/disk_cache.cpp',
    '../src/keyboard_input.cpp',
    '../src/gamepad_input.cpp',
    '../src/keyboard_input_x11.cpp',
    '../src/logger.cpp',
    '../src/lut_cube.cpp',
    '../src/pixels.cpp',
    '../src/reshade_common.cpp',
    '../src/reshade_preset.cpp',
    '../src/reshade_uniforms.cpp',
    '../src/retroarch_common.cpp',
    '../src/remote_control.cpp',
    '../src/performance_mode.cpp',
    '../src/run_record.cpp',
    '../src/runtime_control.cpp',
    '../src/frame_limiter.cpp',
    '../src/effect_params.cpp',
    '../src/icc_profile.cpp',
    '../src/format.cpp',
    '../src/screenshot.cpp',
    '../src/avif_writer.cpp',
    '../src/settings.cpp',
    '../src/setting_check.cpp',
    '../src/proton_scale.cpp',
    '../src/supersampling.cpp',
    '../src/texture_settings.cpp',
    '../src/upscaling.cpp',
    '../src/larger_screen.cpp',
    '../src/wine_window.cpp',
    '../src/gl/own_size.cpp',
    '../src/presentation.cpp',
    '../src/translations.cpp',
    '../src/stb_image.c',
    '../src/stb_image_resize.c',
    '../src/stb_image_write.c',
    xcb_args.length() > 0 ? ['../src/x11_client.cpp'] : [],
    builtin_fx,
    glsl_generator.process('../src/shader/protonscale.comp.glsl'),
    cpp_args : xcb_args,
    include_directories : vkPost_include_path,
    dependencies : [x11_dep, reshade_dep, stb_deps, dependency('threads'), dependency('dl')],
    install : false)

test('unit tests', unit_tests, timeout : 300)
# in a program that uses the system's language: 0,5 instead of 0.5, and letters that aren't English ones (skipped without it)
foreach language : ['de_DE', 'tr_TR']
    test('unit tests in ' + language, unit_tests, env : ['VKPOST_TEST_LOCALE=' + language + '.UTF-8'], is_parallel : false, timeout : 300)
endforeach

# the Decky plugin's backend, without Decky
python3 = find_program('python3', required: false)
if python3.found()
    test('decky backend', python3, args: files('decky_backend_test.py'), timeout: 120)
endif

# headless stress test program, run by tests/run-stress-tests.sh (needs a driver with VK_EXT_headless_surface)
vulkan_dep = dependency('vulkan', required: false)
if vulkan_dep.found()
    executable('vkpost-stress-test',
        'stress_test.cpp',
        dependencies : [vulkan_dep, dependency('threads')],
        install : false)
    # anisotropicFiltering and textureLodBias
    texture_test_shaders = []
    foreach stage : ['vert', 'frag']
        texture_test_shaders += custom_target('texture_test.' + stage + '.h',
            input : 'shaders/texture_test.' + stage,
            output : 'texture_test.' + stage + '.h',
            command : [find_program('glslangValidator'), '-V', '@INPUT@', '-o', '@OUTPUT@', '--vn', 'texture_test_' + stage])
    endforeach
    executable('vkpost-vulkan-texture-test',
        'vulkan_texture_test.cpp', texture_test_shaders,
        dependencies : [vulkan_dep],
        install : false)
    # depth capture: render passes, dynamic rendering and the layouts games leave the depth buffer in
    executable('vkpost-depth-test',
        'depth_test.cpp',
        dependencies : [vulkan_dep, dependency('threads')],
        install : false)
endif

# a layer that fakes an HDR10 surface on an X server of depth 30, for testing Auto HDR (see run-runtime-tests.sh)
if vulkan_dep.found()
    shared_module('vkpost-test-hdr-layer', 'hdr_test_layer.c',
        dependencies : [vulkan_dep],
        gnu_symbol_visibility : 'hidden',
        install : false)
    # lets Vulkan calls of vkPost fail or crash, for tests/run-crash-tests.sh
    shared_module('vkpost-test-fault-layer', 'fault_test_layer.c',
        dependencies : [vulkan_dep, dependency('dl')],
        gnu_symbol_visibility : 'hidden',
        install : false)
    # lets vkPost's requests for memory fail, for the same script
    shared_library('vkpost-test-no-memory', 'no_memory_library.cpp',
        dependencies : [dependency('threads'), dependency('dl')],
        install : false)
    if x11_dep.found()
        executable('vkpost-autohdr-switch-test', 'autohdr_switch_test.c',
            dependencies : [vulkan_dep, x11_dep],
            install : false)
    endif
endif

# a controller for tests/controls_test.py, on computers without one
shared_library('vkpost-test-controller', 'controller_library.c',
    dependencies : [dependency('dl')],
    install : false)

# the built-in effects on images of SDR and HDR swapchains, with the layer's own objects (needs a Vulkan device)
if vulkan_dep.found()
    effect_tests = executable('vkpost-effect-tests',
        'effect_tests.cpp', shader_include,
        objects : vkpost_layer.extract_all_objects(recursive : true),
        link_with : [keyboard_input_x11_lib],
        include_directories : vkPost_include_path,
        dependencies : [vulkan_dep, x11_dep, reshade_dep, stb_deps, dependency('threads')] + wayland_deps,
        install : false)
    test('effect tests', effect_tests, timeout : 600)
    test('effect tests in tr_TR', effect_tests, env : ['VKPOST_TEST_LOCALE=tr_TR.UTF-8'], timeout : 600)
endif

# OpenGL programs for tests/run-gl-tests.sh
gl_dep  = dependency('gl', required: false)
egl_dep = dependency('egl', required: false)
if get_option('opengl') and gl_dep.found() and egl_dep.found()
    executable('vkpost-gl-test-app',
        'gl/gl_test_app.c',
        dependencies : [gl_dep, egl_dep, x11_dep, dependency('dl')],
        install : false)
    executable('vkpost-gl-texture-test',
        'gl/gl_texture_test.c',
        dependencies : [gl_dep, x11_dep],
        install : false)
    executable('vkpost-gl-stress-test',
        'gl/gl_stress_test.c',
        dependencies : [gl_dep, egl_dep, x11_dep, dependency('threads')],
        install : false)
    shared_library('vkpost-gl-overlay',
        'gl/overlay.c',
        dependencies : [dependency('dl'), x11_dep.partial_dependency(compile_args : true, includes : true)],
        install : false)
    shared_library('vkpost-gl-between',
        'gl/between.c',
        dependencies : [dependency('dl')],
        install : false)
    shared_library('vkpost-gl-swap-control',
        'gl/swap_control.c',
        dependencies : [dependency('dl'), x11_dep],
        install : false)
    shared_library('vkpost-gl-next-test',
        'gl/next_test.c',
        dependencies : [dependency('dl')],
        install : false)
    # the structures of X11's extension libraries that vkPost has copies of
    x11_extension_deps = []
    foreach library : ['xrandr', 'xi', 'xinerama', 'xxf86vm']
        x11_extension_deps += dependency(library, required : false)
    endforeach
    if x11_extension_deps[0].found() and x11_extension_deps[1].found() and x11_extension_deps[2].found() and x11_extension_deps[3].found()
        executable('vkpost-x11-types-test',
            'x11_types_test.cpp',
            dependencies : [x11_dep] + x11_extension_deps,
            install : false)
    endif
    xcb_dep = dependency('xcb', required : false)
    if xcb_dep.found()
        executable('vkpost-gl-x11-ways-test',
            'gl/x11_ways_test.c',
            dependencies : [x11_dep, gl_dep, xcb_dep, dependency('dl')],
            install : false)
    endif
    # asks the X server about everything in every way, for tests/run-gl-supersampling-tests.sh
    same_screen_deps  = [gl_dep]
    same_screen_found = true
    foreach name : ['x11', 'xext', 'xi', 'xfixes', 'xinerama', 'xrandr']
        library = dependency(name, required : false)
        same_screen_deps += library
        same_screen_found = same_screen_found and library.found()
    endforeach
    if same_screen_found
        executable('vkpost-gl-x11-same-screen-test', 'gl/x11_same_screen_test.c',
            dependencies : same_screen_deps,
            install : false)
    endif
    sdl_dep = dependency('sdl2', required: false)
    if sdl_dep.found()
        executable('vkpost-gl-larger-screen-test',
            'gl/larger_screen_test.c',
            dependencies : [sdl_dep, gl_dep],
            install : false)
        executable('vkpost-gl-random-windows-test',
            'gl/random_windows_test.c',
            dependencies : [sdl_dep, gl_dep, x11_dep, meson.get_compiler('c').find_library('m', required : false)],
            install : false)
        if vulkan_dep.found()
            executable('vkpost-vulkan-window-test',
                'gl/vulkan_window_test.c',
                dependencies : [sdl_dep, vulkan_dep],
                install : false)
        endif
        executable('vkpost-gl-sdl-test',
            'gl/gl_sdl_test.c',
            dependencies : [sdl_dep, dependency('dl')],
            install : false)
        executable('vkpost-gl-reload-test',
            'gl/reload_test.c',
            dependencies : [sdl_dep],
            install : false)
    endif
endif

# native Wayland programs for the settings menu's test in tests/run-runtime-tests.sh: one that prints its input, and one
# that is a keyboard and a mouse
wayland_test_dep      = dependency('wayland-client', required: false)
wayland_protocols_dep = dependency('wayland-protocols', required: false)
wayland_scanner       = find_program('wayland-scanner', required: false)
xkbcommon_test_dep    = dependency('xkbcommon', required: false)
if vulkan_dep.found() and wayland_test_dep.found() and wayland_protocols_dep.found() and wayland_scanner.found() and xkbcommon_test_dep.found()
    protocols       = wayland_protocols_dep.get_variable('pkgdatadir')
    protocol_source = []
    foreach protocol : ['stable/xdg-shell/xdg-shell.xml', 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
        'unstable/relative-pointer/relative-pointer-unstable-v1.xml']
        foreach kind : [['client-header', '@BASENAME@-client-protocol.h'], ['private-code', '@BASENAME@-protocol.c']]
            protocol_source += custom_target(
                input : protocols / protocol,
                output : kind[1],
                command : [wayland_scanner, kind[0], '@INPUT@', '@OUTPUT@'])
        endforeach
    endforeach
    executable('vkpost-wayland-input-test',
        'wayland/input_test.c', protocol_source,
        dependencies : [vulkan_dep, wayland_test_dep, dependency('threads')],
        install : false)
    executable('vkpost-wayland-send-input',
        'wayland/send_input.c',
        dependencies : [wayland_test_dep, xkbcommon_test_dep],
        install : false)
endif
