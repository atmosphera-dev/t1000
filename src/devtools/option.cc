// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/option.h"

#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

constexpr const char* kFind = R"js(function(value) {
  return Array.from(this.options || []).find(
      option => option.value === value) || null;
})js";

}  // namespace

void FindOptionByValue(const std::shared_ptr<ToolsChannel>& channel,
                       ElementPath list,
                       const std::string& value,
                       std::function<void(int32_t node)> done) {
  const std::string group = channel->NewObjectGroup();
  const auto finish = [channel, group, done = std::move(done)](int32_t node) {
    channel->Call("Runtime.releaseObjectGroup", {{"objectGroup", group}},
                  nullptr);
    done(node);
  };
  const auto describe = [channel, finish](const ToolsAnswer& found) {
    const std::string option =
        AsText(Inside(found.result, {"result", "objectId"}));
    if (option.empty()) {
      return finish(0);
    }
    channel->Call(
        "DOM.describeNode", {{"objectId", option}, {"depth", 0}},
        [finish](const ToolsAnswer& node) {
          finish(IntOf(ObjectOf(node.result, "node"), "backendNodeId"));
        });
  };
  FindElement(
      channel, std::move(list), group,
      [channel, group, value, finish, describe](const ElementInTools& element) {
        if (element.state != ElementInTools::State::kFound) {
          return finish(0);
        }
        channel->Call("Runtime.callFunctionOn",
                      {{"objectId", element.object},
                       {"functionDeclaration", kFind},
                       {"arguments", Json::array({{{"value", value}}})},
                       {"objectGroup", group},
                       {"silent", true}},
                      describe);
      });
}

}  // namespace t1000
