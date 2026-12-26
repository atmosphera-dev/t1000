// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/encode.h"

#include <png.h>
#include <turbojpeg.h>
#if T1000_WITH_WEBP
#include <webp/encode.h>
#endif

#include <algorithm>
#include <cstddef>
#include <memory>

namespace t1000 {
namespace {

bool IsImage(const Image& image) {
  return image.width > 0 && image.height > 0 &&
         image.pixels.size() == size_t{4} * image.width * image.height;
}

// Blue, green and red of each pixel, on white.
std::vector<uint8_t> FlattenOnWhite(const Image& image) {
  const size_t count = image.pixels.size() / 4;
  std::vector<uint8_t> colors(count * 3);
  const uint8_t* from = image.pixels.data();
  uint8_t* to = colors.data();
  for (size_t i = 0; i < count; ++i, from += 4, to += 3) {
    const int white = 255 - from[3];
    to[0] = static_cast<uint8_t>(std::min(from[0] + white, 255));
    to[1] = static_cast<uint8_t>(std::min(from[1] + white, 255));
    to[2] = static_cast<uint8_t>(std::min(from[2] + white, 255));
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
  const std::vector<uint8_t> colors = FlattenOnWhite(image);
  if (!png_image_write_to_memory(&png, file.data(), &size, 0, colors.data(),
                                 image.width * 3, nullptr)) {
    return {};
  }
  file.resize(size);
  return file;
}

std::vector<uint8_t> EncodeJpeg(const Image& image, int quality) {
  if (!IsImage(image)) {
    return {};
  }
  const std::unique_ptr<void, decltype(&tjDestroy)> encoder(tjInitCompress(),
                                                            &tjDestroy);
  // Full color resolution, because pages are mostly text.
  constexpr int kSampling = TJSAMP_444;
  std::vector<uint8_t> file(tjBufSize(image.width, image.height, kSampling));
  uint8_t* memory = file.data();
  unsigned long size = file.size();
  const std::vector<uint8_t> colors = FlattenOnWhite(image);
  if (!encoder ||
      tjCompress2(encoder.get(), colors.data(), image.width, image.width * 3,
                  image.height, TJPF_BGR, &memory, &size, kSampling,
                  std::clamp(quality, 1, 100), TJFLAG_NOREALLOC) != 0) {
    return {};
  }
  file.resize(size);
  return file;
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
  if (WebPPictureImportBGR(&picture, FlattenOnWhite(image).data(),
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
