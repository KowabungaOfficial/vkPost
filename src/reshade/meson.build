# ReShade FX compiler, from https://github.com/crosire/reshade (v6.8.0, source/effect_*), BSD-3-Clause
reshade_src = [
    'effect_codegen_spirv.cpp',
    'effect_expression.cpp',
    'effect_lexer.cpp',
    'effect_parser_exp.cpp',
    'effect_parser_stmt.cpp',
    'effect_preprocessor.cpp',
    'effect_symbol_table.cpp',
]

cpp_args_reshade = cpp.get_supported_arguments(['-Wno-unknown-pragmas', '-Wno-range-loop-construct'])

reshade_lib = static_library('reshade', reshade_src,
    include_directories: [vkPost_include_path, include_directories('.')],
    cpp_args: cpp_args_reshade,
    gnu_symbol_visibility: 'hidden'
)

reshade_dep = declare_dependency(
    link_with: [reshade_lib]
)
