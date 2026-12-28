// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_ELEMENT_H_
#define T1000_DEVTOOLS_ELEMENT_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "devtools/channel.h"

namespace t1000 {

// Where an element is, from the main frame down to its own one, in the numbers
// of the page's description. The developer tools have the same.
struct ElementPath {
  struct Step {
    int32_t root = 0;  // The document of this frame.
    int32_t node = 0;  // What shows the next frame, or the element itself.
  };
  std::vector<Step> steps;
};

struct ElementInTools {
  enum class State {
    kFound,
    kGone,
    // In a frame from another site. The developer tools of the page do not
    // reach into it. The same numbers can mean other elements of the page then,
    // so nobody may ask for them.
    kOutOfReach,
    kEnded,  // See ToolsAnswer.
  };
  State state = State::kFound;
  std::string object;  // For "Runtime" and "DOM".
};

// Finds the element at |path| and calls |done| once. The caller releases
// |group|, see ToolsChannel::NewObjectGroup(). The object is for scripts of
// |context|, or those of the page if that is 0.
void FindElement(const std::shared_ptr<ToolsChannel>& channel,
                 ElementPath path,
                 std::string group,
                 std::function<void(const ElementInTools&)> done,
                 int context = 0);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_ELEMENT_H_
