// SPDX-License-Identifier: MIT
// X PixMap image format.
// Copyright (C) 2026 Artem Senichev <artemsen@gmail.com>

#include "../imageformat.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

class ImageFormatXpm : public ImageFormat {
public:
    ImageFormatXpm() noexcept
        : ImageFormat(Priority::Low, "xpm")
    {
    }

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        // check signature
        static constexpr const char SIGNATURE[] = "/* XPM */";
        if (data.size < sizeof(SIGNATURE) ||
            std::memcmp(data.data, SIGNATURE, sizeof(SIGNATURE) - 1) != 0) {
            return nullptr;
        }
        // XPM is a text format, work on a short-lived string copy
        const std::string txt(reinterpret_cast<const char*>(data.data),
                              data.size);

        // read image header: width, height, number of colors, chars per pixel
        size_t pos = txt.find("/*");
        if (pos == std::string::npos) {
            return nullptr;
        }
        size_t width = 0;
        size_t height = 0;
        size_t colors = 0;
        size_t cpp = 0;
        const std::string header = next_string(txt, pos);
        if (!parse_numbers(header, width, height, colors, cpp)) {
            return nullptr;
        }
        if (width == 0 || height == 0 || cpp == 0 || colors == 0 ||
            width > MAX_SIZE || height > MAX_SIZE || colors > MAX_COLORS ||
            cpp > MAX_CPP) {
            return nullptr;
        }

        // read color map
        std::map<std::string, argb_t> cmap;
        for (size_t i = 0; i < colors; ++i) {
            const std::string str = next_string(txt, pos);
            if (str.size() <= cpp) {
                return nullptr;
            }
            cmap.emplace(str.substr(0, cpp), parse_color(str.substr(cpp)));
        }

        // allocate image
        ImagePtr image = std::make_shared<Image>();
        image->frames.resize(1);
        Pixmap& pm = image->frames[0].pm;
        pm.create(Pixmap::ARGB, width, height);

        // fill pixel data
        for (size_t y = 0; y < height && pos != std::string::npos; ++y) {
            const std::string str = next_string(txt, pos);
            for (size_t x = 0; x < width; ++x) {
                const size_t off = x * cpp;
                const std::string key = off + cpp <= str.size()
                    ? str.substr(off, cpp)
                    : std::string();
                pm.at(x, y) = get_color(cmap, key);
            }
        }

        image->format = "X PixMap";
        return image;
    }

private:
    /** Max image size. */
    static constexpr const size_t MAX_SIZE = 65536;
    /** Max number of colors. */
    static constexpr const size_t MAX_COLORS = 0x10000;
    /** Max chars per pixel. */
    static constexpr const size_t MAX_CPP = 8;

    /** X11 color name entry. */
    struct ColorName {
        argb_t color;     ///< Color value
        const char* name; ///< Color name
    };

    /**
     * Read the content of the next quoted string.
     * @param txt source text
     * @param pos position to search from (updated to after the string)
     * @return string content, empty on error
     */
    static std::string next_string(const std::string& txt, size_t& pos)
    {
        const size_t start = txt.find('"', pos);
        if (start == std::string::npos) {
            return {};
        }
        const size_t end = txt.find('"', start + 1);
        if (end == std::string::npos) {
            return {};
        }
        pos = end + 1;
        return txt.substr(start + 1, end - start - 1);
    }

    /**
     * Parse four numbers from the header string.
     * @param str source string
     * @param w,h,colors,cpp parsed values
     * @return true if all four values were read
     */
    static bool parse_numbers(const std::string& str, size_t& w, size_t& h,
                              size_t& colors, size_t& cpp)
    {
        size_t values[4] = {};
        size_t val_index = 0;
        size_t i = 0;
        while (i < str.size() && val_index < 4) {
            while (i < str.size() && !std::isdigit(str[i])) {
                ++i;
            }
            if (i >= str.size()) {
                break;
            }
            const uint64_t value = std::strtoull(str.data() + i, nullptr, 10);
            values[val_index] = value;
            ++val_index;
            while (i < str.size() && std::isdigit(str[i])) {
                ++i;
            }
        }
        if (val_index != 4) {
            return false;
        }
        w = values[0];
        h = values[1];
        colors = values[2];
        cpp = values[3];
        return true;
    }

    /**
     * Parse XPM color specification.
     * @param spec color spec to parse
     * @return parsed color (transparent if not recognized)
     */
    static argb_t parse_color(const std::string& spec)
    {
        // split spec into (type, value) tokens
        std::vector<std::string> tokens;
        size_t i = 0;
        while (i < spec.size()) {
            while (i < spec.size() &&
                   (spec[i] == ' ' || spec[i] == '\t' || spec[i] == '\r')) {
                ++i;
            }
            if (i >= spec.size()) {
                break;
            }
            const size_t start = i;
            while (i < spec.size() && spec[i] != ' ' && spec[i] != '\t' &&
                   spec[i] != '\r') {
                ++i;
            }
            tokens.push_back(spec.substr(start, i - start));
        }

        // prefer the "c" (color) variant, then grayscale/mono, then symbolic
        const char* types[] = { "c", "g4", "g", "m" };
        for (const char* type : types) {
            for (size_t t = 0; t + 1 < tokens.size(); ++t) {
                if (tokens[t] == type) {
                    const argb_t color = parse_color_value(tokens[t + 1]);
                    if (color.a != 0 || is_none(tokens[t + 1])) {
                        return color;
                    }
                }
            }
        }
        // symbolic fallback: try each token as a color
        for (const std::string& token : tokens) {
            const argb_t color = parse_color_value(token);
            if (color.a != 0 || is_none(token)) {
                return color;
            }
        }

        return { 0, 0, 0, 0 }; // default to transparent
    }

    /**
     * Check if the color value means "transparent".
     * @param value color value string
     * @return true if the value is "none"
     */
    static bool is_none(const std::string& value)
    {
        if (value.size() != 4) {
            return false;
        }
        for (size_t i = 0; i < 4; ++i) {
            const char chr = std::tolower(static_cast<unsigned char>(value[i]));
            if (chr != "none"[i]) {
                return false;
            }
        }
        return true;
    }

    /**
     * Parse a single color value: "#RRGGBB" hex, color name or "none".
     * @param value color value string
     * @return parsed color, transparent if not recognized
     */
    static argb_t parse_color_value(const std::string& value)
    {
        if (value.empty()) {
            return {};
        }
        if (is_none(value)) {
            return { 0, 0, 0, 0 };
        }
        if (value[0] == '#') {
            argb_t color = parse_hex(value.data() + 1);
            if (color.a != 0) {
                return color;
            }
            // grayscale/mono short hex: one repeated channel
            color = parse_gray(value.data() + 1);
            return color;
        }
        // named color or symbolic "#.." fallback
        if (const argb_t color = find_x11_color(value); color.a != 0) {
            return color;
        }
        return {};
    }

    /**
     * Parse hex color value ("RRGGBB", "RGB" or "RRRRGGGGBBBB").
     * @param hex hex color value
     * @return parsed color, transparent on error
     */
    static argb_t parse_hex(const char* hex)
    {
        const size_t len = std::strlen(hex);
        if (len == 0 || len % 3 != 0) {
            return {};
        }
        const size_t digits = len / 3;
        if (digits > 4) {
            return {};
        }
        const unsigned r = hex_val(hex, 0, digits);
        const unsigned g = hex_val(hex, digits, digits);
        const unsigned b = hex_val(hex, digits * 2, digits);
        if (r == INVALID_HEX || g == INVALID_HEX || b == INVALID_HEX) {
            return {};
        }
        uint8_t rr = static_cast<uint8_t>(r);
        uint8_t gg = static_cast<uint8_t>(g);
        uint8_t bb = static_cast<uint8_t>(b);
        if (digits == 1) {
            rr = static_cast<uint8_t>((r << 4) | r);
            gg = static_cast<uint8_t>((g << 4) | g);
            bb = static_cast<uint8_t>((b << 4) | b);
        } else if (digits > 2) {
            rr = static_cast<uint8_t>(r >> ((digits - 2) * 4));
            gg = static_cast<uint8_t>(g >> ((digits - 2) * 4));
            bb = static_cast<uint8_t>(b >> ((digits - 2) * 4));
        }
        return { argb_t::max, rr, gg, bb };
    }

    /**
     * Parse gray/monochrome hex value (one or two hex digits).
     * @param hex hex value
     * @return parsed grayscale color, transparent on error
     */
    static argb_t parse_gray(const char* hex)
    {
        const size_t len = std::strlen(hex);
        if (len == 0 || len > 2) {
            return {};
        }
        const unsigned v = hex_val(hex, 0, len);
        if (v == INVALID_HEX) {
            return {};
        }
        const uint8_t gray = len == 1 ? static_cast<uint8_t>((v << 4) | v)
                                      : static_cast<uint8_t>(v);
        return { argb_t::max, gray, gray, gray };
    }

    /**
     * Parse hex digit group.
     * @param hex source hex string
     * @param offset offset of the group
     * @param digits number of digits in the group
     * @return value or INVALID_HEX on error
     */
    static unsigned hex_val(const char* hex, const size_t offset,
                            const size_t digits)
    {
        unsigned value = 0;
        for (size_t i = 0; i < digits; ++i) {
            const char chr = hex[offset + i];
            unsigned digit;
            if (chr >= '0' && chr <= '9') {
                digit = chr - '0';
            } else if (chr >= 'a' && chr <= 'f') {
                digit = chr - 'a' + 10;
            } else if (chr >= 'A' && chr <= 'F') {
                digit = chr - 'A' + 10;
            } else {
                return INVALID_HEX;
            }
            value = (value << 4) | digit;
        }
        return value;
    }

    /** Invalid hex value marker. */
    static constexpr const unsigned INVALID_HEX = 0xffffffffU;

    /**
     * Look up a color name in the X11 table.
     * @param name color name to search
     * @return color, transparent if not found
     */
    static argb_t find_x11_color(const std::string& name)
    {
        for (const ColorName& it : X11_COLORS) {
            if (strcasecmp(it.name, name.c_str()) == 0) {
                return it.color;
            }
        }
        return {};
    }

    /**
     * Get color value from the color map.
     * @param cmap color map
     * @param key pixel key
     * @return color or transparent default
     */
    static argb_t get_color(const std::map<std::string, argb_t>& cmap,
                            const std::string& key)
    {
        const auto it = cmap.find(key);
        if (it != cmap.end()) {
            return it->second;
        }
        return { 0, 0, 0, 0 };
    }

    // clang-format off
    // X11 color names table
    static constexpr const ColorName X11_COLORS[] = {
        { .color = argb_t(argb_t::max, 240, 248, 255), .name = "aliceblue" },
        { .color = argb_t(argb_t::max, 250, 235, 215), .name = "antiquewhite" },
        { .color = argb_t(argb_t::max, 255, 239, 219), .name = "antiquewhite1" },
        { .color = argb_t(argb_t::max, 238, 223, 204), .name = "antiquewhite2" },
        { .color = argb_t(argb_t::max, 205, 192, 176), .name = "antiquewhite3" },
        { .color = argb_t(argb_t::max, 139, 131, 120), .name = "antiquewhite4" },
        { .color = argb_t(argb_t::max,   0, 255, 255), .name = "aqua" },
        { .color = argb_t(argb_t::max, 127, 255, 212), .name = "aquamarine" },
        { .color = argb_t(argb_t::max, 127, 255, 212), .name = "aquamarine1" },
        { .color = argb_t(argb_t::max, 118, 238, 198), .name = "aquamarine2" },
        { .color = argb_t(argb_t::max, 102, 205, 170), .name = "aquamarine3" },
        { .color = argb_t(argb_t::max,  69, 139, 116), .name = "aquamarine4" },
        { .color = argb_t(argb_t::max, 240, 255, 255), .name = "azure" },
        { .color = argb_t(argb_t::max, 240, 255, 255), .name = "azure1" },
        { .color = argb_t(argb_t::max, 224, 238, 238), .name = "azure2" },
        { .color = argb_t(argb_t::max, 193, 205, 205), .name = "azure3" },
        { .color = argb_t(argb_t::max, 131, 139, 139), .name = "azure4" },
        { .color = argb_t(argb_t::max, 245, 245, 220), .name = "beige" },
        { .color = argb_t(argb_t::max, 255, 228, 196), .name = "bisque" },
        { .color = argb_t(argb_t::max, 255, 228, 196), .name = "bisque1" },
        { .color = argb_t(argb_t::max, 238, 213, 183), .name = "bisque2" },
        { .color = argb_t(argb_t::max, 205, 183, 158), .name = "bisque3" },
        { .color = argb_t(argb_t::max, 139, 125, 107), .name = "bisque4" },
        { .color = argb_t(argb_t::max,   0,   0,   0), .name = "black" },
        { .color = argb_t(argb_t::max, 255, 235, 205), .name = "blanchedalmond" },
        { .color = argb_t(argb_t::max,   0,   0, 255), .name = "blue" },
        { .color = argb_t(argb_t::max,   0,   0, 255), .name = "blue1" },
        { .color = argb_t(argb_t::max,   0,   0, 238), .name = "blue2" },
        { .color = argb_t(argb_t::max,   0,   0, 205), .name = "blue3" },
        { .color = argb_t(argb_t::max,   0,   0, 139), .name = "blue4" },
        { .color = argb_t(argb_t::max, 138,  43, 226), .name = "blueviolet" },
        { .color = argb_t(argb_t::max, 165,  42,  42), .name = "brown" },
        { .color = argb_t(argb_t::max, 255,  64,  64), .name = "brown1" },
        { .color = argb_t(argb_t::max, 238,  59,  59), .name = "brown2" },
        { .color = argb_t(argb_t::max, 205,  51,  51), .name = "brown3" },
        { .color = argb_t(argb_t::max, 139,  35,  35), .name = "brown4" },
        { .color = argb_t(argb_t::max, 222, 184, 135), .name = "burlywood" },
        { .color = argb_t(argb_t::max, 255, 211, 155), .name = "burlywood1" },
        { .color = argb_t(argb_t::max, 238, 197, 145), .name = "burlywood2" },
        { .color = argb_t(argb_t::max, 205, 170, 125), .name = "burlywood3" },
        { .color = argb_t(argb_t::max, 139, 115,  85), .name = "burlywood4" },
        { .color = argb_t(argb_t::max,  95, 158, 160), .name = "cadetblue" },
        { .color = argb_t(argb_t::max, 152, 245, 255), .name = "cadetblue1" },
        { .color = argb_t(argb_t::max, 142, 229, 238), .name = "cadetblue2" },
        { .color = argb_t(argb_t::max, 122, 197, 205), .name = "cadetblue3" },
        { .color = argb_t(argb_t::max,  83, 134, 139), .name = "cadetblue4" },
        { .color = argb_t(argb_t::max, 127, 255,   0), .name = "chartreuse" },
        { .color = argb_t(argb_t::max, 127, 255,   0), .name = "chartreuse1" },
        { .color = argb_t(argb_t::max, 118, 238,   0), .name = "chartreuse2" },
        { .color = argb_t(argb_t::max, 102, 205,   0), .name = "chartreuse3" },
        { .color = argb_t(argb_t::max,  69, 139,   0), .name = "chartreuse4" },
        { .color = argb_t(argb_t::max, 210, 105,  30), .name = "chocolate" },
        { .color = argb_t(argb_t::max, 255, 127,  36), .name = "chocolate1" },
        { .color = argb_t(argb_t::max, 238, 118,  33), .name = "chocolate2" },
        { .color = argb_t(argb_t::max, 205, 102,  29), .name = "chocolate3" },
        { .color = argb_t(argb_t::max, 139,  69,  19), .name = "chocolate4" },
        { .color = argb_t(argb_t::max, 255, 127,  80), .name = "coral" },
        { .color = argb_t(argb_t::max, 255, 114,  86), .name = "coral1" },
        { .color = argb_t(argb_t::max, 238, 106,  80), .name = "coral2" },
        { .color = argb_t(argb_t::max, 205,  91,  69), .name = "coral3" },
        { .color = argb_t(argb_t::max, 139,  62,  47), .name = "coral4" },
        { .color = argb_t(argb_t::max, 100, 149, 237), .name = "cornflowerblue" },
        { .color = argb_t(argb_t::max, 255, 248, 220), .name = "cornsilk" },
        { .color = argb_t(argb_t::max, 255, 248, 220), .name = "cornsilk1" },
        { .color = argb_t(argb_t::max, 238, 232, 205), .name = "cornsilk2" },
        { .color = argb_t(argb_t::max, 205, 200, 177), .name = "cornsilk3" },
        { .color = argb_t(argb_t::max, 139, 136, 120), .name = "cornsilk4" },
        { .color = argb_t(argb_t::max, 220,  20,  60), .name = "crimson" },
        { .color = argb_t(argb_t::max,   0, 255, 255), .name = "cyan" },
        { .color = argb_t(argb_t::max,   0, 255, 255), .name = "cyan1" },
        { .color = argb_t(argb_t::max,   0, 238, 238), .name = "cyan2" },
        { .color = argb_t(argb_t::max,   0, 205, 205), .name = "cyan3" },
        { .color = argb_t(argb_t::max,   0, 139, 139), .name = "cyan4" },
        { .color = argb_t(argb_t::max,   0,   0, 139), .name = "darkblue" },
        { .color = argb_t(argb_t::max,   0, 139, 139), .name = "darkcyan" },
        { .color = argb_t(argb_t::max, 184, 134,  11), .name = "darkgoldenrod" },
        { .color = argb_t(argb_t::max, 255, 185,  15), .name = "darkgoldenrod1" },
        { .color = argb_t(argb_t::max, 238, 173,  14), .name = "darkgoldenrod2" },
        { .color = argb_t(argb_t::max, 205, 149,  12), .name = "darkgoldenrod3" },
        { .color = argb_t(argb_t::max, 139, 101,   8), .name = "darkgoldenrod4" },
        { .color = argb_t(argb_t::max, 169, 169, 169), .name = "darkgray" },
        { .color = argb_t(argb_t::max,   0, 100,   0), .name = "darkgreen" },
        { .color = argb_t(argb_t::max, 169, 169, 169), .name = "darkgrey" },
        { .color = argb_t(argb_t::max, 189, 183, 107), .name = "darkkhaki" },
        { .color = argb_t(argb_t::max, 139,   0, 139), .name = "darkmagenta" },
        { .color = argb_t(argb_t::max,  85, 107,  47), .name = "darkolivegreen" },
        { .color = argb_t(argb_t::max, 202, 255, 112), .name = "darkolivegreen1" },
        { .color = argb_t(argb_t::max, 188, 238, 104), .name = "darkolivegreen2" },
        { .color = argb_t(argb_t::max, 162, 205,  90), .name = "darkolivegreen3" },
        { .color = argb_t(argb_t::max, 110, 139,  61), .name = "darkolivegreen4" },
        { .color = argb_t(argb_t::max, 255, 140,   0), .name = "darkorange" },
        { .color = argb_t(argb_t::max, 255, 127,   0), .name = "darkorange1" },
        { .color = argb_t(argb_t::max, 238, 118,   0), .name = "darkorange2" },
        { .color = argb_t(argb_t::max, 205, 102,   0), .name = "darkorange3" },
        { .color = argb_t(argb_t::max, 139,  69,   0), .name = "darkorange4" },
        { .color = argb_t(argb_t::max, 153,  50, 204), .name = "darkorchid" },
        { .color = argb_t(argb_t::max, 191,  62, 255), .name = "darkorchid1" },
        { .color = argb_t(argb_t::max, 178,  58, 238), .name = "darkorchid2" },
        { .color = argb_t(argb_t::max, 154,  50, 205), .name = "darkorchid3" },
        { .color = argb_t(argb_t::max, 104,  34, 139), .name = "darkorchid4" },
        { .color = argb_t(argb_t::max, 139,   0,   0), .name = "darkred" },
        { .color = argb_t(argb_t::max, 233, 150, 122), .name = "darksalmon" },
        { .color = argb_t(argb_t::max, 143, 188, 143), .name = "darkseagreen" },
        { .color = argb_t(argb_t::max, 193, 255, 193), .name = "darkseagreen1" },
        { .color = argb_t(argb_t::max, 180, 238, 180), .name = "darkseagreen2" },
        { .color = argb_t(argb_t::max, 155, 205, 155), .name = "darkseagreen3" },
        { .color = argb_t(argb_t::max, 105, 139, 105), .name = "darkseagreen4" },
        { .color = argb_t(argb_t::max,  72,  61, 139), .name = "darkslateblue" },
        { .color = argb_t(argb_t::max,  47,  79,  79), .name = "darkslategray" },
        { .color = argb_t(argb_t::max, 151, 255, 255), .name = "darkslategray1" },
        { .color = argb_t(argb_t::max, 141, 238, 238), .name = "darkslategray2" },
        { .color = argb_t(argb_t::max, 121, 205, 205), .name = "darkslategray3" },
        { .color = argb_t(argb_t::max,  82, 139, 139), .name = "darkslategray4" },
        { .color = argb_t(argb_t::max,  47,  79,  79), .name = "darkslategrey" },
        { .color = argb_t(argb_t::max,   0, 206, 209), .name = "darkturquoise" },
        { .color = argb_t(argb_t::max, 148,   0, 211), .name = "darkviolet" },
        { .color = argb_t(argb_t::max, 255,  20, 147), .name = "deeppink" },
        { .color = argb_t(argb_t::max, 255,  20, 147), .name = "deeppink1" },
        { .color = argb_t(argb_t::max, 238,  18, 137), .name = "deeppink2" },
        { .color = argb_t(argb_t::max, 205,  16, 118), .name = "deeppink3" },
        { .color = argb_t(argb_t::max, 139,  10,  80), .name = "deeppink4" },
        { .color = argb_t(argb_t::max,   0, 191, 255), .name = "deepskyblue" },
        { .color = argb_t(argb_t::max,   0, 191, 255), .name = "deepskyblue1" },
        { .color = argb_t(argb_t::max,   0, 178, 238), .name = "deepskyblue2" },
        { .color = argb_t(argb_t::max,   0, 154, 205), .name = "deepskyblue3" },
        { .color = argb_t(argb_t::max,   0, 104, 139), .name = "deepskyblue4" },
        { .color = argb_t(argb_t::max, 105, 105, 105), .name = "dimgray" },
        { .color = argb_t(argb_t::max, 105, 105, 105), .name = "dimgrey" },
        { .color = argb_t(argb_t::max,  30, 144, 255), .name = "dodgerblue" },
        { .color = argb_t(argb_t::max,  30, 144, 255), .name = "dodgerblue1" },
        { .color = argb_t(argb_t::max,  28, 134, 238), .name = "dodgerblue2" },
        { .color = argb_t(argb_t::max,  24, 116, 205), .name = "dodgerblue3" },
        { .color = argb_t(argb_t::max,  16,  78, 139), .name = "dodgerblue4" },
        { .color = argb_t(argb_t::max, 178,  34,  34), .name = "firebrick" },
        { .color = argb_t(argb_t::max, 255,  48,  48), .name = "firebrick1" },
        { .color = argb_t(argb_t::max, 238,  44,  44), .name = "firebrick2" },
        { .color = argb_t(argb_t::max, 205,  38,  38), .name = "firebrick3" },
        { .color = argb_t(argb_t::max, 139,  26,  26), .name = "firebrick4" },
        { .color = argb_t(argb_t::max, 255, 250, 240), .name = "floralwhite" },
        { .color = argb_t(argb_t::max,  34, 139,  34), .name = "forestgreen" },
        { .color = argb_t(argb_t::max, 255,   0, 255), .name = "fuchsia" },
        { .color = argb_t(argb_t::max, 220, 220, 220), .name = "gainsboro" },
        { .color = argb_t(argb_t::max, 248, 248, 255), .name = "ghostwhite" },
        { .color = argb_t(argb_t::max, 255, 215,   0), .name = "gold" },
        { .color = argb_t(argb_t::max, 255, 215,   0), .name = "gold1" },
        { .color = argb_t(argb_t::max, 238, 201,   0), .name = "gold2" },
        { .color = argb_t(argb_t::max, 205, 173,   0), .name = "gold3" },
        { .color = argb_t(argb_t::max, 139, 117,   0), .name = "gold4" },
        { .color = argb_t(argb_t::max, 218, 165,  32), .name = "goldenrod" },
        { .color = argb_t(argb_t::max, 255, 193,  37), .name = "goldenrod1" },
        { .color = argb_t(argb_t::max, 238, 180,  34), .name = "goldenrod2" },
        { .color = argb_t(argb_t::max, 205, 155,  29), .name = "goldenrod3" },
        { .color = argb_t(argb_t::max, 139, 105,  20), .name = "goldenrod4" },
        { .color = argb_t(argb_t::max, 190, 190, 190), .name = "gray" },
        { .color = argb_t(argb_t::max,   0,   0,   0), .name = "gray0" },
        { .color = argb_t(argb_t::max,   3,   3,   3), .name = "gray1" },
        { .color = argb_t(argb_t::max,  26,  26,  26), .name = "gray10" },
        { .color = argb_t(argb_t::max, 255, 255, 255), .name = "gray100" },
        { .color = argb_t(argb_t::max,  28,  28,  28), .name = "gray11" },
        { .color = argb_t(argb_t::max,  31,  31,  31), .name = "gray12" },
        { .color = argb_t(argb_t::max,  33,  33,  33), .name = "gray13" },
        { .color = argb_t(argb_t::max,  36,  36,  36), .name = "gray14" },
        { .color = argb_t(argb_t::max,  38,  38,  38), .name = "gray15" },
        { .color = argb_t(argb_t::max,  41,  41,  41), .name = "gray16" },
        { .color = argb_t(argb_t::max,  43,  43,  43), .name = "gray17" },
        { .color = argb_t(argb_t::max,  46,  46,  46), .name = "gray18" },
        { .color = argb_t(argb_t::max,  48,  48,  48), .name = "gray19" },
        { .color = argb_t(argb_t::max,   5,   5,   5), .name = "gray2" },
        { .color = argb_t(argb_t::max,  51,  51,  51), .name = "gray20" },
        { .color = argb_t(argb_t::max,  54,  54,  54), .name = "gray21" },
        { .color = argb_t(argb_t::max,  56,  56,  56), .name = "gray22" },
        { .color = argb_t(argb_t::max,  59,  59,  59), .name = "gray23" },
        { .color = argb_t(argb_t::max,  61,  61,  61), .name = "gray24" },
        { .color = argb_t(argb_t::max,  64,  64,  64), .name = "gray25" },
        { .color = argb_t(argb_t::max,  66,  66,  66), .name = "gray26" },
        { .color = argb_t(argb_t::max,  69,  69,  69), .name = "gray27" },
        { .color = argb_t(argb_t::max,  71,  71,  71), .name = "gray28" },
        { .color = argb_t(argb_t::max,  74,  74,  74), .name = "gray29" },
        { .color = argb_t(argb_t::max,   8,   8,   8), .name = "gray3" },
        { .color = argb_t(argb_t::max,  77,  77,  77), .name = "gray30" },
        { .color = argb_t(argb_t::max,  79,  79,  79), .name = "gray31" },
        { .color = argb_t(argb_t::max,  82,  82,  82), .name = "gray32" },
        { .color = argb_t(argb_t::max,  84,  84,  84), .name = "gray33" },
        { .color = argb_t(argb_t::max,  87,  87,  87), .name = "gray34" },
        { .color = argb_t(argb_t::max,  89,  89,  89), .name = "gray35" },
        { .color = argb_t(argb_t::max,  92,  92,  92), .name = "gray36" },
        { .color = argb_t(argb_t::max,  94,  94,  94), .name = "gray37" },
        { .color = argb_t(argb_t::max,  97,  97,  97), .name = "gray38" },
        { .color = argb_t(argb_t::max,  99,  99,  99), .name = "gray39" },
        { .color = argb_t(argb_t::max,  10,  10,  10), .name = "gray4" },
        { .color = argb_t(argb_t::max, 102, 102, 102), .name = "gray40" },
        { .color = argb_t(argb_t::max, 105, 105, 105), .name = "gray41" },
        { .color = argb_t(argb_t::max, 107, 107, 107), .name = "gray42" },
        { .color = argb_t(argb_t::max, 110, 110, 110), .name = "gray43" },
        { .color = argb_t(argb_t::max, 112, 112, 112), .name = "gray44" },
        { .color = argb_t(argb_t::max, 115, 115, 115), .name = "gray45" },
        { .color = argb_t(argb_t::max, 117, 117, 117), .name = "gray46" },
        { .color = argb_t(argb_t::max, 120, 120, 120), .name = "gray47" },
        { .color = argb_t(argb_t::max, 122, 122, 122), .name = "gray48" },
        { .color = argb_t(argb_t::max, 125, 125, 125), .name = "gray49" },
        { .color = argb_t(argb_t::max,  13,  13,  13), .name = "gray5" },
        { .color = argb_t(argb_t::max, 127, 127, 127), .name = "gray50" },
        { .color = argb_t(argb_t::max, 130, 130, 130), .name = "gray51" },
        { .color = argb_t(argb_t::max, 133, 133, 133), .name = "gray52" },
        { .color = argb_t(argb_t::max, 135, 135, 135), .name = "gray53" },
        { .color = argb_t(argb_t::max, 138, 138, 138), .name = "gray54" },
        { .color = argb_t(argb_t::max, 140, 140, 140), .name = "gray55" },
        { .color = argb_t(argb_t::max, 143, 143, 143), .name = "gray56" },
        { .color = argb_t(argb_t::max, 145, 145, 145), .name = "gray57" },
        { .color = argb_t(argb_t::max, 148, 148, 148), .name = "gray58" },
        { .color = argb_t(argb_t::max, 150, 150, 150), .name = "gray59" },
        { .color = argb_t(argb_t::max,  15,  15,  15), .name = "gray6" },
        { .color = argb_t(argb_t::max, 153, 153, 153), .name = "gray60" },
        { .color = argb_t(argb_t::max, 156, 156, 156), .name = "gray61" },
        { .color = argb_t(argb_t::max, 158, 158, 158), .name = "gray62" },
        { .color = argb_t(argb_t::max, 161, 161, 161), .name = "gray63" },
        { .color = argb_t(argb_t::max, 163, 163, 163), .name = "gray64" },
        { .color = argb_t(argb_t::max, 166, 166, 166), .name = "gray65" },
        { .color = argb_t(argb_t::max, 168, 168, 168), .name = "gray66" },
        { .color = argb_t(argb_t::max, 171, 171, 171), .name = "gray67" },
        { .color = argb_t(argb_t::max, 173, 173, 173), .name = "gray68" },
        { .color = argb_t(argb_t::max, 176, 176, 176), .name = "gray69" },
        { .color = argb_t(argb_t::max,  18,  18,  18), .name = "gray7" },
        { .color = argb_t(argb_t::max, 179, 179, 179), .name = "gray70" },
        { .color = argb_t(argb_t::max, 181, 181, 181), .name = "gray71" },
        { .color = argb_t(argb_t::max, 184, 184, 184), .name = "gray72" },
        { .color = argb_t(argb_t::max, 186, 186, 186), .name = "gray73" },
        { .color = argb_t(argb_t::max, 189, 189, 189), .name = "gray74" },
        { .color = argb_t(argb_t::max, 191, 191, 191), .name = "gray75" },
        { .color = argb_t(argb_t::max, 194, 194, 194), .name = "gray76" },
        { .color = argb_t(argb_t::max, 196, 196, 196), .name = "gray77" },
        { .color = argb_t(argb_t::max, 199, 199, 199), .name = "gray78" },
        { .color = argb_t(argb_t::max, 201, 201, 201), .name = "gray79" },
        { .color = argb_t(argb_t::max,  20,  20,  20), .name = "gray8" },
        { .color = argb_t(argb_t::max, 204, 204, 204), .name = "gray80" },
        { .color = argb_t(argb_t::max, 207, 207, 207), .name = "gray81" },
        { .color = argb_t(argb_t::max, 209, 209, 209), .name = "gray82" },
        { .color = argb_t(argb_t::max, 212, 212, 212), .name = "gray83" },
        { .color = argb_t(argb_t::max, 214, 214, 214), .name = "gray84" },
        { .color = argb_t(argb_t::max, 217, 217, 217), .name = "gray85" },
        { .color = argb_t(argb_t::max, 219, 219, 219), .name = "gray86" },
        { .color = argb_t(argb_t::max, 222, 222, 222), .name = "gray87" },
        { .color = argb_t(argb_t::max, 224, 224, 224), .name = "gray88" },
        { .color = argb_t(argb_t::max, 227, 227, 227), .name = "gray89" },
        { .color = argb_t(argb_t::max,  23,  23,  23), .name = "gray9" },
        { .color = argb_t(argb_t::max, 229, 229, 229), .name = "gray90" },
        { .color = argb_t(argb_t::max, 232, 232, 232), .name = "gray91" },
        { .color = argb_t(argb_t::max, 235, 235, 235), .name = "gray92" },
        { .color = argb_t(argb_t::max, 237, 237, 237), .name = "gray93" },
        { .color = argb_t(argb_t::max, 240, 240, 240), .name = "gray94" },
        { .color = argb_t(argb_t::max, 242, 242, 242), .name = "gray95" },
        { .color = argb_t(argb_t::max, 245, 245, 245), .name = "gray96" },
        { .color = argb_t(argb_t::max, 247, 247, 247), .name = "gray97" },
        { .color = argb_t(argb_t::max, 250, 250, 250), .name = "gray98" },
        { .color = argb_t(argb_t::max, 252, 252, 252), .name = "gray99" },
        { .color = argb_t(argb_t::max,   0, 255,   0), .name = "green" },
        { .color = argb_t(argb_t::max,   0, 255,   0), .name = "green1" },
        { .color = argb_t(argb_t::max,   0, 238,   0), .name = "green2" },
        { .color = argb_t(argb_t::max,   0, 205,   0), .name = "green3" },
        { .color = argb_t(argb_t::max,   0, 139,   0), .name = "green4" },
        { .color = argb_t(argb_t::max, 173, 255,  47), .name = "greenyellow" },
        { .color = argb_t(argb_t::max, 190, 190, 190), .name = "grey" },
        { .color = argb_t(argb_t::max,   0,   0,   0), .name = "grey0" },
        { .color = argb_t(argb_t::max,   3,   3,   3), .name = "grey1" },
        { .color = argb_t(argb_t::max,  26,  26,  26), .name = "grey10" },
        { .color = argb_t(argb_t::max, 255, 255, 255), .name = "grey100" },
        { .color = argb_t(argb_t::max,  28,  28,  28), .name = "grey11" },
        { .color = argb_t(argb_t::max,  31,  31,  31), .name = "grey12" },
        { .color = argb_t(argb_t::max,  33,  33,  33), .name = "grey13" },
        { .color = argb_t(argb_t::max,  36,  36,  36), .name = "grey14" },
        { .color = argb_t(argb_t::max,  38,  38,  38), .name = "grey15" },
        { .color = argb_t(argb_t::max,  41,  41,  41), .name = "grey16" },
        { .color = argb_t(argb_t::max,  43,  43,  43), .name = "grey17" },
        { .color = argb_t(argb_t::max,  46,  46,  46), .name = "grey18" },
        { .color = argb_t(argb_t::max,  48,  48,  48), .name = "grey19" },
        { .color = argb_t(argb_t::max,   5,   5,   5), .name = "grey2" },
        { .color = argb_t(argb_t::max,  51,  51,  51), .name = "grey20" },
        { .color = argb_t(argb_t::max,  54,  54,  54), .name = "grey21" },
        { .color = argb_t(argb_t::max,  56,  56,  56), .name = "grey22" },
        { .color = argb_t(argb_t::max,  59,  59,  59), .name = "grey23" },
        { .color = argb_t(argb_t::max,  61,  61,  61), .name = "grey24" },
        { .color = argb_t(argb_t::max,  64,  64,  64), .name = "grey25" },
        { .color = argb_t(argb_t::max,  66,  66,  66), .name = "grey26" },
        { .color = argb_t(argb_t::max,  69,  69,  69), .name = "grey27" },
        { .color = argb_t(argb_t::max,  71,  71,  71), .name = "grey28" },
        { .color = argb_t(argb_t::max,  74,  74,  74), .name = "grey29" },
        { .color = argb_t(argb_t::max,   8,   8,   8), .name = "grey3" },
        { .color = argb_t(argb_t::max,  77,  77,  77), .name = "grey30" },
        { .color = argb_t(argb_t::max,  79,  79,  79), .name = "grey31" },
        { .color = argb_t(argb_t::max,  82,  82,  82), .name = "grey32" },
        { .color = argb_t(argb_t::max,  84,  84,  84), .name = "grey33" },
        { .color = argb_t(argb_t::max,  87,  87,  87), .name = "grey34" },
        { .color = argb_t(argb_t::max,  89,  89,  89), .name = "grey35" },
        { .color = argb_t(argb_t::max,  92,  92,  92), .name = "grey36" },
        { .color = argb_t(argb_t::max,  94,  94,  94), .name = "grey37" },
        { .color = argb_t(argb_t::max,  97,  97,  97), .name = "grey38" },
        { .color = argb_t(argb_t::max,  99,  99,  99), .name = "grey39" },
        { .color = argb_t(argb_t::max,  10,  10,  10), .name = "grey4" },
        { .color = argb_t(argb_t::max, 102, 102, 102), .name = "grey40" },
        { .color = argb_t(argb_t::max, 105, 105, 105), .name = "grey41" },
        { .color = argb_t(argb_t::max, 107, 107, 107), .name = "grey42" },
        { .color = argb_t(argb_t::max, 110, 110, 110), .name = "grey43" },
        { .color = argb_t(argb_t::max, 112, 112, 112), .name = "grey44" },
        { .color = argb_t(argb_t::max, 115, 115, 115), .name = "grey45" },
        { .color = argb_t(argb_t::max, 117, 117, 117), .name = "grey46" },
        { .color = argb_t(argb_t::max, 120, 120, 120), .name = "grey47" },
        { .color = argb_t(argb_t::max, 122, 122, 122), .name = "grey48" },
        { .color = argb_t(argb_t::max, 125, 125, 125), .name = "grey49" },
        { .color = argb_t(argb_t::max,  13,  13,  13), .name = "grey5" },
        { .color = argb_t(argb_t::max, 127, 127, 127), .name = "grey50" },
        { .color = argb_t(argb_t::max, 130, 130, 130), .name = "grey51" },
        { .color = argb_t(argb_t::max, 133, 133, 133), .name = "grey52" },
        { .color = argb_t(argb_t::max, 135, 135, 135), .name = "grey53" },
        { .color = argb_t(argb_t::max, 138, 138, 138), .name = "grey54" },
        { .color = argb_t(argb_t::max, 140, 140, 140), .name = "grey55" },
        { .color = argb_t(argb_t::max, 143, 143, 143), .name = "grey56" },
        { .color = argb_t(argb_t::max, 145, 145, 145), .name = "grey57" },
        { .color = argb_t(argb_t::max, 148, 148, 148), .name = "grey58" },
        { .color = argb_t(argb_t::max, 150, 150, 150), .name = "grey59" },
        { .color = argb_t(argb_t::max,  15,  15,  15), .name = "grey6" },
        { .color = argb_t(argb_t::max, 153, 153, 153), .name = "grey60" },
        { .color = argb_t(argb_t::max, 156, 156, 156), .name = "grey61" },
        { .color = argb_t(argb_t::max, 158, 158, 158), .name = "grey62" },
        { .color = argb_t(argb_t::max, 161, 161, 161), .name = "grey63" },
        { .color = argb_t(argb_t::max, 163, 163, 163), .name = "grey64" },
        { .color = argb_t(argb_t::max, 166, 166, 166), .name = "grey65" },
        { .color = argb_t(argb_t::max, 168, 168, 168), .name = "grey66" },
        { .color = argb_t(argb_t::max, 171, 171, 171), .name = "grey67" },
        { .color = argb_t(argb_t::max, 173, 173, 173), .name = "grey68" },
        { .color = argb_t(argb_t::max, 176, 176, 176), .name = "grey69" },
        { .color = argb_t(argb_t::max,  18,  18,  18), .name = "grey7" },
        { .color = argb_t(argb_t::max, 179, 179, 179), .name = "grey70" },
        { .color = argb_t(argb_t::max, 181, 181, 181), .name = "grey71" },
        { .color = argb_t(argb_t::max, 184, 184, 184), .name = "grey72" },
        { .color = argb_t(argb_t::max, 186, 186, 186), .name = "grey73" },
        { .color = argb_t(argb_t::max, 189, 189, 189), .name = "grey74" },
        { .color = argb_t(argb_t::max, 191, 191, 191), .name = "grey75" },
        { .color = argb_t(argb_t::max, 194, 194, 194), .name = "grey76" },
        { .color = argb_t(argb_t::max, 196, 196, 196), .name = "grey77" },
        { .color = argb_t(argb_t::max, 199, 199, 199), .name = "grey78" },
        { .color = argb_t(argb_t::max, 201, 201, 201), .name = "grey79" },
        { .color = argb_t(argb_t::max,  20,  20,  20), .name = "grey8" },
        { .color = argb_t(argb_t::max, 204, 204, 204), .name = "grey80" },
        { .color = argb_t(argb_t::max, 207, 207, 207), .name = "grey81" },
        { .color = argb_t(argb_t::max, 209, 209, 209), .name = "grey82" },
        { .color = argb_t(argb_t::max, 212, 212, 212), .name = "grey83" },
        { .color = argb_t(argb_t::max, 214, 214, 214), .name = "grey84" },
        { .color = argb_t(argb_t::max, 217, 217, 217), .name = "grey85" },
        { .color = argb_t(argb_t::max, 219, 219, 219), .name = "grey86" },
        { .color = argb_t(argb_t::max, 222, 222, 222), .name = "grey87" },
        { .color = argb_t(argb_t::max, 224, 224, 224), .name = "grey88" },
        { .color = argb_t(argb_t::max, 227, 227, 227), .name = "grey89" },
        { .color = argb_t(argb_t::max,  23,  23,  23), .name = "grey9" },
        { .color = argb_t(argb_t::max, 229, 229, 229), .name = "grey90" },
        { .color = argb_t(argb_t::max, 232, 232, 232), .name = "grey91" },
        { .color = argb_t(argb_t::max, 235, 235, 235), .name = "grey92" },
        { .color = argb_t(argb_t::max, 237, 237, 237), .name = "grey93" },
        { .color = argb_t(argb_t::max, 240, 240, 240), .name = "grey94" },
        { .color = argb_t(argb_t::max, 242, 242, 242), .name = "grey95" },
        { .color = argb_t(argb_t::max, 245, 245, 245), .name = "grey96" },
        { .color = argb_t(argb_t::max, 247, 247, 247), .name = "grey97" },
        { .color = argb_t(argb_t::max, 250, 250, 250), .name = "grey98" },
        { .color = argb_t(argb_t::max, 252, 252, 252), .name = "grey99" },
        { .color = argb_t(argb_t::max, 240, 255, 240), .name = "honeydew" },
        { .color = argb_t(argb_t::max, 240, 255, 240), .name = "honeydew1" },
        { .color = argb_t(argb_t::max, 224, 238, 224), .name = "honeydew2" },
        { .color = argb_t(argb_t::max, 193, 205, 193), .name = "honeydew3" },
        { .color = argb_t(argb_t::max, 131, 139, 131), .name = "honeydew4" },
        { .color = argb_t(argb_t::max, 255, 105, 180), .name = "hotpink" },
        { .color = argb_t(argb_t::max, 255, 110, 180), .name = "hotpink1" },
        { .color = argb_t(argb_t::max, 238, 106, 167), .name = "hotpink2" },
        { .color = argb_t(argb_t::max, 205,  96, 144), .name = "hotpink3" },
        { .color = argb_t(argb_t::max, 139,  58,  98), .name = "hotpink4" },
        { .color = argb_t(argb_t::max, 205,  92,  92), .name = "indianred" },
        { .color = argb_t(argb_t::max, 255, 106, 106), .name = "indianred1" },
        { .color = argb_t(argb_t::max, 238,  99,  99), .name = "indianred2" },
        { .color = argb_t(argb_t::max, 205,  85,  85), .name = "indianred3" },
        { .color = argb_t(argb_t::max, 139,  58,  58), .name = "indianred4" },
        { .color = argb_t(argb_t::max,  75,   0, 130), .name = "indigo" },
        { .color = argb_t(argb_t::max, 255, 255, 240), .name = "ivory" },
        { .color = argb_t(argb_t::max, 255, 255, 240), .name = "ivory1" },
        { .color = argb_t(argb_t::max, 238, 238, 224), .name = "ivory2" },
        { .color = argb_t(argb_t::max, 205, 205, 193), .name = "ivory3" },
        { .color = argb_t(argb_t::max, 139, 139, 131), .name = "ivory4" },
        { .color = argb_t(argb_t::max, 240, 230, 140), .name = "khaki" },
        { .color = argb_t(argb_t::max, 255, 246, 143), .name = "khaki1" },
        { .color = argb_t(argb_t::max, 238, 230, 133), .name = "khaki2" },
        { .color = argb_t(argb_t::max, 205, 198, 115), .name = "khaki3" },
        { .color = argb_t(argb_t::max, 139, 134,  78), .name = "khaki4" },
        { .color = argb_t(argb_t::max, 230, 230, 250), .name = "lavender" },
        { .color = argb_t(argb_t::max, 255, 240, 245), .name = "lavenderblush" },
        { .color = argb_t(argb_t::max, 255, 240, 245), .name = "lavenderblush1" },
        { .color = argb_t(argb_t::max, 238, 224, 229), .name = "lavenderblush2" },
        { .color = argb_t(argb_t::max, 205, 193, 197), .name = "lavenderblush3" },
        { .color = argb_t(argb_t::max, 139, 131, 134), .name = "lavenderblush4" },
        { .color = argb_t(argb_t::max, 124, 252,   0), .name = "lawngreen" },
        { .color = argb_t(argb_t::max, 255, 250, 205), .name = "lemonchiffon" },
        { .color = argb_t(argb_t::max, 255, 250, 205), .name = "lemonchiffon1" },
        { .color = argb_t(argb_t::max, 238, 233, 191), .name = "lemonchiffon2" },
        { .color = argb_t(argb_t::max, 205, 201, 165), .name = "lemonchiffon3" },
        { .color = argb_t(argb_t::max, 139, 137, 112), .name = "lemonchiffon4" },
        { .color = argb_t(argb_t::max, 173, 216, 230), .name = "lightblue" },
        { .color = argb_t(argb_t::max, 191, 239, 255), .name = "lightblue1" },
        { .color = argb_t(argb_t::max, 178, 223, 238), .name = "lightblue2" },
        { .color = argb_t(argb_t::max, 154, 192, 205), .name = "lightblue3" },
        { .color = argb_t(argb_t::max, 104, 131, 139), .name = "lightblue4" },
        { .color = argb_t(argb_t::max, 240, 128, 128), .name = "lightcoral" },
        { .color = argb_t(argb_t::max, 224, 255, 255), .name = "lightcyan" },
        { .color = argb_t(argb_t::max, 224, 255, 255), .name = "lightcyan1" },
        { .color = argb_t(argb_t::max, 209, 238, 238), .name = "lightcyan2" },
        { .color = argb_t(argb_t::max, 180, 205, 205), .name = "lightcyan3" },
        { .color = argb_t(argb_t::max, 122, 139, 139), .name = "lightcyan4" },
        { .color = argb_t(argb_t::max, 238, 221, 130), .name = "lightgoldenrod" },
        { .color = argb_t(argb_t::max, 255, 236, 139), .name = "lightgoldenrod1" },
        { .color = argb_t(argb_t::max, 238, 220, 130), .name = "lightgoldenrod2" },
        { .color = argb_t(argb_t::max, 205, 190, 112), .name = "lightgoldenrod3" },
        { .color = argb_t(argb_t::max, 139, 129,  76), .name = "lightgoldenrod4" },
        { .color = argb_t(argb_t::max, 250, 250, 210), .name = "lightgoldenrodyellow" },
        { .color = argb_t(argb_t::max, 211, 211, 211), .name = "lightgray" },
        { .color = argb_t(argb_t::max, 144, 238, 144), .name = "lightgreen" },
        { .color = argb_t(argb_t::max, 211, 211, 211), .name = "lightgrey" },
        { .color = argb_t(argb_t::max, 255, 182, 193), .name = "lightpink" },
        { .color = argb_t(argb_t::max, 255, 174, 185), .name = "lightpink1" },
        { .color = argb_t(argb_t::max, 238, 162, 173), .name = "lightpink2" },
        { .color = argb_t(argb_t::max, 205, 140, 149), .name = "lightpink3" },
        { .color = argb_t(argb_t::max, 139,  95, 101), .name = "lightpink4" },
        { .color = argb_t(argb_t::max, 255, 160, 122), .name = "lightsalmon" },
        { .color = argb_t(argb_t::max, 255, 160, 122), .name = "lightsalmon1" },
        { .color = argb_t(argb_t::max, 238, 149, 114), .name = "lightsalmon2" },
        { .color = argb_t(argb_t::max, 205, 129,  98), .name = "lightsalmon3" },
        { .color = argb_t(argb_t::max, 139,  87,  66), .name = "lightsalmon4" },
        { .color = argb_t(argb_t::max,  32, 178, 170), .name = "lightseagreen" },
        { .color = argb_t(argb_t::max, 135, 206, 250), .name = "lightskyblue" },
        { .color = argb_t(argb_t::max, 176, 226, 255), .name = "lightskyblue1" },
        { .color = argb_t(argb_t::max, 164, 211, 238), .name = "lightskyblue2" },
        { .color = argb_t(argb_t::max, 141, 182, 205), .name = "lightskyblue3" },
        { .color = argb_t(argb_t::max,  96, 123, 139), .name = "lightskyblue4" },
        { .color = argb_t(argb_t::max, 132, 112, 255), .name = "lightslateblue" },
        { .color = argb_t(argb_t::max, 119, 136, 153), .name = "lightslategray" },
        { .color = argb_t(argb_t::max, 119, 136, 153), .name = "lightslategrey" },
        { .color = argb_t(argb_t::max, 176, 196, 222), .name = "lightsteelblue" },
        { .color = argb_t(argb_t::max, 202, 225, 255), .name = "lightsteelblue1" },
        { .color = argb_t(argb_t::max, 188, 210, 238), .name = "lightsteelblue2" },
        { .color = argb_t(argb_t::max, 162, 181, 205), .name = "lightsteelblue3" },
        { .color = argb_t(argb_t::max, 110, 123, 139), .name = "lightsteelblue4" },
        { .color = argb_t(argb_t::max, 255, 255, 224), .name = "lightyellow" },
        { .color = argb_t(argb_t::max, 255, 255, 224), .name = "lightyellow1" },
        { .color = argb_t(argb_t::max, 238, 238, 209), .name = "lightyellow2" },
        { .color = argb_t(argb_t::max, 205, 205, 180), .name = "lightyellow3" },
        { .color = argb_t(argb_t::max, 139, 139, 122), .name = "lightyellow4" },
        { .color = argb_t(argb_t::max,   0, 255,   0), .name = "lime" },
        { .color = argb_t(argb_t::max,  50, 205,  50), .name = "limegreen" },
        { .color = argb_t(argb_t::max, 250, 240, 230), .name = "linen" },
        { .color = argb_t(argb_t::max, 255,   0, 255), .name = "magenta" },
        { .color = argb_t(argb_t::max, 255,   0, 255), .name = "magenta1" },
        { .color = argb_t(argb_t::max, 238,   0, 238), .name = "magenta2" },
        { .color = argb_t(argb_t::max, 205,   0, 205), .name = "magenta3" },
        { .color = argb_t(argb_t::max, 139,   0, 139), .name = "magenta4" },
        { .color = argb_t(argb_t::max, 176,  48,  96), .name = "maroon" },
        { .color = argb_t(argb_t::max, 255,  52, 179), .name = "maroon1" },
        { .color = argb_t(argb_t::max, 238,  48, 167), .name = "maroon2" },
        { .color = argb_t(argb_t::max, 205,  41, 144), .name = "maroon3" },
        { .color = argb_t(argb_t::max, 139,  28,  98), .name = "maroon4" },
        { .color = argb_t(argb_t::max, 102, 205, 170), .name = "mediumaquamarine" },
        { .color = argb_t(argb_t::max,   0,   0, 205), .name = "mediumblue" },
        { .color = argb_t(argb_t::max, 186,  85, 211), .name = "mediumorchid" },
        { .color = argb_t(argb_t::max, 224, 102, 255), .name = "mediumorchid1" },
        { .color = argb_t(argb_t::max, 209,  95, 238), .name = "mediumorchid2" },
        { .color = argb_t(argb_t::max, 180,  82, 205), .name = "mediumorchid3" },
        { .color = argb_t(argb_t::max, 122,  55, 139), .name = "mediumorchid4" },
        { .color = argb_t(argb_t::max, 147, 112, 219), .name = "mediumpurple" },
        { .color = argb_t(argb_t::max, 171, 130, 255), .name = "mediumpurple1" },
        { .color = argb_t(argb_t::max, 159, 121, 238), .name = "mediumpurple2" },
        { .color = argb_t(argb_t::max, 137, 104, 205), .name = "mediumpurple3" },
        { .color = argb_t(argb_t::max,  93,  71, 139), .name = "mediumpurple4" },
        { .color = argb_t(argb_t::max,  60, 179, 113), .name = "mediumseagreen" },
        { .color = argb_t(argb_t::max, 123, 104, 238), .name = "mediumslateblue" },
        { .color = argb_t(argb_t::max,   0, 250, 154), .name = "mediumspringgreen" },
        { .color = argb_t(argb_t::max,  72, 209, 204), .name = "mediumturquoise" },
        { .color = argb_t(argb_t::max, 199,  21, 133), .name = "mediumvioletred" },
        { .color = argb_t(argb_t::max,  25,  25, 112), .name = "midnightblue" },
        { .color = argb_t(argb_t::max, 245, 255, 250), .name = "mintcream" },
        { .color = argb_t(argb_t::max, 255, 228, 225), .name = "mistyrose" },
        { .color = argb_t(argb_t::max, 255, 228, 225), .name = "mistyrose1" },
        { .color = argb_t(argb_t::max, 238, 213, 210), .name = "mistyrose2" },
        { .color = argb_t(argb_t::max, 205, 183, 181), .name = "mistyrose3" },
        { .color = argb_t(argb_t::max, 139, 125, 123), .name = "mistyrose4" },
        { .color = argb_t(argb_t::max, 255, 228, 181), .name = "moccasin" },
        { .color = argb_t(argb_t::max, 255, 222, 173), .name = "navajowhite" },
        { .color = argb_t(argb_t::max, 255, 222, 173), .name = "navajowhite1" },
        { .color = argb_t(argb_t::max, 238, 207, 161), .name = "navajowhite2" },
        { .color = argb_t(argb_t::max, 205, 179, 139), .name = "navajowhite3" },
        { .color = argb_t(argb_t::max, 139, 121,  94), .name = "navajowhite4" },
        { .color = argb_t(argb_t::max,   0,   0, 128), .name = "navy" },
        { .color = argb_t(argb_t::max,   0,   0, 128), .name = "navyblue" },
        { .color = argb_t(argb_t::max, 253, 245, 230), .name = "oldlace" },
        { .color = argb_t(argb_t::max, 128, 128,   0), .name = "olive" },
        { .color = argb_t(argb_t::max, 107, 142,  35), .name = "olivedrab" },
        { .color = argb_t(argb_t::max, 192, 255,  62), .name = "olivedrab1" },
        { .color = argb_t(argb_t::max, 179, 238,  58), .name = "olivedrab2" },
        { .color = argb_t(argb_t::max, 154, 205,  50), .name = "olivedrab3" },
        { .color = argb_t(argb_t::max, 105, 139,  34), .name = "olivedrab4" },
        { .color = argb_t(argb_t::max, 255, 165,   0), .name = "orange" },
        { .color = argb_t(argb_t::max, 255, 165,   0), .name = "orange1" },
        { .color = argb_t(argb_t::max, 238, 154,   0), .name = "orange2" },
        { .color = argb_t(argb_t::max, 205, 133,   0), .name = "orange3" },
        { .color = argb_t(argb_t::max, 139,  90,   0), .name = "orange4" },
        { .color = argb_t(argb_t::max, 255,  69,   0), .name = "orangered" },
        { .color = argb_t(argb_t::max, 255,  69,   0), .name = "orangered1" },
        { .color = argb_t(argb_t::max, 238,  64,   0), .name = "orangered2" },
        { .color = argb_t(argb_t::max, 205,  55,   0), .name = "orangered3" },
        { .color = argb_t(argb_t::max, 139,  37,   0), .name = "orangered4" },
        { .color = argb_t(argb_t::max, 218, 112, 214), .name = "orchid" },
        { .color = argb_t(argb_t::max, 255, 131, 250), .name = "orchid1" },
        { .color = argb_t(argb_t::max, 238, 122, 233), .name = "orchid2" },
        { .color = argb_t(argb_t::max, 205, 105, 201), .name = "orchid3" },
        { .color = argb_t(argb_t::max, 139,  71, 137), .name = "orchid4" },
        { .color = argb_t(argb_t::max, 238, 232, 170), .name = "palegoldenrod" },
        { .color = argb_t(argb_t::max, 152, 251, 152), .name = "palegreen" },
        { .color = argb_t(argb_t::max, 154, 255, 154), .name = "palegreen1" },
        { .color = argb_t(argb_t::max, 144, 238, 144), .name = "palegreen2" },
        { .color = argb_t(argb_t::max, 124, 205, 124), .name = "palegreen3" },
        { .color = argb_t(argb_t::max,  84, 139,  84), .name = "palegreen4" },
        { .color = argb_t(argb_t::max, 175, 238, 238), .name = "paleturquoise" },
        { .color = argb_t(argb_t::max, 187, 255, 255), .name = "paleturquoise1" },
        { .color = argb_t(argb_t::max, 174, 238, 238), .name = "paleturquoise2" },
        { .color = argb_t(argb_t::max, 150, 205, 205), .name = "paleturquoise3" },
        { .color = argb_t(argb_t::max, 102, 139, 139), .name = "paleturquoise4" },
        { .color = argb_t(argb_t::max, 219, 112, 147), .name = "palevioletred" },
        { .color = argb_t(argb_t::max, 255, 130, 171), .name = "palevioletred1" },
        { .color = argb_t(argb_t::max, 238, 121, 159), .name = "palevioletred2" },
        { .color = argb_t(argb_t::max, 205, 104, 137), .name = "palevioletred3" },
        { .color = argb_t(argb_t::max, 139,  71,  93), .name = "palevioletred4" },
        { .color = argb_t(argb_t::max, 255, 239, 213), .name = "papayawhip" },
        { .color = argb_t(argb_t::max, 255, 218, 185), .name = "peachpuff" },
        { .color = argb_t(argb_t::max, 255, 218, 185), .name = "peachpuff1" },
        { .color = argb_t(argb_t::max, 238, 203, 173), .name = "peachpuff2" },
        { .color = argb_t(argb_t::max, 205, 175, 149), .name = "peachpuff3" },
        { .color = argb_t(argb_t::max, 139, 119, 101), .name = "peachpuff4" },
        { .color = argb_t(argb_t::max, 205, 133,  63), .name = "peru" },
        { .color = argb_t(argb_t::max, 255, 192, 203), .name = "pink" },
        { .color = argb_t(argb_t::max, 255, 181, 197), .name = "pink1" },
        { .color = argb_t(argb_t::max, 238, 169, 184), .name = "pink2" },
        { .color = argb_t(argb_t::max, 205, 145, 158), .name = "pink3" },
        { .color = argb_t(argb_t::max, 139,  99, 108), .name = "pink4" },
        { .color = argb_t(argb_t::max, 221, 160, 221), .name = "plum" },
        { .color = argb_t(argb_t::max, 255, 187, 255), .name = "plum1" },
        { .color = argb_t(argb_t::max, 238, 174, 238), .name = "plum2" },
        { .color = argb_t(argb_t::max, 205, 150, 205), .name = "plum3" },
        { .color = argb_t(argb_t::max, 139, 102, 139), .name = "plum4" },
        { .color = argb_t(argb_t::max, 176, 224, 230), .name = "powderblue" },
        { .color = argb_t(argb_t::max, 160,  32, 240), .name = "purple" },
        { .color = argb_t(argb_t::max, 155,  48, 255), .name = "purple1" },
        { .color = argb_t(argb_t::max, 145,  44, 238), .name = "purple2" },
        { .color = argb_t(argb_t::max, 125,  38, 205), .name = "purple3" },
        { .color = argb_t(argb_t::max,  85,  26, 139), .name = "purple4" },
        { .color = argb_t(argb_t::max, 102,  51, 153), .name = "rebeccapurple" },
        { .color = argb_t(argb_t::max, 255,   0,   0), .name = "red" },
        { .color = argb_t(argb_t::max, 255,   0,   0), .name = "red1" },
        { .color = argb_t(argb_t::max, 238,   0,   0), .name = "red2" },
        { .color = argb_t(argb_t::max, 205,   0,   0), .name = "red3" },
        { .color = argb_t(argb_t::max, 139,   0,   0), .name = "red4" },
        { .color = argb_t(argb_t::max, 188, 143, 143), .name = "rosybrown" },
        { .color = argb_t(argb_t::max, 255, 193, 193), .name = "rosybrown1" },
        { .color = argb_t(argb_t::max, 238, 180, 180), .name = "rosybrown2" },
        { .color = argb_t(argb_t::max, 205, 155, 155), .name = "rosybrown3" },
        { .color = argb_t(argb_t::max, 139, 105, 105), .name = "rosybrown4" },
        { .color = argb_t(argb_t::max,  65, 105, 225), .name = "royalblue" },
        { .color = argb_t(argb_t::max,  72, 118, 255), .name = "royalblue1" },
        { .color = argb_t(argb_t::max,  67, 110, 238), .name = "royalblue2" },
        { .color = argb_t(argb_t::max,  58,  95, 205), .name = "royalblue3" },
        { .color = argb_t(argb_t::max,  39,  64, 139), .name = "royalblue4" },
        { .color = argb_t(argb_t::max, 139,  69,  19), .name = "saddlebrown" },
        { .color = argb_t(argb_t::max, 250, 128, 114), .name = "salmon" },
        { .color = argb_t(argb_t::max, 255, 140, 105), .name = "salmon1" },
        { .color = argb_t(argb_t::max, 238, 130,  98), .name = "salmon2" },
        { .color = argb_t(argb_t::max, 205, 112,  84), .name = "salmon3" },
        { .color = argb_t(argb_t::max, 139,  76,  57), .name = "salmon4" },
        { .color = argb_t(argb_t::max, 244, 164,  96), .name = "sandybrown" },
        { .color = argb_t(argb_t::max,  46, 139,  87), .name = "seagreen" },
        { .color = argb_t(argb_t::max,  84, 255, 159), .name = "seagreen1" },
        { .color = argb_t(argb_t::max,  78, 238, 148), .name = "seagreen2" },
        { .color = argb_t(argb_t::max,  67, 205, 128), .name = "seagreen3" },
        { .color = argb_t(argb_t::max,  46, 139,  87), .name = "seagreen4" },
        { .color = argb_t(argb_t::max, 255, 245, 238), .name = "seashell" },
        { .color = argb_t(argb_t::max, 255, 245, 238), .name = "seashell1" },
        { .color = argb_t(argb_t::max, 238, 229, 222), .name = "seashell2" },
        { .color = argb_t(argb_t::max, 205, 197, 191), .name = "seashell3" },
        { .color = argb_t(argb_t::max, 139, 134, 130), .name = "seashell4" },
        { .color = argb_t(argb_t::max, 160,  82,  45), .name = "sienna" },
        { .color = argb_t(argb_t::max, 255, 130,  71), .name = "sienna1" },
        { .color = argb_t(argb_t::max, 238, 121,  66), .name = "sienna2" },
        { .color = argb_t(argb_t::max, 205, 104,  57), .name = "sienna3" },
        { .color = argb_t(argb_t::max, 139,  71,  38), .name = "sienna4" },
        { .color = argb_t(argb_t::max, 192, 192, 192), .name = "silver" },
        { .color = argb_t(argb_t::max, 135, 206, 235), .name = "skyblue" },
        { .color = argb_t(argb_t::max, 135, 206, 255), .name = "skyblue1" },
        { .color = argb_t(argb_t::max, 126, 192, 238), .name = "skyblue2" },
        { .color = argb_t(argb_t::max, 108, 166, 205), .name = "skyblue3" },
        { .color = argb_t(argb_t::max,  74, 112, 139), .name = "skyblue4" },
        { .color = argb_t(argb_t::max, 106,  90, 205), .name = "slateblue" },
        { .color = argb_t(argb_t::max, 131, 111, 255), .name = "slateblue1" },
        { .color = argb_t(argb_t::max, 122, 103, 238), .name = "slateblue2" },
        { .color = argb_t(argb_t::max, 105,  89, 205), .name = "slateblue3" },
        { .color = argb_t(argb_t::max,  71,  60, 139), .name = "slateblue4" },
        { .color = argb_t(argb_t::max, 112, 128, 144), .name = "slategray" },
        { .color = argb_t(argb_t::max, 198, 226, 255), .name = "slategray1" },
        { .color = argb_t(argb_t::max, 185, 211, 238), .name = "slategray2" },
        { .color = argb_t(argb_t::max, 159, 182, 205), .name = "slategray3" },
        { .color = argb_t(argb_t::max, 108, 123, 139), .name = "slategray4" },
        { .color = argb_t(argb_t::max, 112, 128, 144), .name = "slategrey" },
        { .color = argb_t(argb_t::max, 255, 250, 250), .name = "snow" },
        { .color = argb_t(argb_t::max, 255, 250, 250), .name = "snow1" },
        { .color = argb_t(argb_t::max, 238, 233, 233), .name = "snow2" },
        { .color = argb_t(argb_t::max, 205, 201, 201), .name = "snow3" },
        { .color = argb_t(argb_t::max, 139, 137, 137), .name = "snow4" },
        { .color = argb_t(argb_t::max,   0, 255, 127), .name = "springgreen" },
        { .color = argb_t(argb_t::max,   0, 255, 127), .name = "springgreen1" },
        { .color = argb_t(argb_t::max,   0, 238, 118), .name = "springgreen2" },
        { .color = argb_t(argb_t::max,   0, 205, 102), .name = "springgreen3" },
        { .color = argb_t(argb_t::max,   0, 139,  69), .name = "springgreen4" },
        { .color = argb_t(argb_t::max,  70, 130, 180), .name = "steelblue" },
        { .color = argb_t(argb_t::max,  99, 184, 255), .name = "steelblue1" },
        { .color = argb_t(argb_t::max,  92, 172, 238), .name = "steelblue2" },
        { .color = argb_t(argb_t::max,  79, 148, 205), .name = "steelblue3" },
        { .color = argb_t(argb_t::max,  54, 100, 139), .name = "steelblue4" },
        { .color = argb_t(argb_t::max, 210, 180, 140), .name = "tan" },
        { .color = argb_t(argb_t::max, 255, 165,  79), .name = "tan1" },
        { .color = argb_t(argb_t::max, 238, 154,  73), .name = "tan2" },
        { .color = argb_t(argb_t::max, 205, 133,  63), .name = "tan3" },
        { .color = argb_t(argb_t::max, 139,  90,  43), .name = "tan4" },
        { .color = argb_t(argb_t::max,   0, 128, 128), .name = "teal" },
        { .color = argb_t(argb_t::max, 216, 191, 216), .name = "thistle" },
        { .color = argb_t(argb_t::max, 255, 225, 255), .name = "thistle1" },
        { .color = argb_t(argb_t::max, 238, 210, 238), .name = "thistle2" },
        { .color = argb_t(argb_t::max, 205, 181, 205), .name = "thistle3" },
        { .color = argb_t(argb_t::max, 139, 123, 139), .name = "thistle4" },
        { .color = argb_t(argb_t::max, 255,  99,  71), .name = "tomato" },
        { .color = argb_t(argb_t::max, 255,  99,  71), .name = "tomato1" },
        { .color = argb_t(argb_t::max, 238,  92,  66), .name = "tomato2" },
        { .color = argb_t(argb_t::max, 205,  79,  57), .name = "tomato3" },
        { .color = argb_t(argb_t::max, 139,  54,  38), .name = "tomato4" },
        { .color = argb_t(argb_t::max,  64, 224, 208), .name = "turquoise" },
        { .color = argb_t(argb_t::max,   0, 245, 255), .name = "turquoise1" },
        { .color = argb_t(argb_t::max,   0, 229, 238), .name = "turquoise2" },
        { .color = argb_t(argb_t::max,   0, 197, 205), .name = "turquoise3" },
        { .color = argb_t(argb_t::max,   0, 134, 139), .name = "turquoise4" },
        { .color = argb_t(argb_t::max, 238, 130, 238), .name = "violet" },
        { .color = argb_t(argb_t::max, 208,  32, 144), .name = "violetred" },
        { .color = argb_t(argb_t::max, 255,  62, 150), .name = "violetred1" },
        { .color = argb_t(argb_t::max, 238,  58, 140), .name = "violetred2" },
        { .color = argb_t(argb_t::max, 205,  50, 120), .name = "violetred3" },
        { .color = argb_t(argb_t::max, 139,  34,  82), .name = "violetred4" },
        { .color = argb_t(argb_t::max, 128, 128, 128), .name = "webgray" },
        { .color = argb_t(argb_t::max,   0, 128,   0), .name = "webgreen" },
        { .color = argb_t(argb_t::max, 128, 128, 128), .name = "webgrey" },
        { .color = argb_t(argb_t::max, 128,   0,   0), .name = "webmaroon" },
        { .color = argb_t(argb_t::max, 128,   0, 128), .name = "webpurple" },
        { .color = argb_t(argb_t::max, 245, 222, 179), .name = "wheat" },
        { .color = argb_t(argb_t::max, 255, 231, 186), .name = "wheat1" },
        { .color = argb_t(argb_t::max, 238, 216, 174), .name = "wheat2" },
        { .color = argb_t(argb_t::max, 205, 186, 150), .name = "wheat3" },
        { .color = argb_t(argb_t::max, 139, 126, 102), .name = "wheat4" },
        { .color = argb_t(argb_t::max, 255, 255, 255), .name = "white" },
        { .color = argb_t(argb_t::max, 245, 245, 245), .name = "whitesmoke" },
        { .color = argb_t(argb_t::max, 190, 190, 190), .name = "x11gray" },
        { .color = argb_t(argb_t::max,   0, 255,   0), .name = "x11green" },
        { .color = argb_t(argb_t::max, 190, 190, 190), .name = "x11grey" },
        { .color = argb_t(argb_t::max, 176,  48,  96), .name = "x11maroon" },
        { .color = argb_t(argb_t::max, 160,  32, 240), .name = "x11purple" },
        { .color = argb_t(argb_t::max, 255, 255,   0), .name = "yellow" },
        { .color = argb_t(argb_t::max, 255, 255,   0), .name = "yellow1" },
        { .color = argb_t(argb_t::max, 238, 238,   0), .name = "yellow2" },
        { .color = argb_t(argb_t::max, 205, 205,   0), .name = "yellow3" },
        { .color = argb_t(argb_t::max, 139, 139,   0), .name = "yellow4" },
        { .color = argb_t(argb_t::max, 154, 205,  50), .name = "yellowgreen" },
    };
    // clang-format on
};

// register format in factory
ImageFormatXpm format_xpm;

} // anonymous namespace
