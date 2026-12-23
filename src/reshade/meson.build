# ReShade FX compiler, from https://github.com/crosire/reshade (v6.9.1, source/effect_*), BSD-3-Clause
reshade_src = [
    'effect_codegen_glsl.cpp',
    'effect_codegen_spirv.cpp',
    'effect_expression.cpp',
    'effect_lexer.cpp',
    'effect_parser_exp.cpp',
    'effect_parser_stmt.cpp',
    'effect_preprocessor.cpp',
    'effect_symbol_table.cpp',
]

cpp_args_reshade = cpp.get_supported_arguments(['-Wno-unknown-pragmas', '-Wno-range-loop-construct'])
# The compiler's asserts are internal checks for ReShade's own debug builds. In a debug build of vkPost a shader that
# trips one would abort the game, so they are always off, like in the ReShade releases.
cpp_args_reshade += '-DNDEBUG'

reshade_lib = static_library('reshade', reshade_src,
    include_directories: [vkPost_include_path, include_directories('.')],
    cpp_args: cpp_args_reshade,
    gnu_symbol_visibility: 'hidden'
)

reshade_dep = declare_dependency(
    link_with: [reshade_lib]
)
