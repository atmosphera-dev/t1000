// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/element.h"

#include <optional>
#include <utility>

namespace t1000 {
namespace {

using State = ElementInTools::State;

// Goes from frame to frame. Lives as long as it waits for an answer.
class Finder : public std::enable_shared_from_this<Finder> {
 public:
  Finder(std::shared_ptr<ToolsChannel> channel,
         ElementPath path,
         std::string group,
         std::function<void(const ElementInTools&)> done,
         int context)
      : channel_(std::move(channel)),
        path_(std::move(path)),
        group_(std::move(group)),
        done_(std::move(done)),
        context_(context) {}

  void Start() {
    if (path_.steps.empty()) {
      return done_({State::kGone, ""});
    }
    Ask("Runtime.evaluate",
        {{"expression", "document"}, {"objectGroup", group_}},
        [](Finder& self, const Json& result) {
          const Json::json_pointer object("/result/objectId");
          self.Describe({{"objectId", result.value(object, "")}},
                        [](Finder& finder, const Json& document) {
                          finder.EnterFrame(0, document);
                        });
        });
  }

 private:
  using Next = std::function<void(Finder&, const Json&)>;

  // |next| gets the result, unless there is none.
  void Ask(const std::string& method, Json parameters, Next next) {
    channel_->Call(
        method, std::move(parameters),
        [self = shared_from_this(),
         next = std::move(next)](const ToolsAnswer& answer) {
          if (answer.state != ToolsAnswer::State::kDone) {
            return self->done_({answer.state == ToolsAnswer::State::kRefused
                                    ? State::kGone
                                    : State::kEnded,
                                ""});
          }
          next(*self, answer.result);
        });
  }

  void Describe(Json which, Next next) {
    which["depth"] = 0;
    Ask("DOM.describeNode", std::move(which),
        [next = std::move(next)](Finder& self, const Json& result) {
          next(self, result.value("node", Json::object()));
        });
  }

  // |document| is what the frame number |index| shows now.
  void EnterFrame(size_t index, const Json& document) {
    const ElementPath::Step& step = path_.steps[index];
    if (document.value("backendNodeId", 0) != step.root) {
      return done_({State::kGone, ""});
    }
    if (index + 1 == path_.steps.size()) {
      return Resolve(step.node);
    }
    Describe({{"backendNodeId", step.node}},
             [index](Finder& self, const Json& host) {
               const auto inside = host.find("contentDocument");
               if (inside == host.end()) {
                 return self.done_({State::kOutOfReach, ""});
               }
               self.EnterFrame(index + 1, *inside);
             });
  }

  void Resolve(int32_t node) {
    Json which = {{"backendNodeId", node}, {"objectGroup", group_}};
    if (context_ != 0) {
      which["executionContextId"] = context_;
    }
    Ask("DOM.resolveNode", std::move(which),
        [](Finder& self, const Json& result) {
          const Json::json_pointer object("/object/objectId");
          const std::string id = result.value(object, "");
          self.done_({id.empty() ? State::kGone : State::kFound, id});
        });
  }

  const std::shared_ptr<ToolsChannel> channel_;
  const ElementPath path_;
  const std::string group_;
  const std::function<void(const ElementInTools&)> done_;
  const int context_;
};

}  // namespace

void FindElement(const std::shared_ptr<ToolsChannel>& channel,
                 ElementPath path,
                 std::string group,
                 std::function<void(const ElementInTools&)> done,
                 int context) {
  std::make_shared<Finder>(channel, std::move(path), std::move(group),
                           std::move(done), context)
      ->Start();
}

}  // namespace t1000
