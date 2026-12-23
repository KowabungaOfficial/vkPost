data_dir = get_option('datadir')
vulkan_layer_dir = join_paths(data_dir, 'vulkan', 'implicit_layer.d')

if get_option('append_libdir_vkpost')
    # The library is in its own folder (e.g. <libdir>/vkpost), where the dynamic linker doesn't look, so the manifest
    # needs its full path. 32 and 64-bit manifests then sit side by side, like the ones install.sh writes: each
    # has its own file and layer name, and the Vulkan loader skips the one whose library has the wrong architecture.
    # Used by the Flatpak extension.
    # from the compiler: host_machine.cpu_family() stays x86_64 for 32-bit builds with -m32
    if cpp.get_define('__x86_64__') != ''
        arch = 'x86_64'
    elif cpp.get_define('__i386__') != ''
        arch = 'x86'
    else
        arch = host_machine.cpu_family()
    endif
    layer_name = 'VK_LAYER_VKPOST_post_processing_' + arch
    library_path = join_paths(get_option('prefix'), ld_lib_dir_vkpost, 'libvkpost.so')
    json_name = 'vkPost.' + arch + '.json'
else
    # The library is in libdir and found by name, also the right one of a 32 and a 64-bit build.
    layer_name = 'VK_LAYER_VKPOST_post_processing'
    library_path = 'libvkpost.so'
    json_name = 'vkPost.json'
endif

configure_file(
    input: 'vkPost.json.in',
    output: json_name,
    configuration: {'layer_name': layer_name, 'library_path': library_path, 'api_version': vulkan_api_version},
    install: true,
    install_dir: vulkan_layer_dir
)
