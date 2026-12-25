// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_WEBM_FILE_H_
#define T1000_RECORDER_WEBM_FILE_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "files.h"
#include "picture.h"
#include "sound.h"

struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;
struct AVStream;
struct SwrContext;
struct SwsContext;

namespace t1000::recorder {

struct WebmOptions {
  bool sound = false;  // Give the file a sound track.
  int speed = 8;       // Of the VP9 encoder: 0 to 8.
  int quality = 30;    // Constant, from 0 (best) to 63.
};

// One video file with VP9 and Opus, for pictures of one size. Times are from
// the start of the file. It is written in clusters of about a second, and what
// is written plays even if the rest never comes. All methods may take long; use
// it from one thread. Those that return a text return why it did not work; the
// file takes nothing more after that.
class WebmFile {
 public:
  using Problem = std::optional<std::string>;

  WebmFile();
  WebmFile(const WebmFile&) = delete;
  WebmFile& operator=(const WebmFile&) = delete;
  ~WebmFile();

  Problem Open(const std::string& path,
               int width,
               int height,
               const WebmOptions& options);

  // The picture must have the size of the file. Pictures must come in order;
  // one less than a millisecond after the last is moved that far.
  Problem AddPicture(int64_t time_us, const Picture& picture);

  // Shows the last picture again, so that the file lasts until then.
  Problem RepeatPicture(int64_t time_us);

  // Sound has to come in order too, but not in step with the pictures.
  Problem AddSound(int64_t time_us, const Sound& sound);

  // Writes everything given so far, except the last few milliseconds of sound.
  Problem Flush();

  // Writes the rest and the index players use for seeking.
  Problem Close();

 private:
  struct Free {
    void operator()(AVCodecContext* context) const;
    void operator()(AVFormatContext* context) const;
    void operator()(AVFrame* frame) const;
    void operator()(AVPacket* packet) const;
    void operator()(SwrContext* context) const;
    void operator()(SwsContext* context) const;
  };
  template <typename T>
  using Owned = std::unique_ptr<T, Free>;

  Problem OpenPictures(int width, int height, const WebmOptions& options);
  Problem OpenSound();
  Problem OpenFile();
  Problem EncodePicture(int64_t time_us);
  Problem EncodeSound(const std::vector<SoundCutter::Piece>& pieces);
  Problem Encode(AVCodecContext& encoder,
                 const AVStream& stream,
                 const AVFrame* frame);
  // Writes the packets that no earlier one can follow any more, or all.
  Problem WritePackets(bool all);
  Problem Check(int result, const char* action) const;

  std::string path_;
  OwnedFd fd_;
  Owned<AVFormatContext> file_;
  Owned<AVCodecContext> pictures_;
  Owned<AVCodecContext> sound_;
  AVStream* picture_stream_ = nullptr;
  AVStream* sound_stream_ = nullptr;
  Owned<SwsContext> colors_;
  Owned<SwrContext> channels_;
  int sound_channels_ = 0;  // What |channels_| was made for.
  // The converter reads a little past the end of what it is given, so it gets a
  // copy with some room there.
  Owned<AVFrame> copy_;
  Owned<AVFrame> picture_;
  std::optional<SoundCutter> cutter_;
  std::optional<int64_t> last_picture_ms_;
  int64_t last_key_ms_ = 0;
  // Encoded, but not written: the two encoders are not in step.
  std::multimap<int64_t, Owned<AVPacket>> packets_;
  int64_t newest_ms_ = 0;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_WEBM_FILE_H_
