// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "read_video.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

namespace t1000::recorder {
namespace {

struct Closer {
  void operator()(AVFormatContext* file) const { avformat_close_input(&file); }
  void operator()(AVCodecContext* context) const {
    avcodec_free_context(&context);
  }
  void operator()(AVFrame* frame) const { av_frame_free(&frame); }
  void operator()(AVPacket* packet) const { av_packet_free(&packet); }
  void operator()(SwsContext* context) const { sws_freeContext(context); }
};
template <typename T>
using Owned = std::unique_ptr<T, Closer>;

// What the file says it is. FFmpeg reads WebM and Matroska alike.
std::string ReadDocType(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::string head(64, '\0');
  file.read(head.data(), static_cast<std::streamsize>(head.size()));
  for (const char* type : {"webm", "matroska"}) {
    if (head.find(type) != std::string::npos) {
      return type;
    }
  }
  return "";
}

ReadPicture ToPicture(const AVFrame& frame, int64_t ms) {
  ReadPicture picture{ms, frame.width, frame.height, {}};
  picture.bgra.resize(static_cast<size_t>(frame.width) * frame.height * 4);
  const Owned<SwsContext> colors(sws_getContext(
      frame.width, frame.height, static_cast<AVPixelFormat>(frame.format),
      frame.width, frame.height, AV_PIX_FMT_BGR0,
      SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr));
  // As the file says it is coded.
  sws_setColorspaceDetails(colors.get(), sws_getCoefficients(frame.colorspace),
                           frame.color_range == AVCOL_RANGE_JPEG,
                           sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16,
                           1 << 16);
  // The converter writes a little past the end of a row, for which a frame of
  // FFmpeg has room.
  const Owned<AVFrame> out(av_frame_alloc());
  out->width = frame.width;
  out->height = frame.height;
  out->format = AV_PIX_FMT_BGR0;
  av_frame_get_buffer(out.get(), 0);
  sws_scale(colors.get(), frame.data, frame.linesize, 0, frame.height,
            out->data, out->linesize);
  const size_t row = static_cast<size_t>(frame.width) * 4;
  for (int y = 0; y < frame.height; ++y) {
    std::memcpy(picture.bgra.data() + y * row,
                out->data[0] + static_cast<ptrdiff_t>(y) * out->linesize[0],
                row);
  }
  return picture;
}

ReadSound ToSound(const AVFrame& frame, int64_t ms) {
  const auto* const* data =
      reinterpret_cast<float* const*>(frame.extended_data);
  return {ms, std::vector<float>(data[0], data[0] + frame.nb_samples),
          std::vector<float>(data[1], data[1] + frame.nb_samples)};
}

void Decode(AVCodecContext& decoder, const AVPacket* packet, ReadVideo& video) {
  if (avcodec_send_packet(&decoder, packet) < 0) {
    return;
  }
  const Owned<AVFrame> frame(av_frame_alloc());
  while (avcodec_receive_frame(&decoder, frame.get()) >= 0) {
    if (decoder.codec_type == AVMEDIA_TYPE_VIDEO) {
      video.pictures.push_back(ToPicture(*frame, frame->pts));
    } else {
      video.sounds.push_back(ToSound(*frame, frame->pts));
    }
  }
}

}  // namespace

uint32_t ReadPicture::ColorAt(int x, int y) const {
  const uint8_t* const pixel = &bgra[(static_cast<size_t>(y) * width + x) * 4];
  return pixel[2] << 16 | pixel[1] << 8 | pixel[0];
}

std::vector<int64_t> ReadVideo::Times() const {
  std::vector<int64_t> times;
  for (const ReadPicture& picture : pictures) {
    times.push_back(picture.ms);
  }
  return times;
}

double ReadVideo::FindSoundMs(float level) const {
  for (const ReadSound& sound : sounds) {
    for (size_t i = 0; i < sound.left.size(); ++i) {
      if (std::fabs(sound.left[i]) > level) {
        return static_cast<double>(sound.ms) + static_cast<double>(i) / 48;
      }
    }
  }
  return -1;
}

ReadVideo ReadVideoFile(const std::string& path) {
  ReadVideo video;
  video.format = ReadDocType(path);
  AVFormatContext* opened = nullptr;
  if (avformat_open_input(&opened, path.c_str(), nullptr, nullptr) < 0) {
    return video;
  }
  const Owned<AVFormatContext> file(opened);
  if (avformat_find_stream_info(file.get(), nullptr) < 0) {
    return video;
  }
  video.opened = true;
  if (file->duration != AV_NOPTS_VALUE &&
      file->duration_estimation_method != AVFMT_DURATION_FROM_BITRATE) {
    video.duration_ms = file->duration / 1000;
  }
  std::map<int, Owned<AVCodecContext>> decoders;
  for (unsigned i = 0; i < file->nb_streams; ++i) {
    const AVStream& stream = *file->streams[i];
    video.codecs.push_back(avcodec_get_name(stream.codecpar->codec_id));
    const AVCodec* const codec =
        avcodec_find_decoder(stream.codecpar->codec_id);
    Owned<AVCodecContext> decoder(avcodec_alloc_context3(codec));
    avcodec_parameters_to_context(decoder.get(), stream.codecpar);
    decoder->pkt_timebase = stream.time_base;
    decoder->thread_count = 1;
    if (avcodec_open2(decoder.get(), codec, nullptr) >= 0) {
      decoders[static_cast<int>(i)] = std::move(decoder);
    }
  }
  const Owned<AVPacket> packet(av_packet_alloc());
  while (av_read_frame(file.get(), packet.get()) >= 0) {
    video.packets.push_back(packet->pts);
    if (const auto decoder = decoders.find(packet->stream_index);
        decoder != decoders.end()) {
      Decode(*decoder->second, packet.get(), video);
    }
    av_packet_unref(packet.get());
  }
  for (const auto& [stream, decoder] : decoders) {
    Decode(*decoder, nullptr, video);
  }
  return video;
}

}  // namespace t1000::recorder
