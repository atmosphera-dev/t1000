// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_CARDS_H_
#define T1000_ENGINE_CARDS_H_

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/engine.h"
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

// A private guest, not a SessionManager session. Its only page is ours. The
// factory starts a guest with the candidate card, without card selection.
class CardTrial {
 public:
  using StartSession = std::function<std::shared_ptr<EngineSession>(
      std::weak_ptr<EngineSessionEvents>)>;
  using Done = std::function<void(const std::string& error)>;
  static std::shared_ptr<CardTrial> Start(std::shared_ptr<TaskQueue> core,
                                          const StartSession& start,
                                          Done done);
  virtual ~CardTrial() = default;
  virtual void Cancel() = 0;
};

// The complete private page and the two expected stages of its animation.
std::string CardTrialPage();
// -1: unreadable; 0: wrong colors; 1 or 2: a correct animation stage.
int ReadCardTrialPicture(const PictureInfo& info, const PixelReader& read);

// Keeps the origin of a close: cleanup after FAILED must not turn an engine
// failure into an intentional end. Used for each real session, not the trial.
class CardSessionHealth {
 public:
  void EngineFailed() { failed_ = true; }
  void EndRequested() { intentional_ = intentional_ || !failed_; }
  // True only for the first successfully read picture.
  bool ReadPicture() { return !std::exchange(read_, true); }
  bool EndedEarly() const { return !read_ && !intentional_; }

 private:
  bool read_ = false;
  bool failed_ = false;
  bool intentional_ = false;
};

// Chooses the card for new sessions: the first on which one can draw and from
// which we can read. A card that does not work is not tried again. Used by one
// thread at a time.
class Cards : public std::enable_shared_from_this<Cards> {
 public:
  using Open = std::function<CardReader::Opened(const std::string& node)>;
  using Trial =
      std::function<std::shared_ptr<CardTrial>(std::shared_ptr<CardReader>,
                                               CardTrial::Done)>;

  // |tell| gets lines for people: at first what draws the pages, and then about
  // each card that turns out not to work.
  Cards(FoundCards found,
        Open open,
        std::function<void(const std::string&)> tell);
  Cards(const Cards&) = delete;
  Cards& operator=(const Cards&) = delete;
  ~Cards();

  // Starts at engine construction. Opening the reader costs the same as before;
  // the guest trial is posted and does not hold readiness.
  void StartTrials(std::shared_ptr<TaskQueue> core, Trial trial);
  void WhenReady(TaskQueue::Task ready);
  bool ready() const { return ready_; }
  // Only a card that has passed its trial. Null while it runs or with no card.
  std::shared_ptr<CardReader> Choose();
  // No session can draw on this one.
  void Refuse(const std::string& node, const std::string& reason);
  // A session's first picture was read, not merely offered.
  void HasReadPicture(const std::string& node);
  // A session with it has ended before its first read picture, for the |reason|
  // that Alloy gives. If a card does not work, Alloy draws on the CPU instead,
  // so most of the time this is about something else. The card is refused if it
  // may be the reason, twice in a row.
  void HasEndedEarly(const std::string& node, const std::string& reason);

  // Why there is none, once Choose() has returned null.
  const std::string& why_none() const { return found_.why_none; }

 private:
  void TryNext();
  void TrialEnded(const std::string& node, const std::string& error);
  void TellReady();

  FoundCards found_;
  const Open open_;
  const std::function<void(const std::string&)> tell_;
  std::shared_ptr<CardReader> reader_;  // Of the first one, or null.
  std::shared_ptr<CardReader> candidate_;
  std::shared_ptr<TaskQueue> core_;
  Trial start_trial_;
  std::shared_ptr<CardTrial> trial_;
  std::vector<TaskQueue::Task> waiting_;
  bool ready_ = false;
  std::string suspected_;  // The node with which a session has just failed.
};

}  // namespace t1000

#endif  // T1000_ENGINE_CARDS_H_
