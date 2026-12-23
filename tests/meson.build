unit_tests = executable('vkpost-unit-tests',
    'unit_tests.cpp',
    '../src/app_info.cpp',
    '../src/config.cpp',
    '../src/keyboard_input.cpp',
    '../src/keyboard_input_x11.cpp',
    '../src/logger.cpp',
    '../src/lut_cube.cpp',
    '../src/pixels.cpp',
    '../src/screenshot.cpp',
    '../src/stb_image_write.c',
    include_directories : vkPost_include_path,
    dependencies : [x11_dep, stb_deps, dependency('threads')],
    install : false)

test('unit tests', unit_tests)

# headless stress test program, run by tests/run-stress-tests.sh (needs a driver with VK_EXT_headless_surface)
vulkan_dep = dependency('vulkan', required: false)
if vulkan_dep.found()
    executable('vkpost-stress-test',
        'stress_test.cpp',
        dependencies : [vulkan_dep, dependency('threads')],
        install : false)
endif
