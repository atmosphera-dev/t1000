// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/encode.h"

#include <png.h>
#include <turbojpeg.h>
#if T1000_WITH_WEBP
#include <webp/encode.h>
#endif

#include <algorithm>
#include <climits>
#include <cstddef>
#include <memory>

namespace t1000 {
namespace {

bool IsImage(const Image& image) {
  return image.width > 0 && image.height > 0 &&
         image.pixels.size() == size_t{4} * image.width * image.height;
}

PixelRows RowsOf(const Image& image) {
  return {image.pixels.data(), image.width, image.height,
          size_t{4} * image.width};
}

// Whether one sees nothing through any pixel.
bool IsOpaque(const PixelRows& rows) {
  for (int y = 0; y < rows.height; ++y) {
    const uint8_t* const row = rows.pixels + rows.stride * y;
    uint8_t all = 255;
    for (int x = 0; x < rows.width; ++x) {
      all &= row[size_t{4} * x + 3];
    }
    if (all != 255) {
      return false;
    }
  }
  return true;
}

// Blue, green and red of each pixel, on white, without space between the rows.
std::vector<uint8_t> FlattenOnWhite(const PixelRows& rows) {
  std::vector<uint8_t> colors(size_t{3} * rows.width * rows.height);
  uint8_t* to = colors.data();
  for (int y = 0; y < rows.height; ++y) {
    const uint8_t* from = rows.pixels + rows.stride * y;
    for (int x = 0; x < rows.width; ++x, from += 4, to += 3) {
      const int white = 255 - from[3];
      to[0] = static_cast<uint8_t>(std::min(from[0] + white, 255));
      to[1] = static_cast<uint8_t>(std::min(from[1] + white, 255));
      to[2] = static_cast<uint8_t>(std::min(from[2] + white, 255));
    }
  }
  return colors;
}

}  // namespace

std::vector<uint8_t> EncodePng(const Image& image) {
  if (!IsImage(image)) {
    return {};
  }
  png_image png{};
  png.version = PNG_IMAGE_VERSION;
  png.width = static_cast<png_uint_32>(image.width);
  png.height = static_cast<png_uint_32>(image.height);
  png.format = PNG_FORMAT_BGR;
  std::vector<uint8_t> file(PNG_IMAGE_PNG_SIZE_MAX(png));
  png_alloc_size_t size = file.size();
  const std::vector<uint8_t> colors = FlattenOnWhite(RowsOf(image));
  if (!png_image_write_to_memory(&png, file.data(), &size, 0, colors.data(),
                                 image.width * 3, nullptr)) {
    return {};
  }
  file.resize(size);
  return file;
}

std::vector<uint8_t> EncodeJpeg(const Image& image, int quality) {
  return IsImage(image) ? EncodeJpeg(RowsOf(image), quality)
                        : std::vector<uint8_t>();
}

std::vector<uint8_t> EncodeJpeg(const PixelRows& rows, int quality) {
  if (!rows.pixels || rows.width <= 0 || rows.height <= 0 ||
      rows.stride < size_t{4} * rows.width || rows.stride > INT_MAX) {
    return {};
  }
  const std::unique_ptr<void, decltype(&tjDestroy)> encoder(tjInitCompress(),
                                                            &tjDestroy);
  if (!encoder) {
    return {};
  }
  // The encoder knows how to leave out the alpha.
  const bool is_opaque = IsOpaque(rows);
  const std::vector<uint8_t> colors =
      is_opaque ? std::vector<uint8_t>() : FlattenOnWhite(rows);
  // Full color resolution, because pages are mostly text.
  constexpr int kSampling = TJSAMP_444;
  // For the worst case, a hundred times what most files need. Not cleared, so
  // only what is written costs memory and time.
  unsigned long size = tjBufSize(rows.width, rows.height, kSampling);
  const std::unique_ptr<uint8_t[]> file(new uint8_t[size]);
  uint8_t* memory = file.get();
  if (tjCompress2(
          encoder.get(), is_opaque ? rows.pixels : colors.data(), rows.width,
          is_opaque ? static_cast<int>(rows.stride) : rows.width * 3,
          rows.height, is_opaque ? TJPF_BGRX : TJPF_BGR, &memory, &size,
          kSampling, std::clamp(quality, 1, 100), TJFLAG_NOREALLOC) != 0) {
    return {};
  }
  return {file.get(), file.get() + size};
}

bool CanEncodeWebp() {
  return T1000_WITH_WEBP;
}

#if T1000_WITH_WEBP
std::vector<uint8_t> EncodeWebp(const Image& image, int quality) {
  WebPConfig config;
  WebPPicture picture;
  if (!IsImage(image) || image.width > WEBP_MAX_DIMENSION ||
      image.height > WEBP_MAX_DIMENSION ||
      !WebPConfigPreset(&config, WEBP_PRESET_DEFAULT,
                        static_cast<float>(std::clamp(quality, 1, 100))) ||
      !WebPPictureInit(&picture)) {
    return {};
  }
  config.method = 0;  // The fastest.
  picture.width = image.width;
  picture.height = image.height;
  WebPMemoryWriter writer;
  WebPMemoryWriterInit(&writer);
  picture.writer = WebPMemoryWrite;
  picture.custom_ptr = &writer;
  std::vector<uint8_t> file;
  if (WebPPictureImportBGR(&picture, FlattenOnWhite(RowsOf(image)).data(),
                           image.width * 3) &&
      WebPEncode(&config, &picture)) {
    file.assign(writer.mem, writer.mem + writer.size);
  }
  WebPPictureFree(&picture);
  WebPMemoryWriterClear(&writer);
  return file;
}
#else
std::vector<uint8_t> EncodeWebp(const Image&, int) {
  return {};
}
#endif

}  // namespace t1000
