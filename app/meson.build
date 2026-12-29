# The settings app: Python with GTK 4 and libadwaita, which it needs only when it runs. By default with the launcher, in the
# 64-bit build (one is enough for both), and not in the Flatpak's layer.
settings_app = get_option('settings_app')
if settings_app == 'enabled' or (settings_app == 'auto' and get_option('opengl') and get_option('with_so') and not get_option('append_libdir_vkpost')
                              and cpp.sizeof('void*') == 8)
    settings_dir = join_paths(get_option('datadir'), 'vkPost', 'settings')
    settings_conf = {'version': meson.project_version(), 'settings_dir': join_paths(get_option('prefix'), settings_dir)}
    configure_file(input: 'app.py', output: 'app.py', configuration: settings_conf, install: true, install_dir: settings_dir)
    install_data('core.py', 'options.json', install_dir: settings_dir)
    configure_file(input: 'vkpost-settings.in', output: 'vkpost-settings', configuration: settings_conf, install: true,
                   install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
    install_data('io.github.KowabungaOfficial.vkPost.desktop', install_dir: join_paths(get_option('datadir'), 'applications'))
    install_data('io.github.KowabungaOfficial.vkPost.metainfo.xml', install_dir: join_paths(get_option('datadir'), 'metainfo'))
    install_data('../misc/vkPostLogo.svg', rename: 'io.github.KowabungaOfficial.vkPost.svg',
                 install_dir: join_paths(get_option('datadir'), 'icons', 'hicolor', 'scalable', 'apps'))
endif
