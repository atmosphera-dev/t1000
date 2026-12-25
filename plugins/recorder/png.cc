// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "png.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include "allocated.h"

namespace t1000::recorder {
namespace {

std::string HashParts(
    const std::function<void(const std::function<void(std::string_view)>&)>&
        give_parts) {
  const std::unique_ptr<AVSHA, decltype(&av_free)> sha(
      Allocated(av_sha_alloc()), av_free);
  av_sha_init(sha.get(), 256);
  give_parts([&sha](std::string_view part) {
    av_sha_update(sha.get(), reinterpret_cast<const uint8_t*>(part.data()),
                  part.size());
  });
  std::array<uint8_t, 32> digest{};
  av_sha_final(sha.get(), digest.data());
  constexpr char kHex[] = "0123456789abcdef";
  std::string text;
  for (const uint8_t byte : digest) {
    text += kHex[byte >> 4];
    text += kHex[byte & 15];
  }
  return text;
}

const uint8_t* RowOf(const Picture& picture, int y) {
  return picture.pixels.get() + static_cast<ptrdiff_t>(y) * picture.stride;
}

void CopyColors(const Picture& picture, AVFrame& frame) {
  for (int y = 0; y < picture.height; ++y) {
    const uint8_t* const from = RowOf(picture, y);
    uint8_t* const to =
        frame.data[0] + static_cast<ptrdiff_t>(y) * frame.linesize[0];
    for (int x = 0; x < picture.width; ++x) {
      to[x * 3] = from[x * 4 + 2];
      to[x * 3 + 1] = from[x * 4 + 1];
      to[x * 3 + 2] = from[x * 4];
    }
  }
}

}  // namespace

std::optional<std::string> EncodePng(const Picture& picture) {
  const AVCodec* const codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
  if (!codec || !IsUsable(picture)) {
    return std::nullopt;
  }
  AVCodecContext* encoder = Allocated(avcodec_alloc_context3(codec));
  AVFrame* frame = Allocated(av_frame_alloc());
  AVPacket* packet = Allocated(av_packet_alloc());
  frame->width = encoder->width = picture.width;
  frame->height = encoder->height = picture.height;
  encoder->pix_fmt = AV_PIX_FMT_RGB24;
  frame->format = AV_PIX_FMT_RGB24;
  encoder->time_base = {1, 1};
  encoder->thread_count = 1;
  std::optional<std::string> png;
  if (avcodec_open2(encoder, codec, nullptr) >= 0 &&
      av_frame_get_buffer(frame, 0) >= 0) {
    CopyColors(picture, *frame);
    if (avcodec_send_frame(encoder, frame) >= 0 &&
        avcodec_send_frame(encoder, nullptr) >= 0 &&
        avcodec_receive_packet(encoder, packet) >= 0) {
      png.emplace(reinterpret_cast<const char*>(packet->data), packet->size);
    }
  }
  av_packet_free(&packet);
  av_frame_free(&frame);
  avcodec_free_context(&encoder);
  return png;
}

std::string Hash(std::string_view bytes) {
  return HashParts([bytes](const auto& add) { add(bytes); });
}

std::string HashPixels(const Picture& picture) {
  return HashParts([&picture](const auto& add) {
    add(std::to_string(picture.width) + "x" + std::to_string(picture.height) +
        ":");
    std::string row(static_cast<size_t>(picture.width) * 4, '\0');
    for (int y = 0; y < picture.height; ++y) {
      std::memcpy(row.data(), RowOf(picture, y), row.size());
      for (size_t unused = 3; unused < row.size(); unused += 4) {
        row[unused] = 0;
      }
      add(row);
    }
  });
}

}  // namespace t1000::recorder
