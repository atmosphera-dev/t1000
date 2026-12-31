// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_SOUND_H_
#define T1000_API_SOUND_H_

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>

#include "api/packet.h"
#include "commands/command.h"
#include "commands/json.h"
#include "core/task_queue.h"
#include "feed/tab_feed.h"

namespace t1000 {

// Live sound of a tab for one client, as docs/PUBLIC-API.md describes it.

// The tab in the parameters of "sound.subscribe".
std::variant<std::string, CommandError> ReadSoundTab(const Json& parameters);

// 16-bit numbers, the low byte first, one for each channel and then the next
// ones. Empty if there is nothing to hear.
std::string SoundSamples(const Sound& sound);

// Sends the sound of one subscription as it comes. On the WebSocket, some
// pieces go together: browsers take much longer for a message than for what is
// in it. Of what a slow client does not take, only the newest is kept. Used on
// the core thread only.
class SoundStream : public std::enable_shared_from_this<SoundStream> {
 public:
  struct Host {
    // To the client. Whoever gets a message lets go of it once it has left.
    std::function<void(ApiMessage)> send;
    // Whether the client may have this sound now.
    std::function<bool(const SoundInfo& sound)> may_hear;
    // The tab is gone. May destroy the stream.
    std::function<void()> ended;
  };

  SoundStream(std::shared_ptr<TaskQueue> core,
              std::shared_ptr<TabFeed> feed,
              bool local,
              uint64_t subscription,
              Host host);
  SoundStream(const SoundStream&) = delete;
  SoundStream& operator=(const SoundStream&) = delete;
  ~SoundStream();

  void Start();

 private:
  using Time = std::chrono::microseconds;
  struct Piece {
    SoundInfo info;
    std::string samples;
  };

  static Time LengthOf(const SoundInfo& info);
  // Whether |next| goes on where |piece| ends.
  static bool GoesOn(const Piece& piece, const Piece& next);
  void Add(Piece piece);
  void Collect(Piece piece);
  // No more goes together with what was collected.
  void FinishCollecting();
  void Keep(Piece piece);
  void End();
  // Sends as much as may be on its way.
  void SendSome();
  void SendFirst();
  ApiMessage Pack(const Piece& piece);
  // Tells when the client has it, or never will.
  ApiMessage Follow(ApiPacket packet, Time length);

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<TabFeed> feed_;
  const bool local_;
  const uint64_t subscription_;
  const Host host_;
  std::optional<SubscriberId> listener_;
  std::optional<Piece> collected_;
  std::optional<TaskQueue::TaskId> timer_;  // While there is |collected_|.
  std::deque<Piece> waiting_;
  Time waiting_length_{0};
  Time on_its_way_{0};
  uint64_t last_number_ = 0;
  // Samples in each channel that went from the front of |waiting_|, since the
  // last piece that was sent.
  uint64_t missing_ = 0;
};

}  // namespace t1000

#endif  // T1000_API_SOUND_H_
