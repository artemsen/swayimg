// SPDX-License-Identifier: MIT
// WebP image format.
// Copyright (C) 2020 Artem Senichev <artemsen@gmail.com>

#include "../imageformat.hpp"

#include <webp/demux.h>

#include <cstring>
#include <memory>

namespace {

class ImageFormatWebp : public ImageFormat {
public:
    ImageFormatWebp() noexcept
        : ImageFormat(Priority::High, "webp")
    {
    }

    // WebP decoder wrapper
    using WebpDecoder =
        std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)>;

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        Decoder ctx;
        if (open_decoder(data, ctx)) {
            return decode_frames(ctx, ctx.info.frame_count);
        }
        return nullptr;
    }

    [[nodiscard]] Pixmap preview(const Data& data, const size_t sz,
                                 const bool fill) const override
    {
        Decoder ctx;
        if (open_decoder(data, ctx)) {
            const ImagePtr image = decode_frames(ctx, 1);
            if (image) {
                return make_thumb(image->frames[0].pm, sz, fill);
            }
        }
        return {};
    }

private:
    /** WebP decoder context. */
    struct Decoder {
        WebpDecoder webp = { nullptr, &WebPAnimDecoderDelete };
        WebPAnimInfo info;          ///< Animation info
        WebPBitstreamFeatures prop; ///< Bitstream properties
    };

    /**
     * Open WebP decoder and get image properties.
     * @param data source data to decode
     * @param ctx decoder context to fill
     * @return true if decoder is opened successfully
     */
    [[nodiscard]] bool open_decoder(const Data& data, Decoder& ctx) const
    {
        if (!check_signature(data, { 'R', 'I', 'F', 'F' })) {
            return false;
        }

        // get image properties
        if (WebPGetFeatures(data.data, data.size, &ctx.prop) != VP8_STATUS_OK) {
            return false;
        }

        // setup decoder
        WebPAnimDecoderOptions webp_opts;
        WebPAnimDecoderOptionsInit(&webp_opts);
        webp_opts.color_mode = MODE_BGRA;
        webp_opts.use_threads = true;

        // open decoder
        const WebPData webp_data = { .bytes = data.data, .size = data.size };
        ctx.webp.reset(WebPAnimDecoderNew(&webp_data, &webp_opts));
        if (!ctx.webp) {
            return false;
        }
        if (!WebPAnimDecoderGetInfo(ctx.webp.get(), &ctx.info)) {
            return false;
        }

        return ctx.info.frame_count > 0;
    }

    /**
     * Allocate and decode WebP frames.
     * @param ctx decoder context
     * @param count number of frames to decode (1 for previews)
     * @return image instance or nullptr on errors
     */
    [[nodiscard]] static ImagePtr decode_frames(Decoder& ctx,
                                                const size_t count)
    {
        // allocate image and frames
        ImagePtr image = std::make_shared<Image>();
        image->frames.resize(count);

        // decode frames
        int prev_timestamp = 0;
        for (size_t i = 0; i < count; ++i) {
            Image::Frame& frame = image->frames[i];
            Pixmap& pm = frame.pm;
            pm.create(ctx.prop.has_alpha ? Pixmap::ARGB : Pixmap::RGB,
                      ctx.info.canvas_width, ctx.info.canvas_height);

            uint8_t* buffer;
            int timestamp;
            if (!WebPAnimDecoderGetNext(ctx.webp.get(), &buffer, &timestamp)) {
                return nullptr;
            }
            std::memcpy(pm.ptr(0, 0), buffer, pm.stride() * pm.height());

            // set frame duration
            if (ctx.info.frame_count > 1) {
                if (timestamp > prev_timestamp) {
                    frame.duration = timestamp - prev_timestamp;
                } else {
                    frame.duration = 100;
                }
                prev_timestamp = timestamp;
            }
        }

        // set format description
        image->format = "WebP";
        if (ctx.prop.format == 1) {
            image->format += " lossy";
        } else if (ctx.prop.format == 2) {
            image->format += " lossless";
        }
        if (ctx.prop.has_alpha) {
            image->format += ", alpha";
        }
        if (ctx.prop.has_animation) {
            image->format += ", animation";
        }

        return image;
    }
};

// register format in factory
ImageFormatWebp format_webp;

} // anonymous namespace
