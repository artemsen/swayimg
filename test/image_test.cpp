// SPDX-License-Identifier: MIT
// Copyright (C) 2024 Artem Senichev <artemsen@gmail.com>

#include "buildconf.hpp"
#include "formatfactory.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <string>

namespace {
ImagePtr load_image(const char* path)
{
    const ImageEntryPtr entry = std::make_shared<ImageEntry>();
    entry->path = path;
    return FormatFactory::self().load(entry);
}
} // anonymous namespace

#define TEST_IMAGE_LOAD(fmt)                                             \
    TEST(ImageLoadTest, fmt)                                             \
    {                                                                    \
        const ImagePtr image = load_image(TEST_DATA_DIR "/image." #fmt); \
        ASSERT_TRUE(image);                                              \
        EXPECT_NE(image->frames.size(), 0UL);                            \
    }

TEST_IMAGE_LOAD(bmp);
TEST_IMAGE_LOAD(dcm);
TEST_IMAGE_LOAD(ff);
TEST_IMAGE_LOAD(ico);
TEST_IMAGE_LOAD(pnm);
TEST_IMAGE_LOAD(qoi);
TEST_IMAGE_LOAD(tga);
TEST_IMAGE_LOAD(xbm);
TEST_IMAGE_LOAD(xpm);
#ifdef HAVE_LIBEXR
TEST_IMAGE_LOAD(exr);
#endif
#ifdef HAVE_LIBGIF
TEST_IMAGE_LOAD(gif);
#endif
#ifdef HAVE_LIBHEIF
TEST_IMAGE_LOAD(heif);
#endif
#ifdef HAVE_LIBAVIF
TEST_IMAGE_LOAD(avif);
#endif
#ifdef HAVE_LIBJPEG
TEST_IMAGE_LOAD(jpg);
#endif
#ifdef HAVE_LIBJP2
TEST_IMAGE_LOAD(jp2);
#endif
#ifdef HAVE_LIBJXL
TEST_IMAGE_LOAD(jxl);
#endif
#ifdef HAVE_LIBPNG
TEST_IMAGE_LOAD(png);
#endif
#ifdef HAVE_PSD
TEST_IMAGE_LOAD(psd);
#endif
#ifdef HAVE_LIBTIFF
TEST_IMAGE_LOAD(tiff);
#endif
#ifdef HAVE_LIBSIXEL
TEST_IMAGE_LOAD(six);
#endif
#ifdef HAVE_LIBWEBP
TEST_IMAGE_LOAD(webp);
#endif
#ifdef HAVE_LIBRSVG
TEST_IMAGE_LOAD(svg);
#endif
#ifdef HAVE_KRITA
TEST_IMAGE_LOAD(kra);
#endif

#if defined(HAVE_LIBJPEG) && defined(HAVE_LIBEXIV2)
TEST(ImageTest, Exif)
{
    const ImagePtr image = load_image(TEST_DATA_DIR "/exif.jpg");
    ASSERT_TRUE(image);
    EXPECT_EQ(image->meta["Exif.Image.Make"], "Google");
    EXPECT_EQ(image->meta["Exif.Image.Model"], "Pixel 7");
}
#endif

TEST(ImageTest, PnmMaxValue)
{
    // raw 12 bit PGM with two pixels: 2048 and 4095
    const std::string pnm("P5 2 1 4095\n\x08\x00\x0f\xff", 16);
    const ImageFormat::Data data = {
        .data = reinterpret_cast<const uint8_t*>(pnm.data()),
        .size = pnm.size(),
    };
    const ImagePtr image = FormatFactory::self().decode(data);
    ASSERT_TRUE(image);
    const Pixmap& pm = image->frames[0].pm;
    EXPECT_EQ(pm.at(0, 0).r, 128);
    EXPECT_EQ(pm.at(1, 0).r, 255);
}
