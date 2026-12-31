project('vkPost', ['c', 'cpp'],
    default_options: ['c_std=c11', 'cpp_std=c++20', 'b_ndebug=if-release'],
    version: '1.5.0',
    license: 'Zlib'
)

cpp = meson.get_compiler('cpp')

# The Vulkan version vkPost is tested with, in the layer manifest and reported by the layer. Loaders up to 1.3.227 only
# load an implicit layer for applications that ask for this version or older, so it should be the newest one.
vulkan_api_version = '1.4.372'

# Define include directories for vkPost (only 'src' for now, adjust as needed)
vkPost_include_path = include_directories('src')

lib_dir = get_option('libdir')
ld_lib_dir_vkpost = lib_dir  # where the library is installed, relative to the prefix, e.g. lib

if get_option('append_libdir_vkpost')
    lib_dir = join_paths(lib_dir, 'vkpost')
    ld_lib_dir_vkpost = lib_dir  # e.g. lib/vkpost
endif

# Process subdirectories based on options
if get_option('with_so')
    subdir('src')
else
    if get_option('with_json')
        warning('with_json is enabled but with_so is disabled; JSON will be installed without a library.')
    endif
endif

if get_option('tests') and get_option('with_so')
    subdir('tests')
endif

if get_option('with_json')
    subdir('config')
endif

subdir('app')
