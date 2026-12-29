// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_LISTENING_KEEPER_H_
#define T1000_RECORDER_LISTENING_KEEPER_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "index.h"
#include "step_log.h"

namespace t1000::recorder {

// Writes down when T1000 does not hear what the pages in a tab say and load.
// Without that, such a page would look like one that is silent.
//
// Not for several threads at a time.
class ListeningKeeper {
 public:
  // Puts {"tab", "on"} or {"tab", "ended"} into the history.
  using Write = std::function<void(int64_t time_us, Json entry)>;

  explicit ListeningKeeper(Write write) : write_(std::move(write)) {}

  // Somebody has asked T1000 to listen to a tab. Until the answer nobody knows
  // whether it does.
  void Follow(const std::string& tab, int64_t time_us);
  // The tab has a page. In one that has just been opened there is nothing to
  // hear, and the browser does not answer before that.
  void HasPage(const std::string& tab, int64_t time_us);
  // The answer, which is for all the time since Follow(), and any later change.
  void Set(const std::string& tab, int64_t time_us, bool on);
  // The tab has closed. That it is not heard any more is no news.
  void Close(const std::string& tab, int64_t time_us);
  // Nothing more comes of this tab.
  void End(const std::string& tab, int64_t time_us);

  // Tells of those that have waited too long for an answer.
  void CheckAnswers(int64_t now_us);

  // What changes in between is told at the end of it.
  void Pause(int64_t time_us);
  void Resume(int64_t time_us);

  // Ends all tabs. All times in which one was not heard.
  std::vector<Gap> Finish(int64_t time_us);

 private:
  struct Tab {
    // When it was followed, or got its first page after that.
    int64_t since_us = 0;
    bool has_page = false;
    std::optional<bool> is_on;  // Nothing until the answer.
    std::optional<int64_t> closed_us;
    std::optional<int64_t> gap_us;  // Told that it is not heard since then.
  };

  // The latest time until |time_us| for which the history has room: it has none
  // for a break.
  int64_t OutsideBreaks(int64_t time_us) const;
  void Tell(const std::string& name, Tab& tab, int64_t time_us);
  void TellOff(const std::string& name, Tab& tab, int64_t time_us);
  void EndGap(const std::string& name, Tab& tab, int64_t time_us);

  const Write write_;
  std::map<std::string, Tab> tabs_;
  std::vector<Gap> gaps_;  // Those that are over.
  std::optional<int64_t> paused_us_;
  int64_t last_paused_us_ = 0;
  int64_t last_resumed_us_ = 0;
};

// For people and agents: "T1000 did not hear tab t-1 from 1.5 s to 3 s".
std::string DescribeGap(const Gap& gap, int64_t start_us);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_LISTENING_KEEPER_H_
