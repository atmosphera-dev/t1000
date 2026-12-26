// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_ELEMENT_READER_H_
#define T1000_DEVTOOLS_ELEMENT_READER_H_

#include <array>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/json.h"
#include "devtools/channel.h"
#include "devtools/element.h"
#include "devtools/styles.h"

namespace t1000 {

struct DetailsQuery {
  ElementPath path;
  std::vector<std::string> styles;  // Names. Empty: those the page has set.
  size_t most_characters = 5000;    // Of the HTML.
};

// In CSS pixels.
struct ElementBox {
  double x = 0;  // From the corner of what the tab shows, with the border.
  double y = 0;
  double width = 0;
  double height = 0;
  // Top, right, bottom, left.
  std::array<double, 4> margin{};
  std::array<double, 4> border{};
  std::array<double, 4> padding{};
};

struct ElementDetails {
  ElementInTools::State state = ElementInTools::State::kFound;
  std::string html;               // The start of a long one.
  size_t characters = 0;          // Of all of it.
  std::optional<ElementBox> box;  // Nothing if it takes no place.
  std::vector<ElementStyle> styles;
};

// Reads elements for those who test a page. What it needs of the developer
// tools is on only while it reads, so it does that one after the other.
//
// Belongs to one channel. Used on the core thread only.
class ElementReader final : public std::enable_shared_from_this<ElementReader> {
 public:
  using Done = std::function<void(const ElementDetails&)>;

  explicit ElementReader(std::shared_ptr<ToolsChannel> channel);
  ElementReader(const ElementReader&) = delete;
  ElementReader& operator=(const ElementReader&) = delete;

  void Read(const DetailsQuery& query, Done done);
  // All events of the tools go through here.
  void OnEvent(const std::string& method, const Json& parameters);

 private:
  struct Job {
    DetailsQuery query;
    Done done;
    ElementDetails details;
    std::string group;  // Of the objects from the page.
    std::string object;
    Json matched;
  };
  using Next = std::function<void(const Json& result)>;

  void StartNext();
  void ReadPlain();
  void ReadStyles();
  void ReadStylesOf(const Json& node);
  void Finish();
  // Calls |next| with the result, or with an empty object if there is none.
  void Ask(const std::string& method, Json parameters, Next next);

  const std::shared_ptr<ToolsChannel> channel_;
  std::deque<Job> jobs_;  // The first one is running.
  StyleSheets sheets_;
};

// The box in the answer to "DOM.getBoxModel", if it has one.
std::optional<ElementBox> ReadBox(const Json& result);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_ELEMENT_READER_H_
