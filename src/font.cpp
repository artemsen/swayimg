// SPDX-License-Identifier: MIT
// Font render.
// Copyright (C) 2022 Artem Senichev <artemsen@gmail.com>

#include "font.hpp"

#include "buildconf.hpp"
#include "defaults.hpp"
#include "log.hpp"

#include <fontconfig/fontconfig.h>

#ifdef HAVE_LIBRSVG
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wc2y-extensions"
#include <librsvg/rsvg.h>
#pragma GCC diagnostic pop
#include <freetype/otsvg.h>
#include FT_MODULE_H
#include <mutex>
#include <unordered_map>
#endif // HAVE_LIBRSVG

#include <cstdlib>
#include <memory>

namespace {

/** Character used for absent glyphs. */
constexpr const wchar_t FALLBACK_CHR = L'?';

/** Default points per pixel (26.6 format). */
constexpr size_t POINT_FACTOR = 64;

/**
 * Flags used when loading glyphs for rasterization.  When an SVG renderer
 * (librsvg) is available, OT-SVG color glyphs are rasterized through the
 * registered hooks, so SVG loading must be allowed.  Without librsvg, SVG
 * glyphs cannot be rasterized and must be skipped to avoid errors.
 */
#ifdef HAVE_LIBRSVG
constexpr FT_Int32 GLYPH_LOAD_FLAGS = FT_LOAD_RENDER | FT_LOAD_COLOR;
#else
constexpr FT_Int32 GLYPH_LOAD_FLAGS =
    FT_LOAD_RENDER | FT_LOAD_COLOR | FT_LOAD_NO_SVG;
#endif // HAVE_LIBRSVG

#ifdef HAVE_LIBRSVG

/// Maximum number of parsed SVG documents kept in the handle cache.
constexpr size_t SVG_HANDLE_CACHE_MAX = 128;

/**
 * Intermediate rendering state, cached between the preset and render hooks.
 * The parsed librsvg handles are cached per SVG document so that re-rendering
 * the same glyph at another size does not re-parse (and re-pay the expensive
 * parse cost of complex color fonts).
 */
struct SvgState {
    std::mutex cache_mtx;  ///< Guards the handle cache
    std::mutex render_mtx; ///< Serializes librsvg calls
    std::unordered_map<uint64_t, RsvgHandle*> cache; ///< Parsed document cache

    ~SvgState()
    {
        for (auto& [_, handle] : cache) {
            g_object_unref(handle);
        }
    }
};

/**
 * Per-thread rendering scratch state: the recording surface between a preset
 * and its paired render call.  It is thread-local because the FreeType library
 * is shared across threads and concurrent presets/render calls must not clobber
 * each other's cairo state.
 */
struct GlyphState {
    cairo_surface_t* rec_surface = nullptr; ///< Recording surface
    double x = 0;                           ///< Bounding box offset X
    double y = 0;                           ///< Bounding box offset Y

    ~GlyphState()
    {
        if (rec_surface) {
            cairo_surface_destroy(rec_surface);
        }
    }
};

/// Thread-local scratch state for the preset/render pair.
thread_local GlyphState glyph_state;

/// FNV-1a 64-bit hash of the SVG document content, used as the cache key.
uint64_t svg_document_hash(const FT_Byte* data, const FT_ULong len)
{
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (FT_ULong i = 0; i < len; ++i) {
        hash ^= data[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

/**
 * Get a librsvg handle for the SVG document.  When `state` is the persistent
 * renderer state the parsed handle is cached keyed by the document content, so
 * later requests for the same document (e.g. another size) skip the parse.  The
 * returned handle carries one reference that the caller must release.
 */
RsvgHandle* get_document_handle(SvgState* state, FT_SVG_Document doc)
{
    const uint64_t key =
        svg_document_hash(doc->svg_document, doc->svg_document_length);

    if (state) {
        const std::scoped_lock lock(state->cache_mtx);
        const auto it = state->cache.find(key);
        if (it != state->cache.end()) {
            return g_object_ref(it->second);
        }
    }

    GError* gerror = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_data(
        doc->svg_document, doc->svg_document_length, &gerror);
    if (!handle) {
        return nullptr;
    }

    if (state) {
        const std::scoped_lock lock(state->cache_mtx);
        if (state->cache.size() >= SVG_HANDLE_CACHE_MAX) {
            g_object_unref(state->cache.begin()->second);
            state->cache.erase(state->cache.begin());
        }
        state->cache.emplace(key, g_object_ref(handle));
    }
    return handle;
}

/**
 * Init hook: called when the first OT-SVG glyph is rendered.
 */
FT_Error svg_init(FT_Pointer* state)
{
    *state = new SvgState();
    return *state ? FT_Err_Ok : FT_Err_Out_Of_Memory;
}

/**
 * Free hook: cleanup of the state structure.
 */
void svg_free(FT_Pointer* state)
{
    delete static_cast<SvgState*>(*state);
    *state = nullptr;
}

/**
 * Render hook: replay the recording surface into the pixel buffer allocated by
 * FreeType.
 */
FT_Error svg_render(FT_GlyphSlot slot, FT_Pointer*)
{
    // Wrap the FreeType-allocated pixel buffer in a cairo image surface.  The
    // surface is premultiplied ARGB32, which matches the byte layout of the
    // FreeType BGRA bitmaps already handled by the color glyph rasterizer.
    cairo_surface_t* surface = cairo_image_surface_create_for_data(
        slot->bitmap.buffer, CAIRO_FORMAT_ARGB32,
        static_cast<int>(slot->bitmap.width),
        static_cast<int>(slot->bitmap.rows), slot->bitmap.pitch);
    const cairo_status_t status = cairo_surface_status(surface);
    if (status != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return status == CAIRO_STATUS_NO_MEMORY ? FT_Err_Out_Of_Memory
                                                : FT_Err_Invalid_Outline;
    }

    cairo_t* cr = cairo_create(surface);
    const cairo_status_t cr_status = cairo_status(cr);
    if (cr_status != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        cairo_destroy(cr);
        return cr_status == CAIRO_STATUS_NO_MEMORY ? FT_Err_Out_Of_Memory
                                                   : FT_Err_Invalid_Outline;
    }

    // Translate and replay the recorded drawing for a tight rendering.
    cairo_translate(cr, -glyph_state.x, -glyph_state.y);
    cairo_set_source_surface(cr, glyph_state.rec_surface, 0.0, 0.0);
    cairo_paint(cr);
    cairo_surface_flush(surface);

    slot->bitmap.pixel_mode = FT_PIXEL_MODE_BGRA;
    slot->bitmap.num_grays = 256;
    slot->format = FT_GLYPH_FORMAT_BITMAP;

    cairo_surface_destroy(surface);
    cairo_destroy(cr);
    cairo_surface_destroy(glyph_state.rec_surface);
    glyph_state.rec_surface = nullptr;

    return FT_Err_Ok;
}

/**
 * Preset slot hook: compute the glyph dimensions, set the slot layout and,
 * when `cache` is set, keep a recording surface for the render hook.
 */
FT_Error svg_preset_slot(FT_GlyphSlot slot, FT_Bool cache,
                         FT_Pointer* state) // NOLINT(misc-const-correctness)
{
    FT_SVG_Document document = reinterpret_cast<FT_SVG_Document>(slot->other);
    const FT_Size_Metrics metrics = document->metrics;
    const FT_UShort units_per_em = document->units_per_EM;
    const FT_UShort start_glyph_id = document->start_glyph_id;
    const FT_UShort end_glyph_id = document->end_glyph_id;

    SvgState* real = reinterpret_cast<SvgState*>(*state);

    // Get a librsvg handle for the document, parsing it only once per unique
    // document (subsequent sizes reuse the cached handle).
    RsvgHandle* handle = get_document_handle(real, document);
    if (!handle) {
        return FT_Err_Invalid_SVG_Document;
    }

    // librsvg handles are not thread-safe, so all handle operations must be
    // serialized. The recording surface is thread-local, so concurrent threads
    // never share cairo state.
    const std::scoped_lock rlock(real->render_mtx);

    // Read the intrinsic dimensions: viewBox / width / height.
    gboolean out_has_width = FALSE;
    gboolean out_has_height = FALSE;
    gboolean out_has_viewbox = FALSE;
    RsvgLength out_width {};
    RsvgLength out_height {};
    RsvgRectangle out_viewbox {};
    rsvg_handle_get_intrinsic_dimensions(handle, &out_has_width, &out_width,
                                         &out_has_height, &out_height,
                                         &out_has_viewbox, &out_viewbox);

    // The EM square in SVG coordinates is the viewBox (or width/height)
    // extent, defaulting to the font's units_per_EM.
    double svg_width;
    double svg_height;
    if (out_has_viewbox) {
        svg_width = out_viewbox.width;
        svg_height = out_viewbox.height;
    } else if (out_has_width && out_has_height) {
        svg_width = out_width.length;
        svg_height = out_height.length;
        // librsvg without explicit width/height reports 1x1.
        if (out_width.length == 1 && out_height.length == 1) {
            svg_width = units_per_em;
            svg_height = units_per_em;
        }
    } else {
        svg_width = units_per_em;
        svg_height = units_per_em;
    }

    // Scale factors from SVG coordinates to the requested output size.
    const double x_svg_to_out = static_cast<double>(metrics.x_ppem) / svg_width;
    const double y_svg_to_out =
        static_cast<double>(metrics.y_ppem) / svg_height;

    // Build the drawing on a recording surface so the ink extents (and the
    // recorded operations) can be reused by the render hook.
    glyph_state.rec_surface =
        cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, nullptr);
    cairo_t* rec_cr = cairo_create(glyph_state.rec_surface);

    // Translate the FreeType transformation (intended for the TTF/CFF
    // coordinate system) into the SVG coordinate system.
    cairo_matrix_t transform {};
    transform.xx = static_cast<double>(document->transform.xx) / 65536.0;
    transform.xy = -static_cast<double>(document->transform.xy) / 65536.0;
    transform.yx = -static_cast<double>(document->transform.yx) / 65536.0;
    transform.yy = static_cast<double>(document->transform.yy) / 65536.0;
    transform.x0 = static_cast<double>(document->delta.x) / x_svg_to_out / 64.0;
    transform.y0 =
        -static_cast<double>(document->delta.y) / y_svg_to_out / 64.0;

    cairo_scale(rec_cr, x_svg_to_out, y_svg_to_out);
    cairo_transform(rec_cr, &transform);

    // Render only the matching glyph element (a document shared by several
    // glyph ids has per-glyph `#glyph<ID>` elements), or the whole document.
    char id_buf[32];
    const char* id = nullptr;
    if (start_glyph_id < end_glyph_id) {
        std::snprintf(id_buf, sizeof(id_buf), "#glyph%u", slot->glyph_index);
        id = id_buf;
    }

    const RsvgRectangle viewport {
        .x = 0,
        .y = 0,
        .width = svg_width,
        .height = svg_height,
    };
    const gboolean ret =
        rsvg_handle_render_layer(handle, rec_cr, id, &viewport, nullptr);
    if (!ret) {
        cairo_surface_destroy(glyph_state.rec_surface);
        glyph_state.rec_surface = nullptr;
        cairo_destroy(rec_cr);
        g_object_unref(handle);
        return FT_Err_Invalid_SVG_Document;
    }

    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
    cairo_recording_surface_ink_extents(glyph_state.rec_surface, &x, &y, &width,
                                        &height);
    glyph_state.x = x;
    glyph_state.y = y;

    // Preset the slot layout and the bitmap size.
    slot->bitmap_left = static_cast<FT_Int>(x);
    slot->bitmap_top = static_cast<FT_Int>(-y);
    slot->bitmap.rows = static_cast<unsigned int>(height + 0.99999);
    slot->bitmap.width = static_cast<unsigned int>(width + 0.99999);
    slot->bitmap.pitch = static_cast<int>(slot->bitmap.width) * 4;
    slot->bitmap.pixel_mode = FT_PIXEL_MODE_BGRA;

    // Set the glyph metrics from the bounding box.
    slot->metrics.width = static_cast<FT_Pos>(width * 64.0);
    slot->metrics.height = static_cast<FT_Pos>(height * 64.0);
    slot->metrics.horiBearingX = static_cast<FT_Pos>(x * 64.0);
    slot->metrics.horiBearingY = static_cast<FT_Pos>(-y * 64.0);
    if (slot->metrics.vertAdvance == 0) {
        slot->metrics.vertAdvance = static_cast<FT_Pos>(height * 78.8);
    }
    slot->metrics.vertBearingX = static_cast<FT_Pos>(-width * 32.0);
    slot->metrics.vertBearingY =
        slot->metrics.vertAdvance / 2 - static_cast<FT_Pos>(height * 32.0);

    if (cache) {
        // Keep the recording surface for the render hook; only free the ctx.
        cairo_destroy(rec_cr);
        g_object_unref(handle);
        return FT_Err_Ok;
    }

    cairo_surface_destroy(glyph_state.rec_surface);
    glyph_state.rec_surface = nullptr;
    cairo_destroy(rec_cr);
    g_object_unref(handle);
    return FT_Err_Ok;
}

/** FreeType SVG renderer hooks. */
SVG_RendererHooks svg_hooks {
    .init_svg = svg_init,
    .free_svg = svg_free,
    .render_svg = svg_render,
    .preset_slot = svg_preset_slot,
};

bool enable_svg_rendering(FT_Library lib)
{
    const FT_Error rc = FT_Property_Set(lib, "ot-svg", "svg-hooks", &svg_hooks);
    if (rc != FT_Err_Ok) {
        const char* text = FT_Error_String(rc);
        Log::error("Unable to enable SVG font rendering: {}",
                   text ? text : "unknown error");
        return false;
    }
    return true;
}

#endif // HAVE_LIBRSVG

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
        if (rc != 0 || !lib) {
            Log::error("Unable to initialize FreeType: {}",
                       FreeType::error_text(rc));
        } else {
#ifdef HAVE_LIBRSVG
            enable_svg_rendering(lib);
#endif // HAVE_LIBRSVG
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

    // Bitmap-only fonts (e.g. color emoji CBDT fonts) have no scalable
    // outlines, so they can only be rendered from their embedded fixed-size
    // bitmaps and must be reached through FT_Select_Size instead of scaling.
    fixed_size = !FT_IS_SCALABLE(face) && FT_HAS_FIXED_SIZES(face);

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
        if (fixed_size) {
            // bitmap font: pick the embedded strike closest to the requested
            // size (falling back to the largest one)
            int best = 0;
            for (int i = 1; i < ft_face->num_fixed_sizes; ++i) {
                const FT_Bitmap_Size& b = ft_face->available_sizes[i];
                const FT_Bitmap_Size& c = ft_face->available_sizes[best];
                if (std::abs(static_cast<long>(b.y_ppem) -
                             static_cast<long>(size * scale)) <
                    std::abs(static_cast<long>(c.y_ppem) -
                             static_cast<long>(size * scale))) {
                    best = i;
                }
            }
            FT_Select_Size(ft_face, best);
        } else {
            FT_Set_Pixel_Sizes(ft_face, 0, size * scale);
        }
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
    if (index != 0 &&
        FT_Load_Glyph(ft_face, index, GLYPH_LOAD_FLAGS) == FT_Err_Ok) {
        auto [it, _] =
            glyphs.insert({ ch, rasterize_glyph(ft_face->glyph, baseline) });
        return &it->second;
    }

    return nullptr; // glyph not found
}

bool Font::is_available(const std::wstring& text)
{
    if (!ft_face) {
        return false;
    }
    return std::ranges::all_of(text, [&](const wchar_t ch) {
        return ch == L' ' || FT_Get_Char_Index(ft_face, ch) != 0;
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
    FT_UInt glyph_index = 0;
    FT_UInt charcode = FT_Get_First_Char(ft_face, &glyph_index);
    while (glyph_index != 0 && result.size() < max) {
        result.push_back(static_cast<wchar_t>(charcode));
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
