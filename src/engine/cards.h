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
  std::filesystem::path node = {};  // Of the only one to use. "": any.
};

// The render nodes of the cards that sessions may draw on, the best first. If
// there are none, |why_none| says why.
struct FoundCards {
  std::vector<std::string> nodes;
  std::string why_none;
};

// |directory| is where Linux has them, like "/dev/dri".
FoundCards FindCards(const CardsConfig& config,
                     const std::filesystem::path& directory);

// Chooses the card for new sessions: the first on which one can draw and from
// which we can read. A card that has failed once is not tried again, so only
// one session pays for that. Used by one thread at a time.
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

  // Why there is none, once Choose() has returned null.
  const std::string& why_none() const { return found_.why_none; }

 private:
  FoundCards found_;
  const Open open_;
  const std::function<void(const std::string&)> tell_;
  std::shared_ptr<CardReader> reader_;  // Of the first one, or null.
};

}  // namespace t1000

#endif  // T1000_ENGINE_CARDS_H_
