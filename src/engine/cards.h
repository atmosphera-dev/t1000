// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_CARDS_H_
#define T1000_ENGINE_CARDS_H_

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "graphics/card_reader.h"

namespace t1000 {

// What the configuration says of graphics cards.
struct CardsConfig {
  bool enabled = true;
  // Of the only one to use, or a link to it like those in /dev/dri/by-path.
  // "": any.
  std::filesystem::path node = {};
};

// The render nodes of the cards that sessions may draw on, the best first. If
// there are none, |why_none| says why.
struct FoundCards {
  std::vector<std::string> nodes;
  std::string why_none;
};

// |directory| is where Linux has them, like "/dev/dri". Alloy takes no others.
FoundCards FindCards(const CardsConfig& config,
                     const std::filesystem::path& directory);

// Why a session does not draw on the card that it was given, from the |limits|
// of its protection, where Alloy says it.
std::string ReasonAgainstCard(const std::string& limits);

// Chooses the card for new sessions: the first on which one can draw and from
// which we can read. A card that does not work is not tried again. Used by one
// thread at a time.
class Cards {
 public:
  using Open = std::function<CardReader::Opened(const std::string& node)>;

  // |tell| gets lines for people: at first what draws the pages, and then about
  // each card that turns out not to work.
  Cards(FoundCards found,
        Open open,
        std::function<void(const std::string&)> tell);
  Cards(const Cards&) = delete;
  Cards& operator=(const Cards&) = delete;

  // The first of those that are left. The first call for each takes its time.
  // Null if there is none.
  std::shared_ptr<CardReader> Choose();
  // No session can draw on this one.
  void Refuse(const std::string& node, const std::string& reason);
  // A session draws on it.
  void HasStarted(const std::string& node);
  // A session with it has ended before it had started, for the |reason| that
  // Alloy gives. If a card does not work, Alloy draws on the CPU instead, so
  // most of the time this is about something else. The card is refused if it
  // may be the reason, twice in a row.
  void HasEndedEarly(const std::string& node, const std::string& reason);

  // Why there is none, once Choose() has returned null.
  const std::string& why_none() const { return found_.why_none; }

 private:
  FoundCards found_;
  const Open open_;
  const std::function<void(const std::string&)> tell_;
  std::shared_ptr<CardReader> reader_;  // Of the first one, or null.
  std::string suspected_;  // The node with which a session has just failed.
};

}  // namespace t1000

#endif  // T1000_ENGINE_CARDS_H_
