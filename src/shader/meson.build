shader_src = [
    'autohdr.frag.glsl',
    'cas.frag.glsl',
    'color.frag.glsl',
    'colorblind.frag.glsl',
    'deband.frag.glsl',
    'dls.frag.glsl',
    'full_screen_triangle.vert.glsl',
    'fxaa.frag.glsl',
    'grain.frag.glsl',
    'hdrtonemap.frag.glsl',
    'easu.frag.glsl',
    'upscale.frag.glsl',
    'supersample.frag.glsl',
    'protonscale.comp.glsl',
    'nisscale.frag.glsl',
    'crtbeam.frag.glsl',
    'lut.frag.glsl',
    'nis.frag.glsl',
    'rcas.frag.glsl',
    'vignette.frag.glsl',
    'smaa_blend.frag.glsl',
    'smaa_blend.vert.glsl',
    'smaa_edge_color.frag.glsl',
    'smaa_edge_luma.frag.glsl',
    'smaa_edge_depth.frag.glsl',
    'smaa_edge.vert.glsl',
    'smaa_neighbor.frag.glsl',
    'smaa_neighbor.vert.glsl',
]

glsl_compiler = find_program('glslangValidator')

# -Os runs the SPIR-V optimizer on the built-in shaders, which needs glslang built with SPIRV-Tools
glsl_args = ['-V', '-x']
if not get_option('optimize_shaders').disabled()
    optimizer_test = run_command(glsl_compiler, '-V', '-Os', '-o', '/dev/null', files('cas.frag.glsl'), check: false)
    if optimizer_test.returncode() == 0
        glsl_args += '-Os'
        message('built-in shaders are optimized with glslangValidator -Os')
    elif get_option('optimize_shaders').enabled()
        error('optimize_shaders is enabled but glslangValidator does not support -Os')
    endif
endif

# a depfile, where glslang can write one, rebuilds a shader when a header it includes changes (e.g. hdr.h)
depfile_test = run_command(glsl_compiler, '-V', '-o', '/dev/null', '--depfile', '/dev/null', files('cas.frag.glsl'), check: false)
if depfile_test.returncode() == 0
    glsl_generator = generator(glsl_compiler,
        output    : [ '@BASENAME@.h' ],
        depfile   : '@BASENAME@.h.d',
        arguments : glsl_args + [ '@INPUT@', '-o', '@OUTPUT@', '--depfile', '@DEPFILE@' ])
else
    glsl_generator = generator(glsl_compiler,
        output    : [ '@BASENAME@.h' ],
        arguments : glsl_args + [ '@INPUT@', '-o', '@OUTPUT@' ])
endif

shader_include = glsl_generator.process(shader_src)
