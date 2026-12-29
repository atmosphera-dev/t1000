// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "listening_keeper.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace t1000::recorder {
namespace {

// The browser answers much sooner, but T1000 gathers news for a moment.
constexpr int64_t kAnswerUs = 1'000'000;

std::string Seconds(int64_t us) {
  return ToText(Json(std::round(static_cast<double>(us) / 1000) / 1000)) + " s";
}

}  // namespace

void ListeningKeeper::Follow(const std::string& tab, int64_t time_us) {
  Tab followed;
  followed.since_us = time_us;
  tabs_.try_emplace(tab, followed);
}

void ListeningKeeper::HasPage(const std::string& name, int64_t time_us) {
  const auto found = tabs_.find(name);
  if (found != tabs_.end() && !found->second.has_page) {
    found->second.has_page = true;
    found->second.since_us = std::max(time_us, found->second.since_us);
  }
}

void ListeningKeeper::Set(const std::string& name, int64_t time_us, bool on) {
  const auto found = tabs_.find(name);
  if (found == tabs_.end() || (found->second.closed_us && !on)) {
    return;
  }
  Tab& tab = found->second;
  // The first answer is for all the time until now.
  time_us = tab.is_on ? std::max(time_us, tab.since_us) : tab.since_us;
  time_us = std::min(time_us, tab.closed_us.value_or(time_us));
  tab.is_on = on;
  if (paused_us_ && time_us >= *paused_us_) {
    return;  // Resume() tells it.
  }
  // It may arrive only after the break in which it happened.
  Tell(name, tab,
       time_us >= last_paused_us_ ? std::max(time_us, last_resumed_us_)
                                  : time_us);
}

int64_t ListeningKeeper::OutsideBreaks(int64_t time_us) const {
  if (paused_us_ && time_us >= *paused_us_) {
    return *paused_us_ - 1;
  }
  return time_us >= last_paused_us_ && time_us < last_resumed_us_
             ? last_paused_us_ - 1
             : time_us;
}

void ListeningKeeper::Close(const std::string& tab, int64_t time_us) {
  if (const auto found = tabs_.find(tab); found != tabs_.end()) {
    found->second.closed_us = OutsideBreaks(time_us);
  }
}

void ListeningKeeper::End(const std::string& name, int64_t time_us) {
  const auto found = tabs_.find(name);
  if (found == tabs_.end()) {
    return;
  }
  Tab& tab = found->second;
  int64_t end_us =
      OutsideBreaks(std::min(time_us, tab.closed_us.value_or(time_us)));
  if (!tab.is_on && tab.has_page && tab.since_us < end_us) {
    TellOff(name, tab, tab.since_us);
  }
  if (tab.gap_us) {
    end_us = std::max(end_us, *tab.gap_us);
    write_(end_us, {{"tab", name}, {"ended", true}});
    EndGap(name, tab, end_us);
  }
  tabs_.erase(found);
}

void ListeningKeeper::CheckAnswers(int64_t now_us) {
  for (auto& [name, tab] : tabs_) {
    if (!tab.is_on && tab.has_page && !paused_us_ &&
        now_us - tab.since_us > kAnswerUs) {
      TellOff(name, tab, tab.since_us);
    }
  }
}

void ListeningKeeper::Pause(int64_t time_us) {
  if (!paused_us_) {
    paused_us_ = time_us;
  }
}

void ListeningKeeper::Resume(int64_t time_us) {
  if (!paused_us_) {
    return;
  }
  last_paused_us_ = *std::exchange(paused_us_, std::nullopt);
  last_resumed_us_ = time_us;
  for (auto& [name, tab] : tabs_) {
    if (tab.is_on) {
      Tell(name, tab, time_us);
    } else if (tab.since_us >= last_paused_us_) {
      tab.since_us = time_us;
    }
  }
}

std::vector<Gap> ListeningKeeper::Finish(int64_t time_us) {
  while (!tabs_.empty()) {
    End(std::string(tabs_.begin()->first), time_us);
  }
  std::stable_sort(gaps_.begin(), gaps_.end(), [](const Gap& a, const Gap& b) {
    return a.from_us < b.from_us;
  });
  return std::exchange(gaps_, {});
}

void ListeningKeeper::Tell(const std::string& name, Tab& tab, int64_t time_us) {
  if (!*tab.is_on) {
    TellOff(name, tab, time_us);
  } else if (tab.gap_us) {
    write_(time_us, {{"tab", name}, {"on", true}});
    EndGap(name, tab, time_us);
  }
}

void ListeningKeeper::TellOff(const std::string& name,
                              Tab& tab,
                              int64_t time_us) {
  if (!tab.gap_us) {
    tab.gap_us = time_us;
    write_(time_us, {{"tab", name}, {"on", false}});
  }
}

void ListeningKeeper::EndGap(const std::string& name,
                             Tab& tab,
                             int64_t time_us) {
  const int64_t from_us = *std::exchange(tab.gap_us, std::nullopt);
  if (from_us < time_us) {
    gaps_.push_back({name, from_us, time_us});
  }
}

std::string DescribeGap(const Gap& gap, int64_t start_us) {
  return "T1000 did not hear tab " + gap.tab + " from " +
         Seconds(gap.from_us - start_us) +
         (gap.to_us ? " to " + Seconds(*gap.to_us - start_us) : " on");
}

}  // namespace t1000::recorder
