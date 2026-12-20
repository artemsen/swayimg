// SPDX-License-Identifier: MIT
// Adobe Photoshop Document (PSD/PSB) image format.
// Copyright (C) 2026 Artem Senichev <artemsen@gmail.com>

#include "../imageformat.hpp"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <vector>

namespace {

/** Read 16-bit big-endian value. */
uint16_t be16(const uint8_t* p)
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

/** Read 32-bit big-endian value. */
uint32_t be32(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
        (static_cast<uint32_t>(p[1]) << 16) |
        (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

/** Read 64-bit big-endian value. */
uint64_t be64(const uint8_t* p)
{
    return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4);
}

/** PSD color modes (file header field). */
enum class ColorMode : uint8_t {
    Bitmap = 0,
    Grayscale = 1,
    Indexed = 2,
    Rgb = 3,
    Cmyk = 4,
    Multichannel = 7,
    Duotone = 8,
    Lab = 9,
};

/** Image data compression. */
enum class Compression : uint8_t { Raw = 0, Rle = 1, Zip = 2, ZipPredict = 3 };

class ImageFormatPsd : public ImageFormat {
public:
    ImageFormatPsd() noexcept
        : ImageFormat(Priority::Low, "psd")
    {
    }

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        // check signature
        if (!check_signature(data, { '8', 'B', 'P', 'S' })) {
            return nullptr;
        }

        // parse file header and skip to the image data block
        Header hdr;
        if (!parse_header(data, hdr)) {
            return nullptr;
        }

        // allocate image
        ImagePtr image = std::make_shared<Image>();
        image->frames.resize(1);
        Pixmap& pm = image->frames[0].pm;
        pm.create(Pixmap::ARGB, hdr.width, hdr.height);

        // decode channel planes
        const size_t row_bytes = hdr.width * hdr.bps;
        const size_t channel_size = hdr.height * row_bytes;
        std::vector<uint8_t> chan;
        if (!decode_channels(data, hdr.pixels, hdr.compression, hdr.channels,
                             hdr.height, hdr.width, row_bytes, hdr.bps,
                             channel_size, hdr.line_lengths, chan)) {
            return nullptr;
        }

        // merge channels into ARGB pixmap
        fill_pixmap(pm, chan, hdr.color_mode, hdr.palette, hdr.width,
                    hdr.height, hdr.bps, hdr.channels);

        image->format = std::format("{}", hdr.is_psb ? "PSB" : "PSD");
        return image;
    }

private:
    /** Parsed file header and image data block info. */
    struct Header {
        size_t channels = 0;                   ///< Number of color channels
        size_t width = 0;                      ///< Image width
        size_t height = 0;                     ///< Image height
        size_t bps = 0;                        ///< Bytes per sample
        bool is_psb = false;                   ///< PSB (version 2) file
        ColorMode color_mode = ColorMode::Rgb; ///< Color mode
        Compression compression = Compression::Raw; ///< Compression method
        const uint8_t* palette = nullptr;   ///< Indexed palette (or null)
        const uint8_t* pixels = nullptr;    ///< Start of compressed pixel data
        std::vector<uint32_t> line_lengths; ///< RLE scan-line lengths
    };

    /**
     * Parse the file header and the blocks up to the image data.
     * @param data source image data
     * @param hdr parsed values
     * @return true on success
     */
    static bool parse_header(const Data& data, Header& hdr)
    {
        const uint8_t* pos = data.data + HEADER_OFFSET; // skip signature

        // the fixed-size header (through the color mode field) must be present
        constexpr size_t FIXED_HEADER = HEADER_OFFSET + 22;
        if (read_bounded(data, data.data, FIXED_HEADER) == nullptr) {
            return false;
        }

        const uint16_t version = be16(pos);
        pos += 8; // version + reserved
        hdr.channels = be16(pos);
        pos += 2;
        hdr.height = be32(pos);
        pos += 4;
        hdr.width = be32(pos);
        pos += 4;
        const uint16_t depth = be16(pos);
        pos += 2;
        hdr.color_mode = static_cast<ColorMode>(be16(pos));
        pos += 2;

        if ((version != 1 && version != 2) || hdr.width == 0 ||
            hdr.height == 0 || hdr.width > MAX_SIZE || hdr.height > MAX_SIZE ||
            hdr.channels == 0 || hdr.channels > MAX_CHANNELS ||
            (depth != 8 && depth != 16 && depth != 32)) {
            return false;
        }
        hdr.is_psb = (version == 2);
        hdr.bps = depth / 8;

        // color mode data block (palette for indexed mode)
        uint64_t color_size = 0;
        const uint8_t* color_block = nullptr;
        if (!skip_block(data, pos, 4, &color_size, &color_block)) {
            return false;
        }
        if (hdr.color_mode == ColorMode::Indexed && color_size >= 768) {
            hdr.palette = color_block;
        }

        // image resources block
        if (!skip_block(data, pos, 4, nullptr, nullptr)) {
            return false;
        }

        // layer and mask information block
        if (!skip_block(data, pos, hdr.is_psb ? 8 : 4, nullptr, nullptr)) {
            return false;
        }

        // image data block: compression method
        if (read_bounded(data, pos, 2) == nullptr) {
            return false;
        }
        hdr.compression = static_cast<Compression>(be16(pos));
        pos += 2;
        if (!is_valid_compression(hdr.compression)) {
            return false;
        }

        // read per scan-line lengths for RLE compression
        if (hdr.compression == Compression::Rle &&
            !read_rle_lengths(data, pos, hdr)) {
            return false;
        }

        hdr.pixels = pos;
        return true;
    }

    /**
     * Validate a compression method.
     * @param compression method to check
     * @return true if a supported compression method
     */
    static bool is_valid_compression(const Compression compression)
    {
        return compression == Compression::Raw ||
            compression == Compression::Rle ||
            compression == Compression::Zip ||
            compression == Compression::ZipPredict;
    }

    /**
     * Read a big-endian length-prefixed block and advance past it.
     * Optionally returns the block start address and length.
     * @param data source image data
     * @param pos current position (advanced)
     * @param size_field_size bytes in the length field (4 or 8)
     * @param size_out optional block length
     * @param block_out optional block start address
     * @return true on success
     */
    static bool skip_block(const Data& data, const uint8_t*& pos,
                           const size_t size_field_size, uint64_t* size_out,
                           const uint8_t** block_out)
    {
        const size_t off = static_cast<size_t>(pos - data.data);
        if (size_field_size > data.size - off) {
            return false;
        }
        const uint64_t size =
            size_field_size == 8 ? be64(pos) : static_cast<uint64_t>(be32(pos));
        if (size > data.size - off - size_field_size) {
            return false;
        }
        if (size_out != nullptr) {
            *size_out = size;
        }
        if (block_out != nullptr) {
            *block_out = pos + size_field_size;
        }
        pos += size_field_size + static_cast<size_t>(size);
        return true;
    }

    /**
     * Ensure a region of given length is within bounds.
     * @param data source image data
     * @param pos current position
     * @param length required bytes
     * @return pos if in-bounds, otherwise nullptr
     */
    static const uint8_t* read_bounded(const Data& data, const uint8_t* pos,
                                       const size_t length)
    {
        const size_t off = static_cast<size_t>(pos - data.data);
        return length <= data.size - off ? pos : nullptr;
    }

    /**
     * Read the RLE per scan-line byte counts.
     * @param data source image data
     * @param pos current position (advanced)
     * @param hdr header being filled
     * @return true on success
     */
    static bool read_rle_lengths(const Data& data, const uint8_t*& pos,
                                 Header& hdr)
    {
        const size_t total_lines = hdr.channels * hdr.height;
        const size_t len_size = hdr.is_psb ? 4 : 2;
        if (read_bounded(data, pos, total_lines * len_size) == nullptr) {
            return false;
        }
        hdr.line_lengths.reserve(total_lines);
        for (size_t i = 0; i < total_lines; ++i) {
            hdr.line_lengths.push_back(hdr.is_psb ? be32(pos) : be16(pos));
            pos += len_size;
        }
        return true;
    }

    /** Max image dimension. */
    static constexpr const size_t MAX_SIZE = 30000;
    /** Max number of color channels. */
    static constexpr const size_t MAX_CHANNELS = 56;
    /** Offset of the "version" field in file header. */
    static constexpr const size_t HEADER_OFFSET = 4;

    /**
     * Read single pixel sample from a channel plane and convert to 8-bit.
     * @param plane channel plane data
     * @param offset sample offset within the plane
     * @param bps bytes per sample (1, 2 or 4)
     * @return normalized 8-bit sample value
     */
    static uint8_t sample(const uint8_t* plane, const size_t offset,
                          const size_t bps)
    {
        if (bps == 4) {
            // 32-bit float samples
            const uint32_t bits = be32(plane + offset);
            float val;
            std::memcpy(&val, &bits, sizeof(val));
            val = std::clamp(val, 0.0F, 1.0F);
            return static_cast<uint8_t>(std::lround(val * 255.0F));
        }
        if (bps == 2) {
            // 16-bit samples: take the most significant byte
            return plane[offset];
        }
        return plane[offset]; // 8-bit
    }

    /**
     * Convert a LAB pixel to RGB (approximate).
     * @param l,lab_a,lab_b LAB components
     * @param r,g,b output RGB components
     */
    static void lab_to_rgb(const uint8_t l, const uint8_t lab_a,
                           const uint8_t lab_b, uint8_t& r, uint8_t& g,
                           uint8_t& b)
    {
        const double lf = l / 255.0 * 100.0;
        const double af = lab_a - 128.0;
        const double bf = lab_b - 128.0;
        const double fy = (lf + 16.0) / 116.0;
        const double fx = fy + af / 500.0;
        const double fz = fy - bf / 200.0;
        const double x = 0.9505 * lab_inv(fx);
        const double y = 1.0000 * lab_inv(fy);
        const double z = 1.0890 * lab_inv(fz);
        r = static_cast<uint8_t>(
            std::clamp(x * 3.2406 - y * 1.5372 - z * 0.4986, 0.0, 1.0) * 255.0);
        g = static_cast<uint8_t>(
            std::clamp(-x * 0.9689 + y * 1.8758 + z * 0.0415, 0.0, 1.0) *
            255.0);
        b = static_cast<uint8_t>(
            std::clamp(x * 0.0557 - y * 0.2040 + z * 1.0570, 0.0, 1.0) * 255.0);
    }

    /** LAB inverse transfer function. */
    static double lab_inv(const double f)
    {
        const double t = f * f * f;
        return t > 0.008856 ? t : (f - 16.0 / 116.0) / 7.787;
    }

    /**
     * Decompress the image data block into planar channel buffers.
     * @param data source image data
     * @param pos start of compressed data
     * @param compression compression method
     * @param is_psb true for PSB files
     * @param channels number of color channels
     * @param height image height
     * @param width image width
     * @param row_bytes bytes per row
     * @param channel_size bytes per channel plane
     * @param line_lengths RLE scan-line lengths
     * @param[out] out planar channel data
     * @return true on success
     */
    static bool decode_channels(const Data& data, const uint8_t* pos,
                                const Compression compression,
                                const size_t channels, const size_t height,
                                const size_t width, const size_t row_bytes,
                                const size_t bps, const size_t channel_size,
                                const std::vector<uint32_t>& line_lengths,
                                std::vector<uint8_t>& out)
    {
        const size_t total_size = channel_size * channels;
        const size_t available =
            data.size - static_cast<size_t>(pos - data.data);
        if (total_size == 0) {
            return false;
        }
        out.assign(total_size, 0);

        switch (compression) {
            case Compression::Raw:
                if (total_size > available) {
                    return false;
                }
                std::memcpy(out.data(), pos, total_size);
                return true;
            case Compression::Rle:
                return decode_rle(pos, available, channels, height, width,
                                  row_bytes, channel_size, line_lengths, out);
            case Compression::Zip:
            case Compression::ZipPredict: {
                if (!decode_zip(pos, available, channels, channel_size, out)) {
                    return false;
                }
                if (compression == Compression::ZipPredict) {
                    undo_delta_prediction(out, channels, height, width, bps);
                }
                return true;
            }
        }
        return false;
    }

    /**
     * Undo the horizontal delta prediction used by ZIP+Predict compression.
     * Each sample stores the difference from the previous sample in the row.
     * @param chan planar channel data
     * @param channels number of channels
     * @param height, width image dimensions
     * @param bps bytes per sample
     */
    static void undo_delta_prediction(std::vector<uint8_t>& chan,
                                      const size_t channels,
                                      const size_t height, const size_t width,
                                      const size_t bps)
    {
        const size_t channel_size = height * width * bps;
        const size_t row_bytes = width * bps;
        for (size_t ch = 0; ch < channels; ++ch) {
            uint8_t* plane = chan.data() + ch * channel_size;
            for (size_t row = 0; row < height; ++row) {
                uint8_t* line = plane + row * row_bytes;
                for (size_t i = bps; i < row_bytes; ++i) {
                    line[i] += line[i - bps];
                }
            }
        }
    }

    /**
     * Decompress RLE (PackBits) encoded channel planes.
     */
    static bool decode_rle(const uint8_t* pos, const size_t available,
                           const size_t channels, const size_t height,
                           const size_t width, const size_t row_bytes,
                           const size_t channel_size,
                           const std::vector<uint32_t>& line_lengths,
                           std::vector<uint8_t>& out)
    {
        (void)width;
        size_t src = 0;
        for (size_t ch = 0; ch < channels; ++ch) {
            for (size_t row = 0; row < height; ++row) {
                const uint32_t line_len = line_lengths[ch * height + row];
                if (line_len > available - src) {
                    return false;
                }
                unpack_bits(out.data() + ch * channel_size + row * row_bytes,
                            row_bytes, pos + src, line_len);
                src += line_len;
            }
        }
        return true;
    }

    /**
     * Decompress a single PackBits scan line.
     */
    static void unpack_bits(uint8_t* dst, const size_t dst_size,
                            const uint8_t* src, const size_t src_size)
    {
        size_t si = 0;
        size_t di = 0;
        while (si < src_size && di < dst_size) {
            const int8_t count = static_cast<int8_t>(src[si++]);
            if (count >= 0) {
                // copy next count+1 literal bytes
                const size_t n = std::min<size_t>(
                    static_cast<size_t>(count) + 1, src_size - si);
                if (n > dst_size - di) {
                    return;
                }
                std::memcpy(dst + di, src + si, n);
                si += n;
                di += n;
            } else if (count != -128) {
                // repeat next byte (1 - count) times
                const size_t n = std::min<size_t>(
                    static_cast<size_t>(1 - count), dst_size - di);
                if (si >= src_size) {
                    return;
                }
                std::memset(dst + di, src[si++], n);
                di += n;
            }
        }
    }

    /**
     * Decompress ZIP streams (one independent zlib stream per channel).
     */
    static bool decode_zip(const uint8_t* pos, const size_t available,
                           const size_t channels, const size_t channel_size,
                           std::vector<uint8_t>& out)
    {
        const uint8_t* in = pos;
        size_t in_remaining = available;

        for (size_t ch = 0; ch < channels; ++ch) {
            z_stream strm = {};
            strm.next_in = const_cast<uint8_t*>(in);
            strm.avail_in = static_cast<uInt>(in_remaining);
            strm.next_out = out.data() + ch * channel_size;
            strm.avail_out = static_cast<uInt>(channel_size);
            if (strm.avail_out != channel_size) {
                return false; // channel larger than uInt
            }

            if (inflateInit(&strm) != Z_OK) {
                return false;
            }
            const int ret = inflate(&strm, Z_FINISH);
            inflateEnd(&strm);
            if (ret != Z_STREAM_END) {
                return false;
            }
            // advance past the consumed zlib stream
            const size_t consumed = strm.next_in - in;
            in += consumed;
            in_remaining -= consumed;
        }
        return true;
    }

    /**
     * Merge planar channel data into the output ARGB pixmap.
     */
    static void fill_pixmap(Pixmap& pm, const std::vector<uint8_t>& chan,
                            const ColorMode color_mode, const uint8_t* palette,
                            const size_t width, const size_t height,
                            const size_t bps, const size_t channels)
    {
        const size_t channel_size = height * width * bps;

        // number of color components for the mode; extra channels are alpha
        size_t base_channels = 0;
        switch (color_mode) {
            case ColorMode::Rgb:
            case ColorMode::Cmyk:
            case ColorMode::Lab:
                base_channels = 3;
                if (color_mode == ColorMode::Cmyk) {
                    base_channels = 4;
                }
                break;
            case ColorMode::Grayscale:
            case ColorMode::Duotone:
            case ColorMode::Indexed:
                base_channels = 1;
                break;
            default:
                break;
        }
        const bool has_alpha = channels > base_channels;
        const size_t alpha_ch = has_alpha ? base_channels : 0;

        // offset of sample (x, y) in channel plane c
        const auto at = [&](const size_t c, const size_t x, const size_t y) {
            return c * channel_size + (y * width + x) * bps;
        };

        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                argb_t px { argb_t::max, 0, 0, 0 };

                switch (color_mode) {
                    case ColorMode::Rgb:
                        px.r = sample(chan.data(), at(0, x, y), bps);
                        px.g = sample(chan.data(), at(1, x, y), bps);
                        px.b = sample(chan.data(), at(2, x, y), bps);
                        break;
                    case ColorMode::Grayscale:
                    case ColorMode::Duotone: {
                        const uint8_t v = sample(chan.data(), at(0, x, y), bps);
                        px.r = px.g = px.b = v;
                        break;
                    }
                    case ColorMode::Indexed:
                        if (palette) {
                            const uint8_t idx =
                                sample(chan.data(), at(0, x, y), bps);
                            px.r = palette[idx];
                            px.g = palette[256 + idx];
                            px.b = palette[512 + idx];
                        }
                        break;
                    case ColorMode::Cmyk: {
                        const uint8_t c = sample(chan.data(), at(0, x, y), bps);
                        const uint8_t m = sample(chan.data(), at(1, x, y), bps);
                        const uint8_t yc =
                            sample(chan.data(), at(2, x, y), bps);
                        const uint8_t k = sample(chan.data(), at(3, x, y), bps);
                        const int ic = 255 - c;
                        const int im = 255 - m;
                        const int iy = 255 - yc;
                        const int ik = 255 - k;
                        px.r = static_cast<uint8_t>(
                            std::clamp(ic * ik / 255, 0, 255));
                        px.g = static_cast<uint8_t>(
                            std::clamp(im * ik / 255, 0, 255));
                        px.b = static_cast<uint8_t>(
                            std::clamp(iy * ik / 255, 0, 255));
                        break;
                    }
                    case ColorMode::Lab:
                        lab_to_rgb(sample(chan.data(), at(0, x, y), bps),
                                   sample(chan.data(), at(1, x, y), bps),
                                   sample(chan.data(), at(2, x, y), bps), px.r,
                                   px.g, px.b);
                        break;
                    default:
                        break;
                }

                if (has_alpha) {
                    px.a = sample(chan.data(), at(alpha_ch, x, y), bps);
                }
                pm.at(x, y) = px;
            }
        }
    }
};

// register format in factory
ImageFormatPsd format_psd;

} // anonymous namespace
