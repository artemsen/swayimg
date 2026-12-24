// SPDX-License-Identifier: MIT
// Portable anymap (PNM) image format.
// Copyright (C) 2026 Artem Senichev <artemsen@gmail.com>

#include "../imageformat.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string>

namespace {

class ImageFormatPnm : public ImageFormat {
public:
    ImageFormatPnm() noexcept
        : ImageFormat(Priority::Low, "pnm")
    {
    }

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        // check signature
        if (data.size < 3 || data.data[0] != 'P') {
            return nullptr;
        }

        // get format and encoding
        Format fmt;
        Encoding enc;
        switch (data.data[1]) {
            case '1':
                fmt = Format::BitMap;
                enc = Encoding::Plain;
                break;
            case '4':
                fmt = Format::BitMap;
                enc = Encoding::Raw;
                break;
            case '2':
                fmt = Format::GrayMap;
                enc = Encoding::Plain;
                break;
            case '5':
                fmt = Format::GrayMap;
                enc = Encoding::Raw;
                break;
            case '3':
                fmt = Format::PixMap;
                enc = Encoding::Plain;
                break;
            case '6':
                fmt = Format::PixMap;
                enc = Encoding::Raw;
                break;
            default:
                return nullptr;
        }

        try {
            size_t offset = 2; // skip 2-bytes header

            const size_t width = read_num(data, offset);
            const size_t height = read_num(data, offset);

            // max value of the channel, bitmap does not have it
            size_t max_value = argb_t::max;
            if (fmt != Format::BitMap) {
                max_value = read_num(data, offset);
                if (max_value == 0) {
                    max_value = argb_t::max; // not valid, read as 8 bit
                }
            }

            // bytes per channel
            const size_t bpc = max_value <= argb_t::max ? 1 : 2;

            // skip space after number
            ++offset;
            if (offset >= data.size) {
                throw std::out_of_range("No image data");
            }

            // allocate image and frame
            ImagePtr image = std::make_shared<Image>();
            image->frames.resize(1);
            Pixmap& pm = image->frames[0].pm;
            pm.create(Pixmap::RGB, width, height);

            // decode image
            const Data px_data = {
                .data = data.data + offset,
                .size = data.size - offset,
            };
            switch (fmt) {
                case Format::BitMap:
                    decode_pbm(px_data, enc, pm);
                    break;
                case Format::GrayMap:
                    decode_pgm(px_data, enc, bpc, max_value, pm);
                    break;
                case Format::PixMap:
                    decode_ppm(px_data, enc, bpc, max_value, pm);
                    break;
            }

            image->format = format_desc(fmt, enc, bpc);
            return image;

        } catch (std::out_of_range&) {
        } catch (std::invalid_argument&) {
        }
        return nullptr;
    }

private:
    /** PNM format. */
    enum class Format : uint8_t { BitMap, GrayMap, PixMap };
    /** PNM encoding. */
    enum class Encoding : uint8_t { Plain, Raw };

    /**
     * Get PNM format description.
     * @param fmt PNM format
     * @param enc PNM encoding
     * @param bpc bits per channel
     * @return text description of PNM format
     */
    static std::string format_desc(const Format fmt, const Encoding enc,
                                   const size_t bpc)
    {
        std::string desc;

        switch (fmt) {
            case Format::BitMap:
                desc = "PBM 1bit";
                break;
            case Format::GrayMap:
                desc = std::format("PGM {}bit ", bpc * 8);
                break;
            case Format::PixMap:
                desc = std::format("PPM {}bit ", bpc * 8 * 3);
                break;
        }

        desc += ' ';

        switch (fmt) {
            case Format::BitMap:
                desc += "bitmap";
                break;
            case Format::GrayMap:
                desc += "grayscale";
                break;
            case Format::PixMap:
                desc += "pixmap";
                break;
        }

        desc += ' ';

        switch (enc) {
            case Encoding::Raw:
                desc += "raw (binary)";
                break;
            case Encoding::Plain:
                desc += "plain (ASCII)";
                break;
        }

        return desc;
    }

    /**
     * Read number from data buffer.
     * @param data data buffer
     * @param offset position in the buffer
     * @return number
     * @throws std::out_of_range
     * @throws std::invalid_argument
     */
    static size_t read_num(const Data& data, size_t& offset)
    {
        // skip spaces
        while (offset < data.size && std::isspace(data.data[offset])) {
            ++offset;
        }
        if (offset >= data.size) {
            throw std::out_of_range("Out of data");
        }

        if (data.data[offset] == '#') {
            // skip comment up to the end of line
            while (offset < data.size && data.data[offset] != '\n') {
                ++offset;
            }

            // skip spaces
            while (offset < data.size && std::isspace(data.data[offset])) {
                ++offset;
            }
            if (offset >= data.size) {
                throw std::out_of_range("Out of data");
            }
        }

        // get number as text
        std::string ntext;
        while (offset < data.size && std::isdigit(data.data[offset])) {
            ntext += data.data[offset];
            ++offset;
        }
        if (ntext.empty()) {
            throw std::invalid_argument("Not a number");
        }

        return std::stoul(ntext);
    }

    /**
     * Convert channel value to 8 bits.
     * @param value channel value from the file
     * @param max_value max channel value in the file
     * @return channel value in range [0, 255]
     */
    static argb_t::channel to_8bit(const size_t value, const size_t max_value)
    {
        const size_t valid = std::min(value, max_value);
        if (max_value == argb_t::max) {
            return valid; // already 8 bit
        }
        return (valid * argb_t::max + max_value / 2) / max_value;
    }

    /**
     * Read channel values from ASCII data buffer.
     * @param data data buffer
     * @return array with channel values as they are in the file
     */
    static std::vector<uint16_t> read_plain(const Data& data)
    {
        std::vector<uint16_t> values;

        size_t offset = 0;
        try {
            while (offset < data.size) {
                values.push_back(
                    std::min<size_t>(read_num(data, offset), UINT16_MAX));
            }
        } catch (std::out_of_range&) {
        } catch (std::invalid_argument&) {
        }

        return values;
    }

    /**
     * Read channel values from binary data buffer.
     * @param data data buffer
     * @param bpc bytes per channel
     * @return array with channel values as they are in the file
     */
    static std::vector<uint16_t> read_raw(const Data& data, const size_t bpc)
    {
        std::vector<uint16_t> values;

        if (bpc == 1) {
            values.assign(data.data, data.data + data.size);
        } else {
            values.reserve(data.size / 2);
            for (size_t i = 0; i + 1 < data.size; i += 2) {
                values.push_back((data.data[i] << 8) | data.data[i + 1]);
            }
        }

        return values;
    }

    /**
     * Decode binary bitmap image.
     * @param data image data
     * @param pm target pixmap
     */
    static void decode_pbm_raw(const Data& data, Pixmap& pm)
    {
        size_t pos = 0;
        for (size_t y = 0; y < pm.height(); ++y) {
            for (size_t x = 0; x < pm.width(); x += 8) {
                const uint8_t bits = pos < data.size ? data.data[pos++] : 0;
                for (size_t bit = 0; bit < 8 && x + bit < pm.width(); ++bit) {
                    const bool val = (bits >> (7 - bit)) & 1;
                    argb_t& px = pm.at(x + bit, y);
                    px.a = argb_t::max;
                    px.r = val ? argb_t::min : argb_t::max;
                    px.g = px.r;
                    px.b = px.r;
                }
            }
        }
    }

    /**
     * Decode ASCII bitmap image.
     * @param data image data
     * @param pm target pixmap
     */
    static void decode_pbm_plain(const Data& data, Pixmap& pm)
    {
        size_t pos = 0;
        pm.foreach([&](argb_t& px) {
            // skip spaces
            while (pos < data.size && std::isspace(data.data[pos])) {
                ++pos;
            }
            // get color
            const argb_t::channel color =
                pos < data.size && data.data[pos] == '0' ? argb_t::max
                                                         : argb_t::min;
            // put color
            px.a = argb_t::max;
            px.r = color;
            px.g = color;
            px.b = color;

            ++pos;
        });
    }

    /**
     * Decode bitmap image.
     * @param data image data
     * @param enc data encoding
     * @param pm target pixmap
     */
    static void decode_pbm(const Data& data, const Encoding enc, Pixmap& pm)
    {
        if (enc == Encoding::Raw) {
            decode_pbm_raw(data, pm);
        } else {
            decode_pbm_plain(data, pm);
        }
    }

    /**
     * Decode graymap image.
     * @param data image data
     * @param enc data encoding
     * @param pm target pixmap
     */
    static void decode_pgm(const Data& data, const Encoding enc,
                           const size_t bpc, const size_t max_value, Pixmap& pm)
    {
        const std::vector<uint16_t> values =
            enc == Encoding::Raw ? read_raw(data, bpc) : read_plain(data);
        size_t pos = 0;
        pm.foreach([&](argb_t& px) {
            const argb_t::channel color =
                pos < values.size() ? to_8bit(values[pos++], max_value) : 0;
            px.a = argb_t::max;
            px.r = color;
            px.g = color;
            px.b = color;
        });
    }

    /**
     * Decode pixmap image.
     * @param data image data
     * @param enc data encoding
     * @param pm target pixmap
     */
    static void decode_ppm(const Data& data, const Encoding enc,
                           const size_t bpc, const size_t max_value, Pixmap& pm)
    {
        const std::vector<uint16_t> values =
            enc == Encoding::Raw ? read_raw(data, bpc) : read_plain(data);
        size_t pos = 0;
        pm.foreach([&](argb_t& px) {
            px.a = argb_t::max;
            if (pos + 2 < values.size()) {
                px.r = to_8bit(values[pos++], max_value);
                px.g = to_8bit(values[pos++], max_value);
                px.b = to_8bit(values[pos++], max_value);
            }
        });
    }
};

// register format in factory
ImageFormatPnm format_pnm;

} // anonymous namespace
