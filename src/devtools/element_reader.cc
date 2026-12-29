// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/element_reader.h"

#include <algorithm>
#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

using State = ElementInTools::State;

// The HTML can be longer than a message may be, so the page cuts it.
constexpr const char* kReadHtml = R"js(function(limit) {
  const html = this.outerHTML ?? this.documentElement?.outerHTML ??
      this.nodeValue ?? '';
  return {html: html.slice(0, limit), length: html.length};
})js";

struct Edges {
  double left = 0;
  double top = 0;
  double right = 0;
  double bottom = 0;
};

// The box around the four corners in |model|, if they are there.
std::optional<Edges> ReadEdges(const Json& model, const char* name) {
  const auto quad = model.find(name);
  if (quad == model.end() || !quad->is_array() || quad->size() != 8 ||
      !std::all_of(quad->begin(), quad->end(),
                   [](const Json& value) { return value.is_number(); })) {
    return std::nullopt;
  }
  const auto corners = quad->get<std::vector<double>>();
  Edges edges{corners[0], corners[1], corners[0], corners[1]};
  for (size_t i = 0; i < corners.size(); i += 2) {
    edges.left = std::min(edges.left, corners[i]);
    edges.right = std::max(edges.right, corners[i]);
    edges.top = std::min(edges.top, corners[i + 1]);
    edges.bottom = std::max(edges.bottom, corners[i + 1]);
  }
  return edges;
}

// How much |outer| is wider on each side.
std::array<double, 4> Between(const Edges& outer, const Edges& inner) {
  return {inner.top - outer.top, outer.right - inner.right,
          outer.bottom - inner.bottom, inner.left - outer.left};
}

}  // namespace

std::optional<ElementBox> ReadBox(const Json& result) {
  const Json& model = ObjectOf(result, "model");
  const auto margin = ReadEdges(model, "margin");
  const auto border = ReadEdges(model, "border");
  const auto padding = ReadEdges(model, "padding");
  const auto content = ReadEdges(model, "content");
  if (!margin || !border || !padding || !content) {
    return std::nullopt;
  }
  ElementBox box;
  box.x = border->left;
  box.y = border->top;
  box.width = border->right - border->left;
  box.height = border->bottom - border->top;
  box.margin = Between(*margin, *border);
  box.border = Between(*border, *padding);
  box.padding = Between(*padding, *content);
  return box;
}

ElementReader::ElementReader(std::shared_ptr<ToolsChannel> channel)
    : channel_(std::move(channel)) {}

ElementReader::JobId ElementReader::Read(const DetailsQuery& query, Done done) {
  const JobId id = ++last_job_;
  jobs_.push_back(
      {id, query, std::move(done), {}, channel_->NewObjectGroup(), "", {}});
  if (jobs_.size() == 1) {
    StartNext();
  }
  return id;
}

void ElementReader::Forget(JobId job) {
  if (jobs_.empty() || jobs_.front().id != job) {
    std::erase_if(jobs_, [job](const Job& one) { return one.id == job; });
    return;
  }
  TakeFirst(/*has_enabled=*/true);  // Perhaps.
  if (!jobs_.empty()) {
    StartNext();
  }
}

void ElementReader::OnEvent(const std::string& method, const Json& parameters) {
  if (jobs_.empty() || method != "CSS.styleSheetAdded") {
    return;
  }
  const Json& header = ObjectOf(parameters, "header");
  if (header.contains("styleSheetId")) {
    sheets_[TextOf(header, "styleSheetId")] = {TextOf(header, "sourceURL"),
                                               IntOf(header, "startLine")};
  }
}

void ElementReader::StartNext() {
  sheets_.clear();
  FindElement(channel_, jobs_.front().query.path, jobs_.front().group,
              [self = shared_from_this(), id = jobs_.front().id,
               group = jobs_.front().group](const ElementInTools& found) {
                if (self->jobs_.empty() || self->jobs_.front().id != id) {
                  if (found.state == State::kFound) {  // It came too late.
                    self->channel_->Call("Runtime.releaseObjectGroup",
                                         {{"objectGroup", group}}, nullptr);
                  }
                  return;
                }
                Job& job = self->jobs_.front();
                job.details.state = found.state;
                job.object = found.object;
                if (found.state == State::kFound) {
                  self->ReadPlain();
                } else {
                  self->Finish();
                }
              });
}

void ElementReader::ReadPlain() {
  Ask("Runtime.callFunctionOn",
      {{"objectId", jobs_.front().object},
       {"functionDeclaration", kReadHtml},
       {"arguments", {{{"value", jobs_.front().query.most_characters}}}},
       {"returnByValue", true},
       {"silent", true}},
      [this](const Json& result) {
        const Json& value = Inside(result, {"result", "value"});
        ElementDetails& details = jobs_.front().details;
        details.html = TextOf(value, "html");
        details.characters = CountOf(value, "length");
      });
  Ask("DOM.getBoxModel", {{"objectId", jobs_.front().object}},
      [this](const Json& result) {
        jobs_.front().details.box = ReadBox(result);
        ReadStyles();
      });
}

// "CSS" knows elements only by the numbers that "DOM" gives them, and only
// after that has told of the document.
void ElementReader::ReadStyles() {
  Ask("DOM.enable", Json::object(), nullptr);
  Ask("DOM.getDocument", {{"depth", 0}}, nullptr);
  // This one takes longer than those after it.
  Ask("CSS.enable", Json::object(), [this](const Json&) {
    Ask("DOM.requestNode", {{"objectId", jobs_.front().object}},
        [this](const Json& result) {
          ReadStylesOf({{"nodeId", IntOf(result, "nodeId")}});
        });
  });
}

void ElementReader::ReadStylesOf(const Json& node) {
  Ask("CSS.getMatchedStylesForNode", node,
      [this](const Json& matched) { jobs_.front().matched = matched; });
  Ask("CSS.getComputedStyleForNode", node, [this](const Json& computed) {
    Job& job = jobs_.front();
    job.details.styles =
        FindStyles(job.matched, computed, sheets_, job.query.styles);
    Finish();
  });
}

void ElementReader::Finish() {
  const bool is_found = jobs_.front().details.state == State::kFound;
  Job job = TakeFirst(is_found && !channel_->has_ended());
  if (channel_->has_ended()) {
    job.details.state = State::kEnded;
  }
  const bool has_more = !jobs_.empty();
  job.done(job.details);  // It may order the next one, which starts by itself.
  if (has_more) {
    StartNext();
  }
}

ElementReader::Job ElementReader::TakeFirst(bool has_enabled) {
  if (has_enabled) {
    Ask("CSS.disable", Json::object(), nullptr);
    Ask("DOM.disable", Json::object(), nullptr);
  }
  Ask("Runtime.releaseObjectGroup", {{"objectGroup", jobs_.front().group}},
      nullptr);
  Job job = std::move(jobs_.front());
  jobs_.pop_front();
  return job;
}

void ElementReader::Ask(const std::string& method, Json parameters, Next next) {
  channel_->Call(
      method, std::move(parameters),
      [self = shared_from_this(), id = jobs_.front().id,
       next = std::move(next)](const ToolsAnswer& answer) {
        if (next && !self->jobs_.empty() && self->jobs_.front().id == id) {
          next(answer.result);
        }
      });
}

}  // namespace t1000
