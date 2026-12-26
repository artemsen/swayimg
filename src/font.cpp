// SPDX-License-Identifier: MIT
// Font render.
// Copyright (C) 2022 Artem Senichev <artemsen@gmail.com>

#include "font.hpp"

#include "defaults.hpp"
#include "log.hpp"

#include <fontconfig/fontconfig.h>

#include <memory>

namespace {

/** Character used for absent glyphs. */
constexpr const wchar_t FALLBACK_CHR = L'?';

/** Default points per pixel (26.6 format). */
constexpr size_t POINT_FACTOR = 64;

/** Font config wrapper.*/
class FontConfig {
public:
    using PatternPtr = std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)>;
    using CharSetPtr = std::unique_ptr<FcCharSet, decltype(&FcCharSetDestroy)>;
    using FontSetPtr = std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)>;

    FontConfig() noexcept
    {
        if (FcInit()) {
            config = FcInitLoadConfigAndFonts();
        }
        if (!config) {
            Log::error("Unable to initialize FontConfig");
        }
    }

    ~FontConfig()
    {
        if (config) {
            FcConfigDestroy(config);
        }
        FcFini();
    }

    /**
     * Get global instance of font config.
     * @return font config instance
     */
    static FontConfig& self()
    {
        static FontConfig singleton;
        return singleton;
    }

    /**
     * Get path to the font file by its name.
     * @param name font name
     * @return path to the file or empty string if font not found
     */
    std::filesystem::path get_font_file(const char* name)
    {
        assert(config);

        const PatternPtr name_pat =
            PatternPtr(FcNameParse(reinterpret_cast<const FcChar8*>(name)),
                       FcPatternDestroy);
        if (!name_pat) {
            return {};
        }
        FcConfigSubstitute(config, name_pat.get(), FcMatchPattern);
        FcDefaultSubstitute(name_pat.get());

        FcResult result;
        const PatternPtr font_pat = PatternPtr(
            FcFontMatch(config, name_pat.get(), &result), FcPatternDestroy);
        if (font_pat) {
            FcChar8* path = nullptr;
            if (FcPatternGetString(font_pat.get(), FC_FILE, 0, &path) ==
                FcResultMatch) {
                return reinterpret_cast<const char*>(path);
            }
        }

        return {};
    }

    /**
     * Get list of font files that may contain the specified glyph.
     * A font may still lack the glyph despite matching the charset, so several
     * candidates are returned in order of preference to try one by one.
     * @param ch needed char
     * @return ordered list of font file paths (empty if no candidates)
     */
    std::vector<std::filesystem::path> get_font_files(const wchar_t ch)
    {
        assert(config);

        // create a charset object and add our character to it
        const CharSetPtr charset(FcCharSetCreate(), FcCharSetDestroy);
        if (!charset || !FcCharSetAddChar(charset.get(), ch)) {
            return {};
        }

        // create a pattern representing our search criteria
        const PatternPtr search =
            PatternPtr(FcPatternCreate(), FcPatternDestroy);
        if (!search ||
            !FcPatternAddCharSet(search.get(), FC_CHARSET, charset.get())) {
            return {};
        }

        FcConfigSubstitute(config, search.get(), FcMatchPattern);
        FcDefaultSubstitute(search.get());

        // get ordered list of matching fonts
        FcResult result;
        FontSetPtr matches(
            FcFontSort(config, search.get(), FcFalse, nullptr, &result),
            FcFontSetDestroy);
        if (!matches) {
            return {};
        }

        std::vector<std::filesystem::path> files;
        files.reserve(matches->nfont);

        for (int i = 0; i < matches->nfont; ++i) {
            FcChar8* path = nullptr;
            if (FcPatternGetString(matches->fonts[i], FC_FILE, 0, &path) ==
                FcResultMatch) {
                const std::filesystem::path file(
                    reinterpret_cast<const char*>(path));
                // avoid duplicates (same file matched with different styles)
                if (std::find(files.begin(), files.end(), file) ==
                    files.end()) {
                    files.push_back(file);
                }
            }
        }

        return files;
    }

    /**
     * Check if font config is available.
     * @return true if font config is loaded
     */
    operator bool() const { return !!config; }

private:
    FcConfig* config { nullptr }; ///< Font config instance
};

/** FreeType lib wrapper.*/
struct FreeType {
    FreeType() noexcept
    {
        FT_Error rc;
        rc = FT_Init_FreeType(&lib);
        if (rc != 0) {
            Log::error("Unable to initialize FreeType: {}",
                       FreeType::error_text(rc));
        }
    }

    ~FreeType()
    {
        if (lib) {
            FT_Done_FreeType(lib);
        }
    }

    /**
     * Get global instance of font free lib.
     * @return font free lib instance
     */
    static FreeType& self()
    {
        static FreeType singleton;
        return singleton;
    }

    /**
     * Get error message for specified code.
     * @param rc error code
     * @return error message
     */
    static const char* error_text(const FT_Error rc)
    {
        const char* text = FT_Error_String(rc);
        return text ? text : "unknown error";
    }

    operator FT_Library() { return lib; }

private:
    FT_Library lib { nullptr }; ///< Font lib instance
};

/**
 * Rasterize the glyph from the loaded slot.
 * @param glyph loaded glyph slot
 * @param baseline offset from the top of the pixmap to the baseline
 * @return rasterized glyph image with its layout metrics
 */
Font::Glyph rasterize_glyph(FT_GlyphSlot glyph, const size_t baseline)
{
    Font::Glyph result;

    const FT_Bitmap& bitmap = glyph->bitmap;

    // color glyphs are stored as BGRA (blue, green, red, alpha) bitmaps,
    // which matches the native argb_t layout, everything else is a mask
    const bool color = bitmap.pixel_mode == FT_PIXEL_MODE_BGRA;

    // distance between consecutive baselines sets the vertical pixmap extend
    const FT_Size_Metrics& metrics = glyph->face->size->metrics;
    const size_t height =
        baseline + static_cast<size_t>(-metrics.descender) / POINT_FACTOR;

    // the glyph advances the pen by its advance width
    result.advance = static_cast<size_t>(std::max<FT_Pos>(
        0, glyph->advance.x / static_cast<FT_Pos>(POINT_FACTOR)));

    // a glyph with no visible bitmap (e.g. a space) has no ink to draw; emit a
    // transparent box that still advances by the glyph's real horizontal
    // advance so spacing is preserved. Some fonts expose a glyph index but no
    // ink and a zero advance (e.g. digits in an emoji font rendered without
    // SVG support); never allocate a degenerate zero-sized pixmap for them.
    if (bitmap.width == 0 || bitmap.rows == 0) {
        result.pm.create(Pixmap::GS, std::max<size_t>(1, result.advance),
                         std::max<size_t>(1, height));
        return result;
    }

    // The glyph origin (pen position) must stay at a fixed column inside the
    // pixmap so that advances add up correctly. Leave room to the left of the
    // origin when the ink overhangs it (negative @c bitmap_left).
    const ssize_t origin_x = std::max<ssize_t>(0, -glyph->bitmap_left);
    result.origin_x = static_cast<size_t>(origin_x);

    // horizontal ink extent of the glyph within the pixmap
    const ssize_t ink_left = origin_x + glyph->bitmap_left;
    const ssize_t ink_right = ink_left + static_cast<ssize_t>(bitmap.width);
    // pixmap must hold all ink; it may be wider than the advance for
    // overhanging glyphs (e.g. a serif 'j' extending past its advance)
    const size_t width = static_cast<size_t>(std::max<ssize_t>(
        { 1, ink_right, static_cast<ssize_t>(result.advance) }));

    result.pm.create(color ? Pixmap::ARGB : Pixmap::GS, width, height);

    // calculate the visible intersection of the glyph bitmap with the pixmap
    const Rectangle rc_dst(ink_left,
                           static_cast<ssize_t>(baseline) - glyph->bitmap_top,
                           bitmap.width, bitmap.rows);
    const Rectangle rc = rc_dst.intersect({ 0, 0, width, height });
    if (!rc) {
        return result; // fully clipped (should not happen for visible glyphs)
    }

    // copy the visible part of the bitmap to the pixmap
    const size_t bpp = color ? sizeof(argb_t) : 1;
    const size_t copy_width = rc.width * bpp;
    const size_t src_x = static_cast<size_t>(rc.x - ink_left);
    const size_t src_y = static_cast<size_t>(rc.y - rc_dst.y);
    for (size_t y = 0; y < rc.height; ++y) {
        const uint8_t* src =
            &bitmap.buffer[(src_y + y) * bitmap.pitch + src_x * bpp];
        uint8_t* dst = static_cast<uint8_t*>(result.pm.ptr(rc.x, rc.y + y));
        std::memcpy(dst, src, copy_width);
    }

    return result;
}

} // anonymous namespace

Font::Font() noexcept
    : size(Defaults::text::size)
{
}

bool Font::load(const std::string& name)
{
    FontConfig& fc = FontConfig::self();
    if (!fc) {
        return false;
    }

    // get font file via FontConfig
    const FontConfig fcinit;
    const std::filesystem::path path = fc.get_font_file(name.c_str());
    if (path.empty()) {
        Log::error("Unable to find font {}", name);
        return false;
    }

    return load(path);
}

bool Font::load(const std::filesystem::path& path)
{
    FreeType& ft = FreeType::self();
    if (!ft) {
        return false;
    }

    FT_Face face;
    const FT_Error rc = FT_New_Face(ft, path.c_str(), 0, &face);
    if (rc != 0) {
        Log::error("Unable to load font from {}: {}", path.string(),
                   FreeType::error_text(rc));
        return false;
    }
    set_face(face);

    return true;
}

bool Font::load(const uint8_t* data, const size_t data_size)
{
    FreeType& ft = FreeType::self();
    if (!ft) {
        return false;
    }

    FT_Face face;
    const FT_Error rc = FT_New_Memory_Face(ft, data, data_size, 0, &face);
    if (rc != 0) {
        Log::error("Unable to load font: {}", FreeType::error_text(rc));
        return false;
    }
    set_face(face);

    return true;
}

void Font::free()
{
    if (ft_face) {
        FT_Done_Face(ft_face);
        ft_face = nullptr;
    }
}

void Font::set_face(FT_Face face)
{
    if (ft_face) {
        FT_Done_Face(ft_face);
    }
    ft_face = face;

    set_size(size);
}

const char* Font::name() const
{
    return ft_face ? ft_face->family_name : nullptr;
}

void Font::set_size(const size_t size)
{
    this->size = size;

    if (ft_face) {
        glyphs.clear();
        FT_Set_Pixel_Sizes(ft_face, 0, size * scale);
        baseline = ft_face->size->metrics.height / POINT_FACTOR;
    }
}

void Font::set_scale(const double scale)
{
    this->scale = scale;
    set_size(size);
}

const Font::Glyph* Font::get_glyph(const wchar_t ch)
{
    if (!ft_face) {
        return nullptr; // font not yet loaded
    }

    // search in cache
    const auto it = glyphs.find(ch);
    if (it != glyphs.end()) {
        return &it->second;
    }

    // load and rasterize glyph
    const FT_UInt index = FT_Get_Char_Index(ft_face, ch);
    constexpr FT_Int32 flags = FT_LOAD_RENDER | FT_LOAD_COLOR | FT_LOAD_NO_SVG;
    if (index != 0 && FT_Load_Glyph(ft_face, index, flags) == FT_Err_Ok) {
        auto [it, _] =
            glyphs.insert({ ch, rasterize_glyph(ft_face->glyph, baseline) });
        return &it->second;
    }

    return nullptr; // glyph not found
}

bool Font::is_available(const std::wstring& text)
{
    if (!ft_face || !ft_face->charmap) {
        return false;
    }
    return std::ranges::any_of(text, [&](const wchar_t ch) {
        const FT_UInt index = FT_Get_Char_Index(ft_face, ch);
        constexpr FT_Int32 flags =
            FT_LOAD_RENDER | FT_LOAD_COLOR | FT_LOAD_NO_SVG;
        return index != 0 &&
            FT_Load_Glyph(ft_face, index, flags) == FT_Err_Ok &&
            ft_face->glyph->bitmap.width > 0 && ft_face->glyph->bitmap.rows > 0;
    });
}

std::wstring Font::get_available(const size_t max) const
{
    std::wstring result;
    if (!ft_face || !ft_face->charmap || max == 0) {
        return result;
    }
    // collect characters that render as non-empty glyphs, skipping blank
    // ones (e.g. space) so a preview stays visible
    constexpr FT_Int32 flags = FT_LOAD_RENDER | FT_LOAD_COLOR | FT_LOAD_NO_SVG;
    FT_UInt glyph_index = 0;
    FT_UInt charcode = FT_Get_First_Char(ft_face, &glyph_index);
    while (glyph_index != 0 && result.size() < max) {
        const FT_UInt index = FT_Get_Char_Index(ft_face, charcode);
        if (index != 0 && FT_Load_Glyph(ft_face, index, flags) == FT_Err_Ok &&
            ft_face->glyph->bitmap.width > 0 &&
            ft_face->glyph->bitmap.rows > 0) {
            result.push_back(static_cast<wchar_t>(charcode));
        }
        charcode = FT_Get_Next_Char(ft_face, charcode, &glyph_index);
    }
    return result;
}

void FontSet::set_size(const size_t size)
{
    Font::set_size(size);
    for (auto& font : fonts) {
        font->set_size(size);
        font->set_baseline(get_baseline());
    }
}

void FontSet::set_scale(const double scale)
{
    Font::set_scale(scale);
    for (auto& font : fonts) {
        font->set_scale(scale);
        font->set_baseline(get_baseline());
    }
}

const Font::Glyph* FontSet::get_glyph(const wchar_t ch)
{
    const Font::Glyph* glyph;

    // load the default font if it is not already loaded
    if (!ft_face) {
        load(std::string(Defaults::text::font));
    }

    // search in default font
    glyph = Font::get_glyph(ch);
    if (glyph) {
        return glyph;
    }

    // search in additional fonts
    for (auto& font : fonts) {
        glyph = font->get_glyph(ch);
        if (glyph) {
            return glyph;
        }
    }

    // search for new font with the specified character support
    FontConfig& fc = FontConfig::self();
    if (fc) {
        for (const auto& path : fc.get_font_files(ch)) {
            FontPtr font = std::make_unique<Font>();
            if (font->load(path)) {
                font->set_size(size);
                font->set_scale(scale);
                font->set_baseline(get_baseline());
                glyph = font->get_glyph(ch);
                if (glyph) {
                    fonts.emplace_back(std::move(font));
                    return glyph;
                }
            }
        }
    }

    // use fallback character from default font
    return Font::get_glyph(FALLBACK_CHR);
}
