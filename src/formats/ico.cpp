// SPDX-License-Identifier: MIT
// ICO (Microsoft Windows icon) image format.
// Copyright (C) 2026 Artem Senichev <artemsen@gmail.com>

#include "../formatfactory.hpp"
#include "../imageformat.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

class ImageFormatIco : public ImageFormat {
public:
    ImageFormatIco() noexcept
        : ImageFormat(Priority::Low, "ico")
    {
    }

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        std::vector<const IconEntry*> entries;
        if (!parse_dir(data, entries)) {
            return nullptr;
        }

        // decode all valid image entries into frames
        ImagePtr image = std::make_shared<Image>();
        for (const IconEntry* entry : entries) {
            const ImagePtr icon_img = decode_entry(data, *entry);
            if (!icon_img || icon_img->frames.empty()) {
                continue;
            }
            image->frames.emplace_back();
            image->frames.back().pm = std::move(icon_img->frames[0].pm);
        }
        if (image->frames.empty()) {
            return nullptr;
        }

        image->format = "ICO";
        return image;
    }

    [[nodiscard]] Pixmap preview(const Data& data, const size_t sz,
                                 const bool fill) const override
    {
        std::vector<const IconEntry*> entries;
        if (!parse_dir(data, entries)) {
            return {};
        }

        // decode only the entry with the highest resolution
        const IconEntry* best = nullptr;
        for (const IconEntry* entry : entries) {
            if (!best || cmp_resolution(entry, best) > 0) {
                best = entry;
            }
        }
        const ImagePtr image = best ? decode_entry(data, *best) : nullptr;
        if (!image || image->frames.empty()) {
            return {};
        }
        return make_thumb(image->frames[0].pm, sz, fill);
    }

private:
    // Compression types
    static constexpr uint32_t BI_BITFIELDS = 3;

    // Size of minimal (BITMAPINFOHEADER) DIB
    static constexpr uint32_t BITMAPINFOHEADER_SIZE = 40;

    // PNG file signature
    static constexpr uint8_t PNG_SIGNATURE[8] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
    };

    // Icon directory header: ICONDIR
    struct __attribute__((__packed__)) IconDir {
        uint16_t reserved; ///< Reserved, must be zero
        uint16_t type;     ///< 1 for icons, 2 for cursors
        uint16_t count;    ///< Number of images in the file
    };

    // Icon directory entry: ICONDIRENTRY
    struct __attribute__((__packed__)) IconEntry {
        uint8_t width;         ///< Width in pixels, 0 means 256
        uint8_t height;        ///< Height in pixels, 0 means 256
        uint8_t color_count;   ///< Number of palette colors, 0 = none/256+
        uint8_t reserved;      ///< Reserved, must be zero
        uint16_t planes;       ///< Color planes, usually 1
        uint16_t bit_count;    ///< Bits per pixel
        uint32_t bytes_in_res; ///< Size of image data in bytes
        uint32_t image_offset; ///< Offset of the image data
    };

    // BMP DIB header: BITMAPINFOHEADER (common subset)
    struct __attribute__((__packed__)) BitmapInfo {
        uint32_t dib_size;      ///< Size of the DIB header
        int32_t width;          ///< Width in pixels
        int32_t height;         ///< Height including the AND mask
        uint16_t planes;        ///< Color planes, must be 1
        uint16_t bpp;           ///< Bits per pixel
        uint32_t compression;   ///< Compression type
        uint32_t img_size;      ///< Size of the pixel data
        uint32_t hres;          ///< Horizontal resolution
        uint32_t vres;          ///< Vertical resolution
        uint32_t clr_palette;   ///< Number of palette colors
        uint32_t clr_important; ///< Important colors
    };

    /**
     * Parse the icon directory and collect valid entries in container order.
     * @param data source data buffer
     * @param list output: valid directory entries
     * @return false if the container is not a valid icon file
     */
    static bool parse_dir(const Data& data, std::vector<const IconEntry*>& list)
    {
        if (data.size < sizeof(IconDir)) {
            return false;
        }
        const IconDir* dir = reinterpret_cast<const IconDir*>(data.data);
        if (dir->reserved != 0 || dir->type != 1 || dir->count == 0) {
            return false;
        }

        const size_t dirs_off = sizeof(IconDir);
        const size_t dirs_sz =
            static_cast<size_t>(dir->count) * sizeof(IconEntry);
        if (data.size < dirs_off + dirs_sz) {
            return false;
        }
        const IconEntry* entries =
            reinterpret_cast<const IconEntry*>(data.data + dirs_off);

        list.reserve(dir->count);
        for (size_t i = 0; i < dir->count; ++i) {
            const IconEntry& e = entries[i];
            const size_t off = e.image_offset;
            if (e.width == 0 && e.height == 0) {
                continue; // both zero would be meaningless
            }
            if (e.image_offset >= data.size || e.bytes_in_res == 0 ||
                off > data.size || e.bytes_in_res > data.size - off) {
                continue;
            }
            list.push_back(&e);
        }
        return !list.empty();
    }

    /**
     * Compare two entries by resolution: larger area wins, ties by depth.
     * @param a,b entries to compare
     * @return positive if a is larger, negative if b is larger, zero if equal
     */
    static int cmp_resolution(const IconEntry* a, const IconEntry* b)
    {
        const uint32_t wa = a->width ? a->width : 256;
        const uint32_t ha = a->height ? a->height : 256;
        const uint32_t wb = b->width ? b->width : 256;
        const uint32_t hb = b->height ? b->height : 256;
        const int64_t area_a = static_cast<int64_t>(wa) * ha;
        const int64_t area_b = static_cast<int64_t>(wb) * hb;
        if (area_a != area_b) {
            return area_a > area_b ? 1 : -1;
        }
        return static_cast<int>(a->bit_count) - static_cast<int>(b->bit_count);
    }

    /**
     * Decode single image entry using the standard BMP/PNG decoders.
     * @param data source data buffer
     * @param entry directory entry to decode
     * @return decoded image or nullptr on errors
     */
    static ImagePtr decode_entry(const Data& data, const IconEntry& entry)
    {
        const Data sub {
            .data = data.data + entry.image_offset,
            .size = entry.bytes_in_res,
        };

        // PNG compressed icon (Windows Vista and later) is decoded as-is
        if (sub.size >= sizeof(PNG_SIGNATURE) &&
            std::memcmp(sub.data, PNG_SIGNATURE, sizeof(PNG_SIGNATURE)) == 0) {
            if (const ImageFormat* png = FormatFactory::self().get("png")) {
                return png->decode(sub);
            }
            return nullptr;
        }

        // BMP-based (DIB) icon: reconstruct a BMP file and reuse decoder
        if (ImageFormat* bmp = FormatFactory::self().get("bmp")) {
            return decode_dib(bmp, sub);
        }

        return nullptr;
    }

    /**
     * Decode a BMP DIB entry by wrapping it into a BMP file.
     * The standard BMP decoder doesn't know about the icon specifics
     * (doubled height and the 1-bit AND mask), so they are handled here.
     * @param bmp BMP format decoder
     * @param data source data buffer (bare DIB)
     * @return decoded image or nullptr on errors
     */
    static ImagePtr decode_dib(ImageFormat* bmp, const Data& data)
    {
        if (data.size < sizeof(BitmapInfo)) {
            return nullptr;
        }
        const BitmapInfo* info = reinterpret_cast<const BitmapInfo*>(data.data);
        if (info->dib_size < BITMAPINFOHEADER_SIZE || info->planes != 1) {
            return nullptr;
        }
        if (info->width <= 0 || info->height == 0 ||
            info->height == std::numeric_limits<int32_t>::min()) {
            return nullptr;
        }
        const size_t width = info->width;
        // height includes the AND mask, so the real height is a half
        const int32_t height = info->height / 2;
        if (width == 0 || height == 0 || width > 256 ||
            static_cast<size_t>(std::abs(height)) > 256) {
            return nullptr;
        }

        // offset of the pixel data (XOR + AND mask) inside the DIB
        size_t header_extra = 0; // color masks after the 40-byte header
        size_t palette_bytes = 0;
        if (info->compression == BI_BITFIELDS &&
            info->dib_size == BITMAPINFOHEADER_SIZE) {
            header_extra = 3 * sizeof(uint32_t);
        }
        if (info->bpp <= 8) {
            const size_t palette_count = info->clr_palette
                ? info->clr_palette
                : static_cast<size_t>(1) << info->bpp;
            palette_bytes = palette_count * 4;
        }
        const size_t data_off = info->dib_size + header_extra + palette_bytes;
        if (data_off > data.size) {
            return nullptr;
        }

        // reconstruct a BMP file: file header + DIB (height halved) + pixels
        std::vector<uint8_t> bmp_data;
        bmp_data.assign(14, 0);
        bmp_data[0] = 'B';
        bmp_data[1] = 'M';
        const uint32_t offset = 14 + data_off;
        std::memcpy(bmp_data.data() + 10, &offset, sizeof(offset));
        bmp_data.insert(bmp_data.end(), data.data, data.data + data.size);
        // fix up the height (remove the AND mask doubling)
        std::memcpy(bmp_data.data() + 14 + 8, &height, sizeof(height));

        // decode with the standard BMP decoder
        const Data bmp_blob {
            .data = bmp_data.data(),
            .size = bmp_data.size(),
        };
        ImagePtr image = bmp->decode(bmp_blob);
        if (!image || image->frames.empty()) {
            return nullptr;
        }

        apply_and_mask(image->frames[0].pm, *info, data.data + data_off,
                       data.size - data_off, height < 0);

        return image;
    }

    /**
     * Apply the 1-bit AND mask (1 = transparent) to the decoded pixmap.
     * @param pm decoded pixmap (top-down, bottom-up when bottom_up is set)
     * @param info bitmap info header
     * @param base start of the XOR + AND pixel data
     * @param base_sz size of the pixel data
     * @param top_down row order of the stored data
     */
    static void apply_and_mask(Pixmap& pm, const BitmapInfo& info,
                               const uint8_t* base, const size_t base_sz,
                               const bool top_down)
    {
        const size_t width = info.width;
        const size_t height = pm.height();
        const size_t xor_stride = 4 * ((width * info.bpp + 31) / 32);
        const size_t and_stride = 4 * ((width + 31) / 32);
        if (base_sz < height * (xor_stride + and_stride)) {
            return; // AND mask is missing or truncated
        }
        // for <32-bit decoders the pixmap has no alpha channel, add it
        if (pm.format() == Pixmap::RGB) {
            Pixmap argb;
            argb.create(Pixmap::ARGB, pm.width(), pm.height());
            for (size_t y = 0; y < pm.height(); ++y) {
                for (size_t x = 0; x < pm.width(); ++x) {
                    argb.at(x, y) = pm.at(x, y);
                }
            }
            pm = std::move(argb);
        }

        const uint8_t* and_base = base + height * xor_stride;
        for (size_t y = 0; y < height; ++y) {
            const size_t row = top_down ? y : height - y - 1;
            const uint8_t* and_row = and_base + row * and_stride;
            for (size_t x = 0; x < width; ++x) {
                if ((and_row[x / 8] >> (7 - x % 8)) & 1) {
                    pm.at(x, y).a = argb_t::min;
                }
            }
        }
    }
};

// register format in factory
ImageFormatIco format_ico;

} // anonymous namespace
