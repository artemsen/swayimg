// SPDX-License-Identifier: MIT
// OTF/TTF fonts format.
// Copyright (C) 2026 Artem Senichev <artemsen@gmail.com>

#include "../application.hpp"
#include "../font.hpp"
#include "../imageformat.hpp"

namespace {

class ImageFormatTtf : public ImageFormat {
public:
    ImageFormatTtf() noexcept
        : ImageFormat(Priority::Low, "ttf")
    {
    }

    // Supported font file signatures
    static constexpr const uint8_t SIGNATURE_TTF[] = { 0x00, 0x01, 0x00, 0x00 };
    static constexpr const uint8_t SIGNATURE_OTF[] = { 0x4f, 0x54, 0x54, 0x4f };
    static constexpr const uint8_t SIGNATURE_WOFF[] = { 0x77, 0x4f, 0x46 };
    // Max number of characters printed as fallback
    static constexpr const size_t FALLBACK_MAX_CHARS = 42;

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        if (!check_signature(data, SIGNATURE_TTF) &&
            !check_signature(data, SIGNATURE_OTF) &&
            !check_signature(data, SIGNATURE_WOFF)) {
            return nullptr;
        }

        Font font;
        if (!font.load(data.data, data.size)) {
            return nullptr;
        }

        // allocate image and frame
        ImagePtr image = std::make_shared<Image>();
        image->frames.resize(1);

        // create canvas with window size
        Pixmap& pm = image->frames[0].pm;
        const Size wnd_size = Application::get_ui()->get_window_size();
        pm.create(Pixmap::ARGB, wnd_size.width, wnd_size.height);
        pm.fill({ 0, 0, pm.width(), pm.height() }, bkg);

        // some fonts (e.g. symbol/emoji fonts) may lack glyphs for the
        // template text, so replace the text with any available characters
        std::wstring render_text;
        if (font.is_available(text)) {
            render_text = text;
        } else {
            render_text = font.get_available(FALLBACK_MAX_CHARS);
        }

        render(render_text, font, pm);

        image->format = "Font";
        const char* name = font.name();
        if (name) {
            image->format += ' ';
            image->format += name;
        }

        font.free();
        return image;
    }

    void set_config(Config& params) override
    {
        ImageFormat::set_config(params);
        params.get("color", color);
        params.get("background", bkg);

        std::string srctext;
        if (params.get("text", srctext, 1)) {
            size_t len = srctext.length();
            std::wstring wide(len + 1, 0);
            len = std::mbstowcs(wide.data(), srctext.c_str(),
                                len * sizeof(wide[0]));
            if (len != std::wstring::npos) {
                wide.resize(len);
                text = wide;
            }
        }
    }

private:
    /**
     * Render text line to pixmap.
     * @param line text to render
     * @param font font to use
     * @param pm target pixmap
     */
    void render(const std::wstring& line, Font& font, Pixmap& pm) const
    {
        size_t y = 0;
        for (size_t i = 1; y < pm.height(); ++i) {
            font.set_size(12 + i * i);

            size_t height = 0;
            size_t x = 0;
            for (const wchar_t ch : line) {
                const Font::Glyph* glyph = font.get_glyph(ch);
                if (!glyph) {
                    glyph = font.get_glyph('?');
                    if (!glyph) {
                        continue;
                    }
                }
                const Point pos {
                    .x = static_cast<ssize_t>(x) -
                        static_cast<ssize_t>(glyph->origin_x),
                    .y = static_cast<ssize_t>(y),
                };
                if (glyph->pm.format() == Pixmap::GS) {
                    pm.mask(glyph->pm, pos, color);
                } else {
                    pm.blend(glyph->pm, pos);
                }

                if (height == 0) {
                    height = glyph->pm.height();
                }

                x += glyph->advance;
                if (x > pm.width()) {
                    break;
                }
            }

            if (height == 0) {
                break; // no one glyph loaded
            }
            y += height;
        }
    }

private:
    // Text and its color
    std::wstring text =
        L"The quick brown fox jumps over the lazy dog 0123456789";
    argb_t color = { argb_t::max, argb_t::max, argb_t::max, argb_t::max };
    argb_t bkg = { argb_t::min, argb_t::min, argb_t::min, argb_t::min };
};

// register format in factory
ImageFormatTtf format_ttf;

} // anonymous namespace
