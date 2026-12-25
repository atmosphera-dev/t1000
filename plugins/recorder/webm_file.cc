// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "webm_file.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "allocated.h"

namespace t1000::recorder {
namespace {

constexpr AVRational kMilliseconds = {1, 1000};
constexpr AVRational kSamples = {1, kSoundRate};
constexpr int kClusterMs = 1000;
// Players can start at a key picture only, and they are big.
constexpr int64_t kKeyEveryMs = 10'000;
// How far the encoders and the two inputs may be apart.
constexpr int64_t kOutOfStepMs = 100;
constexpr int kFileBuffer = 64 * 1024;
constexpr int kEncoderThreads = 2;

// FFmpeg would print to standard error what the caller gets as text anyway.
void KeepFfmpegQuiet() {
  static std::once_flag once;
  std::call_once(once, [] { av_log_set_level(AV_LOG_QUIET); });
}

int64_t ToMs(int64_t us) {
  return av_rescale_q(us, AV_TIME_BASE_Q, kMilliseconds);
}

#if LIBAVFORMAT_VERSION_MAJOR >= 61
using WrittenByte = const uint8_t;
#else
using WrittenByte = uint8_t;
#endif

// |file| is an OwnedFd for these two.
int WriteFile(void* file, WrittenByte* bytes, int size) {
  const std::string_view text(reinterpret_cast<const char*>(bytes),
                              static_cast<size_t>(size));
  return WriteAll(static_cast<OwnedFd*>(file)->get(), text) ? size
                                                            : AVERROR(errno);
}

int64_t SeekFile(void* file, int64_t offset, int whence) {
  if (whence & AVSEEK_SIZE) {
    return AVERROR(ENOSYS);
  }
  const off_t position =
      lseek(static_cast<OwnedFd*>(file)->get(), offset, whence & ~AVSEEK_FORCE);
  return position < 0 ? AVERROR(errno) : position;
}

std::string DescribeProblem(const char* action,
                            const std::string& path,
                            int error) {
  std::array<char, AV_ERROR_MAX_STRING_SIZE> text{};
  av_strerror(error, text.data(), text.size());
  return "Cannot " + std::string(action) + " " + path + ": " + text.data() +
         ".";
}

// The first sample of every channel, one after the other.
std::vector<const uint8_t*> FindChannels(const Sound& sound) {
  std::vector<const uint8_t*> channels;
  const size_t size = sound.samples.size() / sound.channels;
  for (int i = 0; i < sound.channels; ++i) {
    channels.push_back(
        reinterpret_cast<const uint8_t*>(sound.samples.data() + size * i));
  }
  return channels;
}

}  // namespace

void WebmFile::Free::operator()(AVCodecContext* context) const {
  avcodec_free_context(&context);
}
void WebmFile::Free::operator()(AVFormatContext* context) const {
  if (context->pb) {
    av_freep(&context->pb->buffer);
    avio_context_free(&context->pb);
  }
  avformat_free_context(context);
}
void WebmFile::Free::operator()(AVFrame* frame) const {
  av_frame_free(&frame);
}
void WebmFile::Free::operator()(AVPacket* packet) const {
  av_packet_free(&packet);
}
void WebmFile::Free::operator()(SwrContext* context) const {
  swr_free(&context);
}
void WebmFile::Free::operator()(SwsContext* context) const {
  sws_freeContext(context);
}

WebmFile::WebmFile() = default;
WebmFile::~WebmFile() = default;

WebmFile::Problem WebmFile::Open(const std::string& path,
                                 int width,
                                 int height,
                                 const WebmOptions& options) {
  KeepFfmpegQuiet();
  path_ = path;
  AVFormatContext* file = nullptr;
  if (auto problem =
          Check(avformat_alloc_output_context2(&file, nullptr, "webm", nullptr),
                "write WebM to")) {
    return problem;
  }
  file_.reset(file);
  if (auto problem = OpenPictures(width, height, options)) {
    return problem;
  }
  if (options.sound) {
    if (auto problem = OpenSound()) {
      return problem;
    }
  }
  return OpenFile();
}

WebmFile::Problem WebmFile::AddPicture(int64_t time_us,
                                       const Picture& picture) {
  if (auto problem =
          Check(av_frame_make_writable(picture_.get()), "draw a picture for")) {
    return problem;
  }
  CopyPixels(picture, copy_->data[0], copy_->linesize[0]);
  sws_scale(colors_.get(), copy_->data, copy_->linesize, 0, copy_->height,
            picture_->data, picture_->linesize);
  return EncodePicture(time_us);
}

WebmFile::Problem WebmFile::RepeatPicture(int64_t time_us) {
  if (!last_picture_ms_ || ToMs(time_us) <= *last_picture_ms_) {
    return std::nullopt;
  }
  return EncodePicture(time_us);
}

WebmFile::Problem WebmFile::AddSound(int64_t time_us, const Sound& sound) {
  if (!sound_ || sound.channels <= 0 || sound.samples.empty()) {
    return std::nullopt;
  }
  if (sound.channels != sound_channels_) {
    AVChannelLayout from;
    av_channel_layout_default(&from, sound.channels);
    SwrContext* converter = nullptr;
    int result = swr_alloc_set_opts2(
        &converter, &sound_->ch_layout, AV_SAMPLE_FMT_FLT, kSoundRate, &from,
        AV_SAMPLE_FMT_FLTP, kSoundRate, 0, nullptr);
    channels_.reset(converter);
    if (result >= 0) {
      result = swr_init(converter);
    }
    if (auto problem = Check(result, "mix sound for")) {
      return problem;
    }
    sound_channels_ = sound.channels;
  }
  const int size = static_cast<int>(sound.samples.size()) / sound.channels;
  std::vector<float> stereo(static_cast<size_t>(size) * 2);
  uint8_t* out[] = {reinterpret_cast<uint8_t*>(stereo.data())};
  std::vector<const uint8_t*> in = FindChannels(sound);
  if (auto problem =
          Check(swr_convert(channels_.get(), out, size, in.data(), size),
                "mix sound for")) {
    return problem;
  }
  return EncodeSound(cutter_->Add(
      av_rescale_q(time_us, AV_TIME_BASE_Q, kSamples), std::move(stereo)));
}

WebmFile::Problem WebmFile::Flush() {
  if (auto problem = WritePackets(true)) {
    return problem;
  }
  return Check(av_write_frame(file_.get(), nullptr), "write");
}

WebmFile::Problem WebmFile::Close() {
  if (cutter_) {
    if (auto problem = EncodeSound(cutter_->End())) {
      return problem;
    }
  }
  if (auto problem = WritePackets(true)) {
    return problem;
  }
  if (auto problem = Check(av_write_trailer(file_.get()), "finish")) {
    return problem;
  }
  return Check(file_->pb->error, "finish");
}

WebmFile::Problem WebmFile::OpenPictures(int width,
                                         int height,
                                         const WebmOptions& options) {
  const AVCodec* const codec = avcodec_find_encoder_by_name("libvpx-vp9");
  if (!codec) {
    return "This system's FFmpeg cannot write VP9: it has no libvpx-vp9.";
  }
  pictures_.reset(Allocated(avcodec_alloc_context3(codec)));
  AVCodecContext& encoder = *pictures_;
  encoder.width = width;
  encoder.height = height;
  encoder.pix_fmt = AV_PIX_FMT_YUV420P;
  encoder.time_base = kMilliseconds;
  encoder.colorspace = AVCOL_SPC_BT709;
  encoder.color_primaries = AVCOL_PRI_BT709;
  encoder.color_trc = AVCOL_TRC_IEC61966_2_1;
  encoder.color_range = AVCOL_RANGE_MPEG;
  encoder.bit_rate = 0;  // Together with "crf": constant quality.
  encoder.gop_size = INT32_MAX;
  encoder.thread_count = kEncoderThreads;
  AVDictionary* settings = nullptr;
  av_dict_set(&settings, "deadline", "realtime", 0);
  av_dict_set_int(&settings, "cpu-used", options.speed, 0);
  av_dict_set_int(&settings, "crf", options.quality, 0);
  av_dict_set(&settings, "tune-content", "screen", 0);
  av_dict_set(&settings, "lag-in-frames", "0", 0);
  av_dict_set(&settings, "auto-alt-ref", "0", 0);
  av_dict_set(&settings, "row-mt", "1", 0);
  av_dict_set(&settings, "tile-columns", "1", 0);
  const int opened = avcodec_open2(&encoder, codec, &settings);
  av_dict_free(&settings);
  if (auto problem = Check(opened, "encode pictures for")) {
    return problem;
  }

  colors_.reset(sws_getContext(width, height, AV_PIX_FMT_BGR0, width, height,
                               encoder.pix_fmt, SWS_BILINEAR | SWS_ACCURATE_RND,
                               nullptr, nullptr, nullptr));
  if (!colors_) {
    return Check(AVERROR(EINVAL), "convert pictures for");
  }
  sws_setColorspaceDetails(colors_.get(), sws_getCoefficients(SWS_CS_DEFAULT),
                           1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16,
                           1 << 16);

  copy_.reset(Allocated(av_frame_alloc()));
  copy_->width = width;
  copy_->height = height;
  copy_->format = AV_PIX_FMT_BGR0;
  if (auto problem =
          Check(av_frame_get_buffer(copy_.get(), 0), "copy a picture for")) {
    return problem;
  }

  picture_.reset(Allocated(av_frame_alloc()));
  picture_->width = width;
  picture_->height = height;
  picture_->format = encoder.pix_fmt;
  picture_->colorspace = encoder.colorspace;
  picture_->color_primaries = encoder.color_primaries;
  picture_->color_trc = encoder.color_trc;
  picture_->color_range = encoder.color_range;
  return Check(av_frame_get_buffer(picture_.get(), 0), "draw a picture for");
}

WebmFile::Problem WebmFile::OpenSound() {
  const AVCodec* const codec = avcodec_find_encoder_by_name("libopus");
  if (!codec) {
    return "This system's FFmpeg cannot write Opus: it has no libopus.";
  }
  sound_.reset(Allocated(avcodec_alloc_context3(codec)));
  sound_->sample_rate = kSoundRate;
  sound_->sample_fmt = AV_SAMPLE_FMT_FLT;
  sound_->time_base = kSamples;
  sound_->bit_rate = 128'000;
  av_channel_layout_default(&sound_->ch_layout, 2);
  if (auto problem = Check(avcodec_open2(sound_.get(), codec, nullptr),
                           "encode sound for")) {
    return problem;
  }
  cutter_.emplace(sound_->initial_padding);
  return std::nullopt;
}

WebmFile::Problem WebmFile::OpenFile() {
  for (const auto& [encoder, stream] :
       {std::pair(pictures_.get(), &picture_stream_),
        std::pair(sound_.get(), &sound_stream_)}) {
    if (!encoder) {
      continue;
    }
    *stream = Allocated(avformat_new_stream(file_.get(), nullptr));
    (*stream)->time_base = kMilliseconds;
    if (auto problem =
            Check(avcodec_parameters_from_context((*stream)->codecpar, encoder),
                  "describe")) {
      return problem;
    }
  }

  fd_ = CreatePrivateFile(path_);
  if (!fd_) {
    return DescribeErrno("create", path_);
  }
  auto* const buffer = static_cast<uint8_t*>(Allocated(av_malloc(kFileBuffer)));
  file_->pb = Allocated(avio_alloc_context(buffer, kFileBuffer, 1, &fd_,
                                           nullptr, WriteFile, SeekFile));
  // A cluster goes to the file once it is complete, not when a buffer is full.
  file_->flags |= AVFMT_FLAG_FLUSH_PACKETS;
  // Times are right as they are.
  file_->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
  AVDictionary* settings = nullptr;
  av_dict_set_int(&settings, "cluster_time_limit", kClusterMs, 0);
  const int result = avformat_write_header(file_.get(), &settings);
  av_dict_free(&settings);
  return Check(result, "write");
}

WebmFile::Problem WebmFile::EncodePicture(int64_t time_us) {
  int64_t ms = std::max<int64_t>(0, ToMs(time_us));
  if (last_picture_ms_) {
    ms = std::max(ms, *last_picture_ms_ + 1);
  }
  const bool key = !last_picture_ms_ || ms - last_key_ms_ >= kKeyEveryMs;
  picture_->pts = ms;
  picture_->pict_type = key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  last_picture_ms_ = ms;
  if (key) {
    last_key_ms_ = ms;
  }
  return Encode(*pictures_, *picture_stream_, picture_.get());
}

WebmFile::Problem WebmFile::EncodeSound(
    const std::vector<SoundCutter::Piece>& pieces) {
  for (const SoundCutter::Piece& piece : pieces) {
    const Owned<AVFrame> frame(Allocated(av_frame_alloc()));
    frame->nb_samples = kSoundPiece;
    frame->format = sound_->sample_fmt;
    frame->sample_rate = kSoundRate;
    frame->pts = piece.time;
    av_channel_layout_copy(&frame->ch_layout, &sound_->ch_layout);
    if (auto problem =
            Check(av_frame_get_buffer(frame.get(), 0), "encode sound for")) {
      return problem;
    }
    std::memcpy(frame->data[0], piece.samples.data(),
                piece.samples.size() * sizeof(float));
    if (auto problem = Encode(*sound_, *sound_stream_, frame.get())) {
      return problem;
    }
  }
  return std::nullopt;
}

WebmFile::Problem WebmFile::Encode(AVCodecContext& encoder,
                                   const AVStream& stream,
                                   const AVFrame* frame) {
  if (auto problem = Check(avcodec_send_frame(&encoder, frame), "encode")) {
    return problem;
  }
  while (true) {
    Owned<AVPacket> packet(Allocated(av_packet_alloc()));
    const int result = avcodec_receive_packet(&encoder, packet.get());
    if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) {
      return WritePackets(false);
    }
    if (auto problem = Check(result, "encode")) {
      return problem;
    }
    av_packet_rescale_ts(packet.get(), encoder.time_base, stream.time_base);
    packet->stream_index = stream.index;
    const int64_t ms = packet->pts;
    newest_ms_ = std::max(newest_ms_, ms);
    packets_.emplace(ms, std::move(packet));
  }
}

WebmFile::Problem WebmFile::WritePackets(bool all) {
  while (!packets_.empty() &&
         (all || packets_.begin()->first < newest_ms_ - kOutOfStepMs)) {
    const Owned<AVPacket> packet = std::move(packets_.begin()->second);
    packets_.erase(packets_.begin());
    if (auto problem =
            Check(av_write_frame(file_.get(), packet.get()), "write")) {
      return problem;
    }
  }
  return std::nullopt;
}

WebmFile::Problem WebmFile::Check(int result, const char* action) const {
  if (result >= 0) {
    return std::nullopt;
  }
  return DescribeProblem(action, path_, result);
}

}  // namespace t1000::recorder
