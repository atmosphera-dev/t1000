// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/scroll_page.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "commands/acting.h"
#include "input/tab_input.h"

namespace t1000 {
namespace {

// A page can grow as fast as it is scrolled.
constexpr int kMostRounds = 20;

// Finds what the wheel moves at [x, y] in that direction: the innermost box
// that has room there. Returns its size and its room, or null if that is in a
// frame of another site, where nobody can look.
// It is kept under the name |slot|, for kHowFar.
constexpr const char* kFindBox =
    R"js((([x, y, right, down, slot, askedRight, askedDown]) => {
  const styleOf = element =>
      element.ownerDocument.defaultView.getComputedStyle(element);
  const rootOf = page => page.scrollingElement || page.documentElement;
  // The page itself takes these from <html>, or else from <body>.
  const scrolls = (element, axis) => {
    const page = element.ownerDocument;
    const own = styleOf(page.documentElement)[axis];
    if (element === rootOf(page)) {
      const used = own === 'visible' && page.body ? styleOf(page.body)[axis]
                                                  : own;
      return !/hidden|clip/.test(used);
    }
    return !(element === page.body && own === 'visible') &&
        /auto|scroll/.test(styleOf(element)[axis]);
  };
  const roomIn = (box, right, down) => {
    const wide = box.scrollWidth - box.clientWidth;
    const high = box.scrollHeight - box.clientHeight;
    const style = styleOf(box);
    const low = style.direction === 'rtl' ? -wide : 0;
    const top = /^(inline-)?flex$/.test(style.display) &&
        style.writingMode === 'horizontal-tb' &&
        style.flexDirection === 'column-reverse' ? -high : 0;
    const room = [
      right > 0 ? low + wide - box.scrollLeft
          : right < 0 ? box.scrollLeft - low : 0,
      down > 0 ? top + high - box.scrollTop
          : down < 0 ? box.scrollTop - top : 0
    ];
    // Positions can have fractions, and never quite reach the end then.
    return [
      scrolls(box, 'overflowX') ? Math.max(0, Math.round(room[0])) : 0,
      scrolls(box, 'overflowY') ? Math.max(0, Math.round(room[1])) : 0
    ];
  };
  let page = document;
  let hit;
  for (;;) {
    hit = page.elementFromPoint(x, y);
    while (hit?.shadowRoot) {
      const inner = hit.shadowRoot.elementFromPoint(x, y);
      if (!inner || inner === hit) break;
      hit = inner;
    }
    hit ||= rootOf(page);
    if (!/^(iframe|frame|object)$/i.test(hit.tagName)) break;
    let inside = null;
    try { inside = hit.contentDocument } catch {}
    if (!inside) return null;
    const place = hit.getBoundingClientRect();
    x -= place.left + hit.clientLeft;
    y -= place.top + hit.clientTop;
    page = inside;
  }
  let box = rootOf(document);
  for (let at = hit; at;) {
    if (roomIn(at, right, down).some(room => room > 0)) {
      box = at;
      break;
    }
    at = at.assignedSlot || at.parentElement || at.getRootNode().host ||
        at.ownerDocument.defaultView?.frameElement;
  }
  const room = roomIn(box, right, down);
  globalThis[Symbol.for(slot)] = {
    box, right: askedRight, down: askedDown, roomIn,
    from: [box.scrollLeft, box.scrollTop]
  };
  return {size: [box.clientWidth, box.clientHeight], room};
}))js";

// How far that box has gone since, once it stands still, and its room now.
constexpr const char* kHowFar = R"js(await (async slot => {
  const key = Symbol.for(slot);
  const {box, right, down, roomIn, from} = globalThis[key];
  delete globalThis[key];
  const end = performance.now() + 3000;
  let last = from;
  // It may take a moment until the first of it moves.
  for (let still = 0; still < (last === from ? 10 : 4);) {
    await new Promise(done => setTimeout(done, 50));
    const now = [box.scrollLeft, box.scrollTop];
    if (now[0] === last[0] && now[1] === last[1]) {
      ++still;
    } else {
      still = 0;
      last = now;
    }
    if (performance.now() > end) break;
  }
  return {moved: [Math.round(last[0] - from[0]), Math.round(last[1] - from[1])],
          room: roomIn(box, right, down)};
}))js";

// Two numbers, for the two directions.
std::optional<ScrollWish> ReadPair(const Json& value, const char* name) {
  const auto found = value.is_object() ? value.find(name) : value.end();
  if (!value.is_object() || found == value.end() || !found->is_array() ||
      found->size() != 2 || !(*found)[0].is_number_integer() ||
      !(*found)[1].is_number_integer()) {
    return std::nullopt;
  }
  return ScrollWish{(*found)[0].get<int>(), (*found)[1].get<int>()};
}

// What is left of |wish|. Nothing if it has gone further than that, as a page
// may that snaps to places of its own.
int LeftOf(int wish, int moved) {
  if (wish == 0) {
    return 0;
  }
  return wish > 0 ? std::max(0, wish - moved) : std::min(0, wish - moved);
}

// Several calls can be at work in one page.
std::string NewSlot() {
  static std::atomic<uint64_t> last = 0;
  return "t1000.scroll " + std::to_string(++last);
}

// |wish|, but not further than |room|.
int Within(int wish, int room) {
  return std::clamp(wish, -room, room);
}

class Scrolling final : public std::enable_shared_from_this<Scrolling> {
 public:
  using Done = std::function<void(const InputResult&)>;

  Scrolling(const SessionServices& services,
            const CommandCall& call,
            CommandDone reply,
            const PageRect& area,
            const ScrollWish& wish,
            Done done)
      : services_(services),
        call_(call),
        reply_(std::move(reply)),
        area_(area),
        wish_(wish),
        page_is_here_(services.manager->WhileOnPage(call.parameters["tab"])),
        done_(std::move(done)) {}

  void Go() {
    const ScrollWish left = Left();
    const Json asked = {static_cast<int>(area_.x + area_.width / 2),
                        static_cast<int>(area_.y + area_.height / 2),
                        left.right,
                        left.down,
                        slot_,
                        wish_.right,
                        wish_.down};
    Ask(std::string(kFindBox) + "(" + ToText(asked) + ")",
        [self = shared_from_this(), left](const Json& box) {
          const auto size = ReadPair(box, "size");
          const auto room = ReadPair(box, "room");
          if (!size || !room) {
            self->Turn(left,
                       {static_cast<int>(self->area_.width),
                        static_cast<int>(self->area_.height)},
                       false);
          } else if (room->right == 0 && room->down == 0) {
            // Once all the same: pages also listen to the wheel.
            self->Turn(left, {}, true);
          } else {
            self->Turn({Within(left.right, room->right),
                        Within(left.down, room->down)},
                       {size->right, size->down}, true);
          }
        });
  }

 private:
  void Finish(const InputResult& result) {
    if (!finished_) {
      finished_ = true;
      done_(result);
    }
  }

  bool CheckPage() {
    if (finished_) {
      return false;
    }
    if (const auto error = page_is_here_()) {
      Finish(InputResult{*error, {}});
      return false;
    }
    return true;
  }

  ScrollWish Left() const {
    return {LeftOf(wish_.right, moved_.right), LeftOf(wish_.down, moved_.down)};
  }

  // Calls |next| with what the |script| returns in the page, or null.
  void Ask(const std::string& script, std::function<void(const Json&)> next) {
    if (!CheckPage()) {
      return;
    }
    RunScriptOptions options;
    options.script = script;
    options.limit = std::chrono::seconds(5);
    Act(services_, call_, reply_,
        [self = shared_from_this(), tab = call_.parameters["tab"],
         caller = InputCaller(call_.caller), options,
         next = std::move(next)](SessionActions& actions) {
          if (!self->CheckPage()) {
            return;
          }
          actions.RunScript(
              tab, caller, options, [self] { return self->CheckPage(); },
              [self, next](const RunScriptResult& result) {
                if (!self->CheckPage()) {
                  return;
                }
                next(result.page_error || result.error
                         ? Json()
                         : result.script.value.value_or(Json()));
              });
        });
  }

  void Turn(const ScrollWish& distance, const ScrollWish& most, bool can_tell) {
    TurnWheel wheel;
    wheel.point = {static_cast<int>(area_.x + area_.width / 2),
                   static_cast<int>(area_.y + area_.height / 2)};
    wheel.right = distance.right;
    wheel.down = distance.down;
    wheel.most_right = most.right;
    wheel.most_down = most.down;
    Act(services_, call_, reply_,
        [self = shared_from_this(), wheel, can_tell](SessionActions& actions) {
          actions.SendInputIf(
              InputConditions{self->page_is_here_},
              self->call_.parameters["tab"], InputCaller(self->call_.caller),
              wheel, [self, can_tell](const InputResult& result) {
                if (result.error) {
                  return self->ClearAfterFailure(result);
                }
                can_tell ? self->Measure(result) : self->Tell(result, {});
              });
        });
  }

  void ClearAfterFailure(const InputResult& result) {
    if (page_is_here_()) {
      return Finish(result);  // The slot belonged to the old page.
    }
    Ask("delete globalThis[Symbol.for(" + ToText(Json(slot_)) + ")]",
        [self = shared_from_this(), result](const Json&) {
          self->Finish(result);
        });
  }

  void Measure(InputResult result) {
    const std::string how_far =
        std::string(kHowFar) + "(" + ToText(Json(slot_)) + ")";
    Ask(how_far, [self = shared_from_this(),
                  result = std::move(result)](const Json& answer) mutable {
      const auto moved = ReadPair(answer, "moved");
      const auto room = ReadPair(answer, "room");
      if (!moved || !room) {
        return self->Tell(result, {});
      }
      result.is_unconfirmed = false;  // The page has just told.
      self->moved_.right += moved->right;
      self->moved_.down += moved->down;
      const ScrollWish left = self->Left();
      const bool has_moved = moved->right != 0 || moved->down != 0;
      const bool goes_on = (left.right != 0 && room->right > 0) ||
                           (left.down != 0 && room->down > 0);
      if (has_moved && goes_on && ++self->rounds_ < kMostRounds) {
        return self->Go();
      }
      ScrollReport report;
      report.at_end = room->right == 0 && room->down == 0;
      if (self->wish_.right != 0) {
        report.right = self->moved_.right;
      }
      if (self->wish_.down != 0) {
        report.down = self->moved_.down;
      }
      self->Tell(result, report);
    });
  }

  void Tell(InputResult result, const ScrollReport& report) {
    result.scrolled = report;
    Finish(result);
  }

  const SessionServices services_;
  const CommandCall call_;
  const CommandDone reply_;
  const PageRect area_;
  const ScrollWish wish_;
  const InputCheck page_is_here_;
  const Done done_;
  const std::string slot_ = NewSlot();
  ScrollWish moved_;
  int rounds_ = 0;
  bool finished_ = false;
};

}  // namespace

void ScrollPage(const SessionServices& services,
                const CommandCall& call,
                const CommandDone& reply,
                const PageRect& area,
                const ScrollWish& wish,
                std::function<void(const InputResult&)> done) {
  std::make_shared<Scrolling>(services, call, reply, area, wish,
                              std::move(done))
      ->Go();
}

Json DescribeScroll(const ScrollReport& report) {
  if (!report.right && !report.down) {
    return {{"note",
             "The browser has turned the wheel, but the page does not tell how "
             "far it went. Read it to see."}};
  }
  Json told = Json::object();
  if (report.right) {
    told["right"] = *report.right;
  }
  if (report.down) {
    told["down"] = *report.down;
  }
  if (report.at_end) {
    told["at_end"] = true;
  }
  if (report.right.value_or(0) == 0 && report.down.value_or(0) == 0) {
    told["note"] = report.at_end
                       ? "Nothing has moved: it is at its end."
                       : "Nothing has moved. The page may have used the wheel "
                         "for something else.";
  }
  return told;
}

}  // namespace t1000
