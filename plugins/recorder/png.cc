// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "png.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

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

// Frees what FFmpeg has allocated, however its user ends.
struct Free {
  void operator()(AVCodecContext* context) const {
    avcodec_free_context(&context);
  }
  void operator()(AVFrame* frame) const { av_frame_free(&frame); }
  void operator()(AVPacket* packet) const { av_packet_free(&packet); }
};
template <typename T>
using Owned = std::unique_ptr<T, Free>;

// |row| of |picture| as it is seen.
void CopyRow(const Picture& picture, int row, std::vector<uint8_t>& to) {
  Picture one = picture;
  one.pixels = {
      picture.pixels,
      picture.pixels.get() + static_cast<ptrdiff_t>(row) * picture.stride};
  one.height = 1;
  to.resize(static_cast<size_t>(picture.width) * 4);
  CopyPixels(one, to.data(), picture.width * 4);
}

void CopyColors(const Picture& picture, AVFrame& frame) {
  std::vector<uint8_t> from;
  for (int y = 0; y < picture.height; ++y) {
    CopyRow(picture, y, from);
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
  const Owned<AVCodecContext> encoder(Allocated(avcodec_alloc_context3(codec)));
  const Owned<AVFrame> frame(Allocated(av_frame_alloc()));
  const Owned<AVPacket> packet(Allocated(av_packet_alloc()));
  frame->width = encoder->width = picture.width;
  frame->height = encoder->height = picture.height;
  encoder->pix_fmt = AV_PIX_FMT_RGB24;
  frame->format = AV_PIX_FMT_RGB24;
  encoder->time_base = {1, 1};
  encoder->thread_count = 1;
  std::optional<std::string> png;
  if (avcodec_open2(encoder.get(), codec, nullptr) >= 0 &&
      av_frame_get_buffer(frame.get(), 0) >= 0) {
    CopyColors(picture, *frame);
    if (avcodec_send_frame(encoder.get(), frame.get()) >= 0 &&
        avcodec_send_frame(encoder.get(), nullptr) >= 0 &&
        avcodec_receive_packet(encoder.get(), packet.get()) >= 0) {
      png.emplace(reinterpret_cast<const char*>(packet->data), packet->size);
    }
  }
  return png;
}

std::string Hash(std::string_view bytes) {
  return HashParts([bytes](const auto& add) { add(bytes); });
}

std::string HashPixels(const Picture& picture) {
  return HashParts([&picture](const auto& add) {
    add(std::to_string(picture.width) + "x" + std::to_string(picture.height) +
        ":");
    std::vector<uint8_t> row;
    for (int y = 0; y < picture.height; ++y) {
      CopyRow(picture, y, row);
      add({reinterpret_cast<const char*>(row.data()), row.size()});
    }
  });
}

}  // namespace t1000::recorder
