// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_INBOX_H_
#define T1000_DEVTOOLS_INBOX_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "commands/json.h"
#include "engine/engine.h"

namespace t1000 {

// Reads JSON from a page. Its text may contain halves of characters, which JSON
// does not allow; they become U+FFFD.
std::optional<Json> ReadToolsJson(std::string_view text);

// Reads one message of the DevTools protocol, which is a JSON object.
std::optional<Json> ReadToolsMessage(std::string_view text);

// Keeps what a view's developer tools say until the core thread takes it. A
// busy page says more than anybody can read, so the oldest events are dropped
// when too much waits here. Answers to commands are always kept.
//
// The engine calls it on its own thread, which also reads the messages.
class ToolsInbox final : public EngineToolsReceiver {
 public:
  // |notify| says that there is something new to Take(), and is then not called
  // again before that has been taken. |most_bytes| may wait, and always the
  // latest message.
  ToolsInbox(std::function<void()> notify, size_t most_bytes);
  ToolsInbox(const ToolsInbox&) = delete;
  ToolsInbox& operator=(const ToolsInbox&) = delete;

  struct News {
    uint64_t lost = 0;  // Events dropped before the ones in |messages|.
    std::vector<Json> messages;
    bool ended = false;  // Nothing more will come.
  };
  News Take();

  // EngineToolsReceiver:
  void OnToolsMessage(std::string_view message) override;
  void OnToolsClosed() override;

 private:
  struct Waiting {
    Json message;
    size_t bytes;
  };

  void DropOldestEvents();  // Requires |mutex_|.
  static bool IsEvent(const Json& message);

  const std::function<void()> notify_;
  const size_t most_bytes_;
  std::mutex mutex_;
  // Everything below is guarded by |mutex_|.
  std::deque<Waiting> events_and_answers_;
  size_t bytes_ = 0;
  uint64_t lost_ = 0;
  bool notified_ = false;
  bool ended_ = false;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_INBOX_H_
