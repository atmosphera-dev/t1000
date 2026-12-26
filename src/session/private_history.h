// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_PRIVATE_HISTORY_H_
#define T1000_SESSION_PRIVATE_HISTORY_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include "commands/json.h"
#include "devtools/channel.h"

namespace t1000 {

// The browser keeps the pages that a tab showed under a blindfold in the tab's
// history. Not only agents could go back to them, but also the page itself. So
// if the history has changed when the blindfold ends, all of it is cleared but
// the page that is there. Without an answer from the browser it counts as
// private.
//
// Used on the core thread only.
class PrivateHistory final
    : public std::enable_shared_from_this<PrivateHistory> {
 public:
  using Done = std::function<void()>;

  // What is known of the time under the blindfold.
  enum class Stage {
    kBehind,   // The browser may have more to tell of it.
    kLoading,  // Something still loads. The page that is there may be private
               // and gets into the history when the next one comes.
    kOver,
  };

  static std::shared_ptr<PrivateHistory> Create();
  PrivateHistory(const PrivateHistory&) = delete;
  PrivateHistory& operator=(const PrivateHistory&) = delete;

  // A blindfold begins.
  void Begin(const std::shared_ptr<ToolsChannel>& tools);
  // The tab went somewhere under it, or was opened under it. The browser does
  // not tell every such step, so Clear() also compares.
  void Change();
  // The tab has no page, and never had one.
  void Forget();

  // Whether there may be something private in it: from Begin() or Change()
  // until Clear() has worked.
  bool is_private() const { return is_private_; }

  // Clears the history if it has changed, and calls |done| when it is not
  // private any more. If that does not work, or it is too early for it, or a
  // newer call replaces this one, |done| is not called: try again.
  void Clear(const std::shared_ptr<ToolsChannel>& tools,
             Stage stage,
             Done done);

 private:
  PrivateHistory() = default;

  bool is_private_ = false;
  bool has_changed_ = false;
  std::optional<Json> before_;  // See StepsIn(). Nothing: not known.
  uint64_t blindfolds_ = 0;     // Grows whenever |before_| is over.
  uint64_t last_try_ = 0;       // Only the answer to the last one counts.
};

// What tells one history from another, out of the answer to
// Page.getNavigationHistory: where the tab is in it, and the number and address
// of each entry. Nothing if the answer has no history.
std::optional<Json> StepsIn(const ToolsAnswer& answer);

// Whether nobody can go anywhere from there.
bool HasOnePageAtMost(const Json& steps);

}  // namespace t1000

#endif  // T1000_SESSION_PRIVATE_HISTORY_H_
