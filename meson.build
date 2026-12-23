# Rules for building with Meson

project(
    'swayimg',
    'c',
    'cpp',
    default_options: [
        'cpp_std=c++20',
        'warning_level=3',
        'buildtype=release',
        'b_ndebug=if-release',
    ],
    license: 'MIT',
    version: '0.0.0',
    meson_version: '>=1.1',
)

# version info
version = get_option('version')
if version == '0.0.0'
    git = find_program('git', native: true, required: false)
    if git.found()
        git_ver = run_command(
            [git, 'describe', '--tags', '--long', '--always', '--dirty'],
            check: false,
        )
        if git_ver.returncode() == 0
            version = git_ver.stdout().strip()
            # drop the "v" of the tag, but not the first character of a bare hash
            # (git describe has no tag to use in a clone without tags)
            if version.startswith('v')
                version = version.substring(1)
            endif
        endif
    endif
endif

# compilers
cc = meson.get_compiler('c')
cpp = meson.get_compiler('cpp')

# mandatory dependencies
xkb = dependency('xkbcommon')
fontconfig = dependency('fontconfig')
freetype = dependency('freetype2', version: '>=2.13.1')
threads = dependency('threads')
lua = dependency(get_option('liblua'))

# wayland support
wl_protocols = []
wlcln = dependency('wayland-client', required: get_option('wayland'))
if wlcln.found()
    wlproto = dependency('wayland-protocols', version: '>=1.35')
    wlproto_dir = wlproto.get_variable(pkgconfig: 'pkgdatadir')
    wlscan = dependency('wayland-scanner', required: false, native: true)
    if wlscan.found()
        wl_scanner = find_program(
            wlscan.get_variable(pkgconfig: 'wayland_scanner'),
            native: true,
        )
    else
        wl_scanner = find_program('wayland-scanner', native: true)
    endif

    protocols = [
        wlproto_dir / 'stable/xdg-shell/xdg-shell.xml',
        wlproto_dir / 'stable/tablet/tablet-v2.xml',
        wlproto_dir / 'stable/viewporter/viewporter.xml',
        wlproto_dir / 'staging/content-type/content-type-v1.xml',
        wlproto_dir / 'staging/cursor-shape/cursor-shape-v1.xml',
        wlproto_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
        wlproto_dir / 'staging/fractional-scale/fractional-scale-v1.xml',
        wlproto_dir / 'unstable/pointer-gestures/pointer-gestures-unstable-v1.xml',
        wlproto_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
    ]

    foreach xml : protocols
        wl_protocols += custom_target(
            xml.underscorify() + '_c',
            input: xml,
            output: '@BASENAME@-protocol.c',
            command: [wl_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
        )
        wl_protocols += custom_target(
            xml.underscorify() + '_client_h',
            input: xml,
            output: '@BASENAME@-client-protocol.h',
            command: [wl_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
        )
    endforeach
endif

# DRM support
drm = dependency('libdrm', required: get_option('drm'))

assert(wlcln.found() or drm.found(), 'UI libs not available')

# optional dependencies: file formats support
exr = dependency('OpenEXR', version: '>=3.4', required: get_option('exr'))
heif = dependency('libheif', required: get_option('heif'))
avif = dependency('libavif', version: '>=1.0', required: get_option('avif'))
jpeg = dependency('libjpeg', required: get_option('jpeg'))
jp2 = dependency('libopenjp2', required: get_option('jp2'))
jxl = dependency('libjxl', required: get_option('jxl'))
jxl_threads = dependency('libjxl_threads', required: get_option('jxl'))
if get_option('krita').enabled() or get_option('png').enabled()
    png = dependency('libpng', required: true)
else
    png = dependency('libpng', required: get_option('png'))
endif
rsvg = dependency('librsvg-2.0', version: '>=2.46', required: get_option('svg'))
tiff = dependency('libtiff-4', required: get_option('tiff'))
sixel = dependency('libsixel', required: get_option('sixel'))
raw = dependency('libraw', required: get_option('raw'))
# PSD format
zlib = dependency('zlib', required: get_option('psd'))
if zlib.found()
    psd = declare_dependency(
        dependencies: [zlib],
    )
else
    psd = dependency('', required: false)
endif
# Krita format
zip = dependency('minizip-ng', required: get_option('krita'))
if zip.found() and png.found()
    krita = declare_dependency(
        dependencies: [zip, png],
    )
else
    krita = dependency('', required: false)
endif
# WebP format
webp_base = dependency('libwebp', required: get_option('webp'))
webp_demux = dependency('libwebpdemux', required: get_option('webp'))
if webp_base.found() and webp_demux.found()
    webp = declare_dependency(
        dependencies: [webp_base, webp_demux],
    )
else
    webp = dependency('', required: false)
endif
# Video storyboard
avformat = dependency(
    'libavformat',
    version: '>=60.16.100',
    required: get_option('video'),
)
avcodec = dependency(
    'libavcodec',
    version: '>=60.31.102',
    required: get_option('video'),
)
avutil = dependency(
    'libavutil',
    version: '>=58.29.100',
    required: get_option('video'),
)
swscale = dependency(
    'libswscale',
    version: '>=7.5.100',
    required: get_option('video'),
)
if avformat.found() and avcodec.found() and avutil.found() and swscale.found()
    video = declare_dependency(
        dependencies: [avformat, avcodec, avutil, swscale],
    )
else
    video = dependency('', required: false)
endif

# hack to build "pkgconfigless" gif in FreeBSD
gif_opt = get_option('gif')
if gif_opt.disabled()
    gif = cc.find_library('gif', required: gif_opt)
else
    gif = cc.find_library('gif', required: false)
    if not gif.found() and gif_opt.allowed()
        gif = cc.find_library(
            'gif',
            dirs: xkb.get_variable(pkgconfig: 'libdir'),
            required: gif_opt,
        )
    endif
endif

# optional dependencies: other features
exiv = dependency('exiv2', required: get_option('exif'))
bash = dependency('bash-completion', required: get_option('bash'))

# non-Linux (BSD specific)
epoll = dependency('epoll-shim', required: false)
inotify = dependency('libinotify', required: false)

# configuration file
conf = configuration_data()
conf.set(
    'HAVE_COMPOSITOR',
    wlcln.found() and get_option('compositor').allowed(),
)
conf.set('HAVE_WAYLAND', wlcln.found())
conf.set('HAVE_DRM', drm.found())
conf.set('HAVE_INOTIFY', cc.has_header('sys/inotify.h', dependencies: inotify))
conf.set('HAVE_LIBEXIV2', exiv.found())
conf.set('HAVE_LIBEXR', exr.found())
conf.set('HAVE_LIBGIF', gif.found())
conf.set('HAVE_LIBHEIF', heif.found())
conf.set('HAVE_LIBAVIF', avif.found())
conf.set('HAVE_LIBJPEG', jpeg.found())
conf.set('HAVE_LIBJP2', jp2.found())
conf.set('HAVE_LIBJXL', jxl.found() and jxl_threads.found())
conf.set('HAVE_LIBPNG', png.found())
conf.set('HAVE_LIBRSVG', rsvg.found())
conf.set('HAVE_LIBTIFF', tiff.found())
conf.set('HAVE_LIBSIXEL', sixel.found())
conf.set('HAVE_LIBRAW', raw.found())
conf.set('HAVE_LIBWEBP', webp.found())
conf.set('HAVE_KRITA', krita.found())
conf.set('HAVE_VIDEO', video.found())
conf.set('HAVE_PSD', psd.found())
conf.set_quoted('APP_VERSION', version)
configure_file(output: 'buildconf.hpp', configuration: conf)

# doc generator
python3 = find_program('python3', native: true, required: false)
if python3.found()
    extra_dir = meson.global_source_root() / 'extra'
    # man 1
    input = meson.global_source_root() / 'USAGE.md'
    output = 'swayimg.1'
    custom_target(
        output,
        build_by_default: true,
        depend_files: input,
        output: output,
        command: [python3, extra_dir / 'md2man.py', input],
        capture: true,
    )
    # lua doc
    input = extra_dir / 'swayimg.lua'
    output = 'CONFIG.md'
    custom_target(
        output,
        build_by_default: true,
        depend_files: input,
        output: output,
        command: [python3, extra_dir / 'lua2md.py', input],
        capture: true,
    )
endif

# desktop file + icon
if get_option('desktop')
    install_data(
        'extra/swayimg.desktop',
        install_dir: get_option('datadir') / 'applications',
    )
    install_data(
        'extra/icon_64.png',
        rename: 'swayimg.png',
        install_dir: get_option('datadir') / 'icons/hicolor/64x64/apps',
    )
    install_data(
        'extra/icon_128.png',
        rename: 'swayimg.png',
        install_dir: get_option('datadir') / 'icons/hicolor/128x128/apps',
    )
    install_data(
        'extra/icon_256.png',
        rename: 'swayimg.png',
        install_dir: get_option('datadir') / 'icons/hicolor/256x256/apps',
    )
endif

# zsh completion
zsh = get_option('zsh')
if zsh.auto()
    shell = find_program('zsh', required: false)
    zsh = zsh.disable_auto_if(not shell.found())
endif
if zsh.allowed()
    datadir = get_option('datadir')
    zsh_install_dir = datadir / 'zsh' / 'site-functions'
    install_data(
        'extra/zsh.completion',
        install_dir: zsh_install_dir,
        rename: '_swayimg',
    )
endif

# bash completion installation
if bash.found()
    datadir = get_option('datadir')
    bash_install_dir = bash.get_variable(
        pkgconfig: 'completionsdir',
        pkgconfig_define: ['datadir', datadir],
    )
    install_data(
        'extra/bash.completion',
        install_dir: bash_install_dir,
        rename: 'swayimg',
    )
endif

# man installation
if get_option('man')
    install_man('extra/swayimg.1')
endif

# license file installation
if get_option('license')
    install_data(
        'LICENSE',
        install_dir: get_option('datadir') / 'licenses' / 'swayimg',
    )
endif

# markdown documentations
if get_option('doc')
    install_data(
        'README.md',
        install_dir: get_option('datadir') / 'doc' / 'swayimg',
    )
    install_data(
        'CONFIG.md',
        install_dir: get_option('datadir') / 'doc' / 'swayimg',
    )
    install_data(
        'USAGE.md',
        install_dir: get_option('datadir') / 'doc' / 'swayimg',
    )
endif

# lua meta file with example config
if get_option('luameta')
    install_data(
        'extra/example.lua',
        install_dir: get_option('datadir') / 'swayimg',
    )
    install_data(
        'extra/swayimg.lua',
        install_dir: get_option('datadir') / 'swayimg',
    )
endif

# source files
sources = [
    'src/application.cpp',
    'src/appmode.cpp',
    'src/defaults.cpp',
    'src/fdevent.cpp',
    'src/font.cpp',
    'src/formatfactory.cpp',
    'src/fsmonitor.cpp',
    'src/gallery.cpp',
    'src/geometry.cpp',
    'src/image.cpp',
    'src/imageformat.cpp',
    'src/imagelist.cpp',
    'src/input.cpp',
    'src/layout.cpp',
    'src/luabinding.cpp',
    'src/luaengine.cpp',
    'src/pixmap.cpp',
    'src/render.cpp',
    'src/resources.cpp',
    'src/slideshow.cpp',
    'src/text.cpp',
    'src/threadpool.cpp',
    'src/urilist.cpp',
    'src/viewer.cpp',
    'src/xkb.cpp',
    'src/formats/bmp.cpp',
    'src/formats/dicom.cpp',
    'src/formats/farbfeld.cpp',
    'src/formats/ico.cpp',
    'src/formats/pnm.cpp',
    'src/formats/qoi.cpp',
    'src/formats/tga.cpp',
    'src/formats/ttf.cpp',
    'src/formats/xbm.cpp',
    'src/formats/xpm.cpp',
    wl_protocols,
]

if wlcln.found()
    sources += 'src/ui_wayland.cpp'
endif
if drm.found()
    sources += 'src/ui_drm.cpp'
endif
if wlcln.found() and get_option('compositor').allowed()
    sources += 'src/compositor.cpp'
endif
if exr.found()
    sources += 'src/formats/exr.cpp'
endif
if gif.found()
    sources += 'src/formats/gif.cpp'
endif
if heif.found()
    sources += 'src/formats/heif.cpp'
endif
if avif.found()
    sources += 'src/formats/avif.cpp'
endif
if jpeg.found()
    sources += 'src/formats/jpeg.cpp'
endif
if jp2.found()
    sources += 'src/formats/jp2.cpp'
endif
if jxl.found()
    sources += 'src/formats/jxl.cpp'
endif
if krita.found()
    sources += 'src/formats/krita.cpp'
endif
if png.found()
    sources += 'src/formats/png.cpp'
endif
if psd.found()
    sources += 'src/formats/psd.cpp'
endif
if rsvg.found()
    sources += 'src/formats/svg.cpp'
endif
if tiff.found()
    sources += 'src/formats/tiff.cpp'
endif
if sixel.found()
    sources += 'src/formats/sixel.cpp'
endif
if raw.found()
    sources += 'src/formats/raw.cpp'
endif
if webp.found()
    sources += 'src/formats/webp.cpp'
endif
if video.found()
    sources += 'src/formats/video.cpp'
endif

dependencies = [
    # runtime
    drm,
    epoll,
    fontconfig,
    freetype,
    inotify,
    lua,
    threads,
    wlcln,
    xkb,
    exiv,
    # image support
    avif,
    exr,
    gif,
    heif,
    jpeg,
    jp2,
    jxl,
    jxl_threads,
    krita,
    png,
    psd,
    raw,
    rsvg,
    sixel,
    tiff,
    webp,
    video,
]

executable(
    'swayimg',
    sources + 'src/main.cpp',
    dependencies: dependencies,
    include_directories: 'src/external',
    install: true,
)

# unit tests
if get_option('tests').enabled()
    gtest = dependency('gtest', main: true, disabler: true, required: true)
    test_args = cpp.get_supported_arguments('-Wno-character-conversion')
    test_exe = executable(
        'swayimg_test',
        sources + [
            'test/color_test.cpp',
            'test/fdevent_test.cpp',
            'test/geometry_test.cpp',
            'test/image_test.cpp',
            'test/imageformat_test.cpp',
            'test/imagelist_test.cpp',
            'test/input_test.cpp',
            'test/layout_test.cpp',
            'test/lockable_test.cpp',
            'test/luaengine_test.cpp',
            'test/pixmap_test.cpp',
            'test/threadpool_test.cpp',
            'test/urilist_test.cpp',
        ],
        include_directories: ['src', 'src/external'],
        dependencies: dependencies + gtest,
        cpp_args: test_args + [
            '-DTEST_DATA_DIR="' + meson.current_source_dir() + '/test/data"',
        ],
    )
    test('Unit tests', test_exe)
endif
