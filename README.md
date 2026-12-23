# Swayimg: image viewer for Wayland and DRM

no

Swayimg is a fully customizable image viewer with [Lua scripting](CONFIG.md) support.

- Support for the most popular image formats:
  - JPEG (via [libjpeg](https://libjpeg.sourceforge.net)),
  - JPEG XL (via [libjxl](https://github.com/libjxl/libjxl));
  - JPEG 2000 (via [OpenJPEG](https://www.openjpeg.org));
  - PNG: Portable Network Graphics (via [libpng](https://www.libpng.org));
  - GIF: Graphics Interchange Format (via [giflib](https://giflib.sourceforge.net));
  - SVG: Scalable Vector Graphics (via [librsvg](https://gitlab.gnome.org/GNOME/librsvg));
  - WebP (via [libwebp](https://chromium.googlesource.com/webm/libwebp));
  - HEIF/HEIC: High Efficiency Image File Format (via [libheif](https://github.com/strukturag/libheif));
  - AV1F: AV1 Image File Format (via [libavif](https://github.com/AOMediaCodec/libavif));
  - TIFF: Tagged Image File Format (via [libtiff](https://libtiff.gitlab.io/libtiff));
  - Sixel: Six pixels bitmap (via [libsixel](https://github.com/saitoha/libsixel));
  - Raw: CRW/CR2, NEF, RAF, etc (via [libraw](https://www.libraw.org));
  - EXR: HDRI images (via [OpenEXR](https://openexr.com));
  - KRA: Krita Document (via [minizip-ng](https://github.com/zlib-ng/minizip-ng) and [libpng](https://www.libpng.org));
  - BMP: Windows Bitmap (built-in);
  - ICO: Microsoft Windows icon (built-in);
  - PNM: Portable Any Map (built-in);
  - PSD: Adobe Photoshop Document (built-in);
  - TGA: Truevision TGA (built-in);
  - XBM: X BitMap (built-in);
  - XPM: X PixMap (built-in);
  - QOI: Quite OK Image Format (built-in);
  - DICOM: Digital Imaging and Communications in Medicine (built-in);
  - Farbfeld (built-in).
- Support for non-image previews:
  - Font: TTF/OTF/WOFF (via [FreeType](https://freetype.org));
  - Video: preview in storyboard (via [FFMpeg](https://ffmpeg.org)).
- Native support for Wayland and DRM output;
- Gallery and viewer modes with slideshow;
- Image animation support;
- EXIF, XMP and IPTC tags support;
- Loading images from files, pipes and external programs;
- Preload images in a separate thread;
- Support for the Sway and Hyprland window managers, including an overlay
  feature that simulates displaying an image in the currently active window
  (e.g. a terminal);
- Fully customizable keyboard bindings, colors, and many other parameters via
  [Lua bindings](CONFIG.md).

![Viewer mode](.github/viewer.png)
![Gallery mode](.github/gallery.png)

## Usage

`swayimg [OPTIONS]... [FILE]...`

Examples:
- View multiple files:
  ```
  swayimg photo.jpg logo.png
  ```
- View using pipes:
  ```
  wget -qO- https://www.kernel.org/theme/images/logos/tux.png | swayimg -
  ```
- Loading stdout from external commands:
  ```
  swayimg "exec://wget -qO- https://www.kernel.org/theme/images/logos/tux.png" \
          "exec://curl -so- https://www.kernel.org/theme/images/logos/tux.png"
  ```

See full [documentation](USAGE.md) for details.

## Configuration

The Swayimg configuration file is a Lua script. The full list of available
functions is described in the [documentation](CONFIG.md) and in the
[Lua source](extra/swayimg.lua) file. Some tips and trick can be found [here](TIPS.md).

[Example](extra/example.lua) of the configuration file is available after
installation in `/usr/share/swayimg/example.lua`.

## Install

[![Packaging status](https://repology.org/badge/tiny-repos/swayimg.svg)](https://repology.org/project/swayimg/versions)

List of supported distributives can be found on the
[Repology page](https://repology.org/project/swayimg/versions).

Arch users can install the program from the [extra](https://archlinux.org/packages/extra/x86_64/swayimg)
repository or from [AUR](https://aur.archlinux.org/packages/swayimg-git) package.

## Build

The project uses Meson build system:
```
meson setup my_build_dir
meson compile -C my_build_dir
meson install -C my_build_dir
```
