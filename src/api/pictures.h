// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_PICTURES_H_
#define T1000_API_PICTURES_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "api/packet.h"
#include "commands/command.h"
#include "commands/json.h"
#include "core/task_queue.h"
#include "feed/tab_feed.h"
#include "session/shown_pictures.h"

namespace t1000 {

// Live pictures of a tab for one client, as docs/PUBLIC-API.md describes them.

enum class PictureFormat { kBgra, kJpeg, kWebp };

// What a connection can carry, its usual one first. |local| is the Unix socket.
std::vector<PictureFormat> PictureFormatsFor(bool local);

// The largest picture, in pixels. 0: no limit.
struct PictureLimits {
  int width = 0;
  int height = 0;

  bool operator==(const PictureLimits&) const = default;
};

struct PictureOptions {
  std::string tab;
  PictureFormat format = PictureFormat::kJpeg;
  PictureLimits limits = {};
  int rate = 30;                // The most in a second.
  bool tells_document = false;  // Only to people, see TabInfo.
};

// "max_width" and "max_height".
std::variant<PictureLimits, CommandError> ReadPictureLimits(
    const Json& parameters);

// The parameters of "pictures.subscribe".
std::variant<PictureOptions, CommandError> ReadPictureOptions(
    const Json& parameters,
    bool local);

const char* PictureFormatName(PictureFormat format);

struct PictureSize {
  // Of the picture, in pixels.
  int width = 0;
  int height = 0;
  // Of what the tab shows, in CSS pixels.
  int page_width = 0;
  int page_height = 0;

  bool operator==(const PictureSize&) const = default;
};

// What T1000 remembers of a picture that a client has.
struct SentPicture {
  PictureSize size;
  uint64_t document = 0;  // The page that it shows, see PictureInfo.

  bool operator==(const SentPicture&) const = default;
};

struct MadePicture {
  ApiMessage message;  // Null if it could not be made.
  SentPicture about;
};

// Takes its time, so not on the core thread.
MadePicture MakePicture(const FeedPicture& picture,
                        const PictureOptions& options,
                        bool local,
                        uint64_t subscription,
                        uint64_t number);

// Sends the pictures of one subscription. Each time the client has asked for
// one, it gets the newest there is, or else the next. Used on the core thread
// only.
class PictureStream : public std::enable_shared_from_this<PictureStream> {
 public:
  struct Host {
    // To the client.
    std::function<void(ApiMessage)> send;
    // The period (see Sharing) if the client may see the tab now, or nothing.
    std::function<std::optional<uint64_t>()> period;
    // Whether the client may have this picture, see ShownPictures.
    std::function<PictureAnswer(const FeedPicture& picture)> ask;
    // The client has a picture less to look at, or it has one more.
    std::function<bool()> has_room;
    std::function<void(uint64_t number, const SentPicture& picture)> sent;
    // The picture that was being made is not sent.
    std::function<void()> dropped;
    // The tab is gone. May destroy the stream.
    std::function<void()> ended;
  };

  PictureStream(std::shared_ptr<TaskQueue> core,
                std::shared_ptr<TaskQueue> background,
                std::shared_ptr<TabFeed> feed,
                const PictureOptions& options,
                bool local,
                uint64_t subscription,
                Host host);
  PictureStream(const PictureStream&) = delete;
  PictureStream& operator=(const PictureStream&) = delete;
  ~PictureStream();

  // As if the client had asked for the first one.
  void Start();
  void AskForNext();
  // For all pictures from now on, also instead of one that is being made. The
  // newest one counts as new again, as it may now look different.
  void SetLimits(const PictureLimits& limits);
  // Something that the host tells may have changed.
  void Continue();
  // Whether a picture is on its way that may be sent.
  bool IsMaking() const { return making_; }

 private:
  // From now on the newest picture there is counts as new again.
  void Follow();
  void ContinueIn(TaskQueue::Duration time);
  void End();
  void Make(FeedPicture picture, uint64_t period);
  // |limits| are those it was made for.
  void Made(const MadePicture& made,
            uint64_t period,
            const PictureLimits& limits);

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<TaskQueue> background_;
  const std::shared_ptr<TabFeed> feed_;
  PictureOptions options_;
  const bool local_;
  const uint64_t subscription_;
  const Host host_;
  std::optional<SubscriberId> subscriber_;
  uint64_t asked_ = 0;     // For so many that have not been sent.
  bool has_news_ = false;  // The feed may have something new.
  bool making_ = false;
  uint64_t last_number_ = 0;
  std::optional<PictureSize> last_size_;
  TaskQueue::TimePoint not_before_;
  std::optional<TaskQueue::TaskId> timer_;
};

}  // namespace t1000

#endif  // T1000_API_PICTURES_H_
