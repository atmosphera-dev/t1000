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

constexpr const char* kIsChosen = R"js(function() {
  return this.selected ?? this.getAttribute('aria-selected') === 'true';
})js";

}  // namespace

void FindOptionByValue(const std::shared_ptr<ToolsChannel>& channel,
                       ElementPath list,
                       const std::string& value,
                       std::function<void(const OptionByValue&)> done) {
  const std::string group = channel->NewObjectGroup();
  const auto finish = [channel, group,
                       done = std::move(done)](const OptionByValue& found) {
    channel->Call("Runtime.releaseObjectGroup", {{"objectGroup", group}},
                  nullptr);
    done(found);
  };
  const auto describe = [channel, finish](const ToolsAnswer& found) {
    const std::string option =
        AsText(Inside(found.result, {"result", "objectId"}));
    if (option.empty()) {
      return finish({});
    }
    channel->Call(
        "DOM.describeNode", {{"objectId", option}, {"depth", 0}},
        [finish](const ToolsAnswer& node) {
          finish({IntOf(ObjectOf(node.result, "node"), "backendNodeId")});
        });
  };
  FindElement(
      channel, std::move(list), group,
      [channel, group, value, finish, describe](const ElementInTools& element) {
        if (element.state != ElementInTools::State::kFound) {
          return finish(
              {0, element.state == ElementInTools::State::kOutOfReach});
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

void AskWhetherChosen(const std::shared_ptr<ToolsChannel>& channel,
                      ElementPath option,
                      std::function<void(std::optional<bool>)> done) {
  const std::string group = channel->NewObjectGroup();
  const auto finish = [channel, group,
                       done = std::move(done)](std::optional<bool> is_chosen) {
    channel->Call("Runtime.releaseObjectGroup", {{"objectGroup", group}},
                  nullptr);
    done(is_chosen);
  };
  FindElement(channel, std::move(option), group,
              [channel, finish](const ElementInTools& element) {
                if (element.state != ElementInTools::State::kFound) {
                  return finish(std::nullopt);
                }
                channel->Call("Runtime.callFunctionOn",
                              {{"objectId", element.object},
                               {"functionDeclaration", kIsChosen},
                               {"returnByValue", true},
                               {"silent", true}},
                              [finish](const ToolsAnswer& answer) {
                                const Json& value =
                                    Inside(answer.result, {"result", "value"});
                                finish(value.is_boolean()
                                           ? std::optional(AsFlag(value))
                                           : std::nullopt);
                              });
              });
}

}  // namespace t1000
