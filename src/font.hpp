// SPDX-License-Identifier: MIT
// Font render.
// Copyright (C) 2022 Artem Senichev <artemsen@gmail.com>

#pragma once

#include "pixmap.hpp"

// freetype stuff
#include <ft2build.h>
#include FT_FREETYPE_H

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

/** Single font. */
class Font {
public:
    Font() noexcept;
    virtual ~Font() = default;

    /** Rendered glyph image and its horizontal layout metrics. */
    struct Glyph {
        Pixmap pm;           ///< Glyph image
        size_t advance = 0;  ///< Horizontal advance
        size_t origin_x = 0; ///< Offset from the pixmap's left edge
    };

    /**
     * Load font by name.
     * @param name font face name
     * @return false if font wasn't loaded
     */
    bool load(const std::string& name);

    /**
     * Load font from file.
     * @param path path to font file
     * @return false if font wasn't loaded
     */
    bool load(const std::filesystem::path& path);

    /**
     * Load font from memory buffer.
     * @param data font data buffer
     * @param data_size buffer size
     * @return false if font wasn't loaded
     */
    bool load(const uint8_t* data, const size_t data_size);

    /**
     * Free/release font handle.
     * Swayimg contains an architectural flaw related to global static
     * instances: the order in which destructors are called is undefined,
     * which means that the automatic release of handles can lead to
     * use-after-free errors.
     * As a workaround, manual management is required (todo!).
     */
    void free();

    /**
     * Get font name.
     * @return font name
     */
    const char* name() const;

    /**
     * Set font size.
     * @param size new font size in pixels
     */
    virtual void set_size(const size_t size);

    /**
     * Set font scale based on Wayland scale.
     * @param scale the scale factor to multiply by
     */
    virtual void set_scale(const double scale);

    /**
     * Get glyph pixmap for the character.
     * @param ch character to render
     * @return glyph pixmap, nullptr if not found
     */
    virtual const Glyph* get_glyph(const wchar_t ch);

    /**
     * Override the baseline offset (pixels from the top of a glyph pixmap to
     * the baseline) used when rasterizing this font's glyphs.
     * @param value new baseline offset
     */
    void set_baseline(const size_t value) { baseline = value; }

    /**
     * Get the baseline offset used for this font's glyphs.
     * @return baseline offset in pixels
     */
    size_t get_baseline() const { return baseline; }

    /**
     * Check whether this font contains any of the text characters.
     * @param text characters to check
     * @return true if at least one character glyph is exists
     */
    bool is_available(const std::wstring& text);

    /**
     * Get characters that render as non-empty glyphs in this font.
     * @param max maximum number of characters to collect
     * @return string of available characters, empty if the font has none
     */
    std::wstring get_available(const size_t max) const;

    /**
     * Check if font is loaded.
     * @return true if font is loaded
     */
    operator bool() const { return !!ft_face; }

private:
    /**
     * Set new font face.
     * @param face font face to set
     */
    void set_face(FT_Face face);

protected:
    FT_Face ft_face { nullptr }; ///< Font face instance
    size_t size;                 ///< Font size in pixels
    double scale { 1.0 };        ///< Font scale
    size_t baseline { 0 };       ///< Offset from the top of glyph
    bool fixed_size { false };   ///< Font is bitmap

    std::unordered_map<wchar_t, Glyph> glyphs; ///< Rendered glyph images
};

/** Set of fonts. */
class FontSet : public Font {
public:
    /**
     * Set font size.
     * @param size new font size in pixels
     */
    void set_size(const size_t size) override;

    /**
     * Set font scale based on Wayland scale.
     * @param scale the scale factor to multiply by
     */
    void set_scale(const double scale) override;

    /**
     * Get glyph pixmap for the character.
     * @param ch character to render
     * @return glyph pixmap, nullptr if not found
     */
    const Glyph* get_glyph(const wchar_t ch) override;

private:
    using FontPtr = std::unique_ptr<Font>;
    std::vector<FontPtr> fonts; ///< Additional fonts
};
