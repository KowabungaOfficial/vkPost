unit_tests = executable('vkpost-unit-tests',
    'unit_tests.cpp',
    '../src/config.cpp',
    '../src/keyboard_input.cpp',
    '../src/keyboard_input_x11.cpp',
    '../src/logger.cpp',
    '../src/lut_cube.cpp',
    include_directories : vkPost_include_path,
    dependencies : [x11_dep],
    install : false)

test('unit tests', unit_tests)
