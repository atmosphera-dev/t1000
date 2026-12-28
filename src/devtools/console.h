// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_CONSOLE_H_
#define T1000_DEVTOOLS_CONSOLE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "devtools/tools_event.h"

namespace t1000 {

// The most important one last.
enum class ConsoleLevel { kDebug, kInfo, kWarning, kError };

struct ConsoleMessage {
  uint64_t number = 0;  // Of the latest one, if there were several like this.
  int count = 1;
  ConsoleLevel level = ConsoleLevel::kInfo;
  std::string text;  // The start of a long one.
  // Where it came from. |line| and |column| are from 1; 0 if not known.
  std::string url;
  int line = 0;
  int column = 0;
};

struct ConsoleQuery {
  ConsoleLevel level = ConsoleLevel::kDebug;  // And more important ones.
  // Only what came after this number, also of the pages before. 0: everything
  // of the page that is there now.
  uint64_t after = 0;
  size_t most = 100;         // The newest ones.
  bool has_private = false;  // Also from under a blindfold.
};

struct ConsoleAnswer {
  std::vector<ConsoleMessage> messages;  // The oldest first.
  size_t left_out = 0;  // How many more there are, older than these.
  // The newest number that the asker may know of. Those of agents have no gaps
  // that tell of something private.
  uint64_t last = 0;
  uint64_t lost = 0;  // How many were lost since the page has loaded.
};

// What the pages of one tab have said in the console: with console.log() and
// the like, by errors that nobody caught, and by the browser itself. It hears
// this in the events of the developer tools, also what came before they were
// turned on.
class PageConsole {
 public:
  static constexpr size_t kMostMessages = 1000;  // As many private ones.
  static constexpr size_t kMostText = 2000;      // Bytes.

  // Whether there was a blindfold at this time, in milliseconds since 1970.
  // What pages say has a time of its own.
  using HadBlindfold = std::function<bool(double time_ms)>;
  explicit PageConsole(HadBlindfold had_blindfold);

  // The ID of the main frame, before anything else.
  void SetMainFrame(std::string frame) { main_frame_ = std::move(frame); }
  void Hear(const ToolsEvent& event);
  // The tools have dropped events, which may have been messages.
  void Lose(uint64_t count) { lost_ += count; }

  ConsoleAnswer Read(const ConsoleQuery& query) const;

  // |observer| is told at once of each message that is not private, also of
  // equal ones, with its time in milliseconds since 1970.
  using Observer = std::function<void(const ConsoleMessage&, double time_ms)>;
  void Observe(Observer observer) { observer_ = std::move(observer); }

 private:
  // What makes two messages the same. A page's own ones are kept apart.
  using Key = std::
      tuple<uint64_t, bool, ConsoleLevel, std::string, int, int, std::string>;

  struct Entry {
    ConsoleMessage message;      // With the number among all of them.
    uint64_t public_number = 0;  // Among those that are not private.
  };
  using Entries = std::map<Key, Entry>;

  // From |time_ms|, and told by |event|.
  void Add(ConsoleMessage message, double time_ms, const ToolsEvent& event);
  void DropOldest(bool is_private);
  void HearCall(const ToolsEvent& event);
  void HearError(const ToolsEvent& event);
  void HearEntry(const ToolsEvent& event);
  void StartPage();

  const HadBlindfold had_blindfold_;
  Observer observer_;
  std::string main_frame_;
  Entries entries_;
  size_t private_entries_ = 0;
  uint64_t last_ = 0;
  uint64_t last_public_ = 0;
  uint64_t page_ = 0;  // Grows with each page.
  uint64_t lost_ = 0;
  // The browser and the page both tell of a new page, on ways of their own.
  bool page_has_told_ = false;
  bool browser_has_told_ = false;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_CONSOLE_H_
