project(
    'cz-desk',
    'c', 'cpp',
    version : '0.1.0',
    meson_version: '>= 0.60.0',
    default_options: [
        'warning_level=2',
        'cpp_std=c++20',
    ]
)

# Cuarzo's wallpapers, installed to <prefix>/share/cz-desk/Wallpapers: Settings lists them (see
# AKDesktopBackground::WallpaperDirs()). Cuarzo_day and Cuarzo_night (shown in dark mode) are the
# default desktop picture.
install_data(
    'assets/Wallpapers/Cuarzo_day.jpg',
    'assets/Wallpapers/Cuarzo_night.jpg',
    install_dir: get_option('datadir') / 'cz-desk/Wallpapers')

# The file chooser portal backend (org.freedesktop.impl.portal.FileChooser, see FileChooserPortal).
# xdg-desktop-portal only reads .portal files from its own data dir (not from e.g. /usr/local)
install_data('data/cz-desk.portal', install_dir : get_option('portal_data_dir') / 'portals')

# Its desktop entry: the icon and name of its windows (e.g. in Crystals' window switcher). Not
# listed in Launchpad (NoDisplay), its Exec opens a window of the running Desk. And Archive Utility's:
# archives opened with it are expanded by the running Desk
install_data('data/org.cuarzo.Desk.desktop', 'data/org.cuarzo.ArchiveUtility.desktop', install_dir : get_option('datadir') / 'applications')

cz_core_dep         = dependency('cz-core', fallback:['cz-core', 'cz_core_dep'])
cz_skia_dep         = dependency('cz-skia', fallback:['cz-skia', 'cz_skia_dep'], include_type: 'system')
cz_ream_dep         = dependency('cz-ream', fallback:['cz-ream', 'cz_ream_dep'])
cz_kay_dep          = dependency('cz-kay', fallback:['cz-kay', 'cz_kay_dep'])
cz_marco_dep        = dependency('cz-marco', fallback:['cz-marco', 'cz_marco_dep'])
cz_xdgkit_dep       = dependency('cz-xdgkit', fallback:['cz-xdgkit', 'cz_xdgkit_dep'])
cz_asset_broker_dep = dependency('cz-asset-broker', fallback:['cz-asset-broker', 'cz_asset_broker_dep'])
cz_heaven_client_dep = dependency('cz-heaven-client', fallback:['cz-heaven', 'cz_heaven_client_dep'])
libarchive_dep      = dependency('libarchive', version : '>=3.6') # Archives (see Archiver)

executable(
    'cz-desk',
    sources : run_command('find', './src', '-type', 'f', '-name', '*[.cpp,.c]', check : false).stdout().strip().split('\n'),
    include_directories: ['./src'],
    cpp_args : ['-DAPP_VERSION="' + meson.project_version() + '"'],
    dependencies : [
        cz_core_dep,
        cz_skia_dep,
        cz_ream_dep,
        cz_kay_dep,
        cz_marco_dep,
        cz_xdgkit_dep,
        cz_heaven_client_dep,
        cz_asset_broker_dep,
        libarchive_dep
    ],
    install : true)

# The systemd user service (see data/cz-desk.service.in)
service_conf = configuration_data()
service_conf.set('BINDIR', get_option('prefix') / get_option('bindir'))

configure_file(
    input : 'data/cz-desk.service.in',
    output : 'cz-desk.service',
    configuration : service_conf,
    install_dir : get_option('prefix') / 'lib' / 'systemd' / 'user')
