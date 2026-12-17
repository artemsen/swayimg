// SPDX-License-Identifier: MIT
// AV1 (AVIF/AVIFS) image format.
// Copyright (C) 2023 Artem Senichev <artemsen@gmail.com>

#include "../formatfactory.hpp"
#include "../imageformat.hpp"

#include <avif/avif.h>

#include <format>
#include <memory>

namespace {

class ImageFormatAvif : public ImageFormat {
public:
    ImageFormatAvif() noexcept
        : ImageFormat(Priority::High, "avif")
    {
    }

    using AvifDecoder =
        std::unique_ptr<avifDecoder, decltype(&avifDecoderDestroy)>;

    [[nodiscard]] ImagePtr decode(const Data& data) const override
    {
        AvifDecoder avif = open_decoder(data);
        if (!avif) {
            return nullptr;
        }
        return decode_frames(avif, avif->imageCount);
    }

    [[nodiscard]] Pixmap preview(const Data& data, const size_t sz,
                                 const bool fill) const override
    {
        AvifDecoder avif = open_decoder(data);
        if (!avif) {
            return {};
        }

        ImagePtr image = decode_frames(avif, 1);
        if (!image) {
            return {};
        }
        if (read_metadata(data, image) &&
            FormatFactory::self().fix_orientation) {
            fix_orientation(image);
        }

        return make_thumb(image->frames[0].pm, sz, fill);
    }

private:
    /**
     * Open AVIF decoder and parse image data.
     * @param data source data to decode
     * @return decoder instance or nullptr on errors
     */
    [[nodiscard]] AvifDecoder open_decoder(const Data& data) const
    {
        if (!check_signature(data, { 'f', 't', 'y', 'p' }, 4)) {
            return { nullptr, &avifDecoderDestroy };
        }

        // open decoder
        AvifDecoder avif(avifDecoderCreate(), &avifDecoderDestroy);
        if (!avif) {
            return { nullptr, &avifDecoderDestroy };
        }
        avifResult rc =
            avifDecoderSetIOMemory(avif.get(), data.data, data.size);
        if (rc != AVIF_RESULT_OK) {
            return { nullptr, &avifDecoderDestroy };
        }
        rc = avifDecoderParse(avif.get());
        if (rc != AVIF_RESULT_OK) {
            return { nullptr, &avifDecoderDestroy };
        }

        return avif;
    }

    /**
     * Decode single frame.
     * @param avif decoder instance
     * @param pm destination pixmap
     * @return decoding status
     */
    static avifResult decode_frame(AvifDecoder& avif, Pixmap& pm)
    {
        avifResult rc;
        avifRGBImage rgb;

        avifRGBImageSetDefaults(&rgb, avif->image);

        rgb.depth = 8;
        rgb.format = AVIF_RGB_FORMAT_BGRA;

        rc = avifRGBImageAllocatePixels(&rgb);
        if (rc != AVIF_RESULT_OK) {
            return rc;
        }

        rc = avifImageYUVToRGB(avif->image, &rgb);
        if (rc == AVIF_RESULT_OK) {
            pm.create(avif->alphaPresent ? Pixmap::ARGB : Pixmap::RGB,
                      rgb.width, rgb.height);
            std::memcpy(&pm.at(0, 0), rgb.pixels,
                        static_cast<size_t>(rgb.width) * rgb.height *
                            sizeof(argb_t));
        }

        avifRGBImageFreePixels(&rgb);

        return rc;
    }

    /**
     * Allocate and decode AVIF frames.
     * @param avif decoder instance
     * @param count number of frames to decode (1 for previews)
     * @return image instance or nullptr on errors
     */
    [[nodiscard]] static ImagePtr decode_frames(AvifDecoder& avif,
                                                const int count)
    {
        // allocate image and frames
        ImagePtr image = std::make_shared<Image>();
        image->frames.resize(count);

        // decode images
        for (int i = 0; i < count; ++i) {
            Image::Frame& frame = image->frames[i];

            avifResult rc;
            if (count == 1) {
                // single image
                rc = avifDecoderNextImage(avif.get());
            } else {
                rc = avifDecoderNthImage(avif.get(), i);
            }
            if (rc != AVIF_RESULT_OK) {
                return nullptr;
            }

            rc = decode_frame(avif, frame.pm);
            if (rc != AVIF_RESULT_OK) {
                return nullptr;
            }

            if (count > 1) {
                avifImageTiming timing;
                rc = avifDecoderNthImageTiming(avif.get(), i, &timing);
                if (rc != AVIF_RESULT_OK) {
                    return nullptr;
                }
                frame.duration =
                    1000.0 / timing.timescale * timing.durationInTimescales;
            }
        }

        image->format =
            std::format("AV1 {}bpc {}", avif->image->depth,
                        avifPixelFormatToString(avif->image->yuvFormat));

        return image;
    }
};

// register format in factory
ImageFormatAvif format_avif;

} // anonymous namespace
