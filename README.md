# Swayimg: image viewer for Wayland and DRM

Swayimg is a fully customizable image viewer with [Lua scripting](CONFIG.md) support.

- Support for the most popular image formats:
  - **JPEG**, **JPEG XL**, **JPEG 2000** (Joint Photographic Experts Group);
  - **PNG** (Portable Network Graphics);
  - **GIF** (Graphics Interchange Format);
  - **SVG** (Scalable Vector Graphics);
  - **WebP** (Image format developed by Google);
  - **HEIF**, **HEIC** (High Efficiency Image File Format);
  - **AV1F** (AV1 Image File Format);
  - **CRW**, **CR2**, **NEF**, **RAF**, etc (Raw camera image);
  - **TIFF** (Tagged Image File Format);
  - **TGA** (Truevision Advanced Raster Graphics Adapter);
  - **EXR** (High Dynamic Range image format);
  - **PSD** (Adobe Photoshop Document);
  - **BMP** (Microsoft Windows Bitmap);
  - **ICO** (Microsoft Windows Icon);
  - **KRA** (Krita Document);
  - **XBM**, **XPM** (X BitMap and PixMap);
  - **DICOM** (Digital Imaging and Communications in Medicine);
  - **PNM** (Portable Any Map);
  - **QOI** (Quite OK Image Format);
  - **Sixel** (Six Pixels Bitmap);
  - **Farbfeld** (Minimalist lossless image format);
- Support for non-image previews:
  - **TTF**, **OTF**, **WOFF** (Font format);
  - **MKV**, **MP4**, **AVI**, etc (Video preview in storyboard).
- Native support for Wayland and DRM output;
- **Gallery** and **viewer** modes with **slideshow**;
- Image **animation** support;
- **EXIF**, **XMP** and **IPTC** tags support;
- Loading images from files, pipes and external programs;
- Preload images in a separate thread;
- Integration with the **Sway**, **Hyprland** and **Umbriel** window managers:
  creation of an overlay window that allows an image to be displayed on top of
  the currently active window (for example, a terminal);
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
[Lua source](extra/swayimg.lua) file. Some tips and tricks can be found [here](TIPS.md).

[Example](extra/example.lua) of the configuration file is available after
installation in `/usr/share/swayimg/example.lua`.

## Install

[![Packaging status](https://repology.org/badge/tiny-repos/swayimg.svg)](https://repology.org/project/swayimg/versions)

List of supported distributions can be found on the
[Repology page](https://repology.org/project/swayimg/versions).

- Debian/Ubuntu: `sudo apt install swayimg`
- Fedora: `sudo dnf install swayimg`
- Arch: `sudo pacman -Syu swayimg`
- FreeBSD: `sudo pkg install swayimg`

## Build

The project uses Meson build system:
```
meson setup my_build_dir
meson compile -C my_build_dir
meson install -C my_build_dir
```
