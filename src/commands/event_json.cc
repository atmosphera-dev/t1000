// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/event_json.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace t1000 {
namespace {

// The details that are numbers, or true. The journal keeps all of them as text.
bool IsNoText(const std::string& name) {
  static const std::set<std::string> kOthers = {
      "download", "error", "files",  "picker",     "port",
      "request",  "size",  "status", "unencrypted"};
  return kOthers.contains(name);
}

bool HasDetail(const JournalEvent& event,
               const char* name,
               const std::string& value) {
  const auto found = event.details.find(name);
  return found != event.details.end() && found->second == value;
}

}  // namespace

Json DetailsJson(const std::map<std::string, std::string>& details) {
  Json json = Json::object();
  for (const auto& [name, value] : details) {
    const auto other = IsNoText(name) ? ParseJson(value) : std::nullopt;
    json[name] = other ? *other : Json(value);
  }
  return json;
}

Json EventJson(const JournalEntry& entry) {
  Json json = DetailsJson(entry.event.details);
  json["number"] = entry.number;
  json["event"] = entry.event.kind;
  if (!entry.event.tab.empty()) {
    json["tab"] = entry.event.tab;
  }
  return json;
}

Json EventsJson(const std::vector<JournalEntry>& entries) {
  Json list = Json::array();
  for (const JournalEntry& entry : entries) {
    list.push_back(EventJson(entry));
  }
  return list;
}

bool IsBy(const Caller& caller, const JournalEvent& event) {
  return HasDetail(event, "by", caller.label) &&
         HasDetail(event, "by_kind",
                   caller.kind == CallerKind::kPerson ? "person" : "agent");
}

Json NewEventsJson(JournalPage page) {
  if (page.entries.empty() && page.dropped == 0) {
    return nullptr;
  }
  std::string earlier;
  if (page.dropped > 0) {
    earlier = std::to_string(page.dropped) + " more are lost. ";
  }
  if (page.entries.size() > kMaxNewEvents) {
    const size_t more = page.entries.size() - kMaxNewEvents;
    const uint64_t before = page.entries.front().number - 1;
    page.entries.erase(page.entries.begin(),
                       page.entries.end() - kMaxNewEvents);
    earlier += std::to_string(more) +
               " more came before these. Get them with events.read, after: " +
               std::to_string(before) + ".";
  }
  Json list = EventsJson(page.entries);
  if (!earlier.empty()) {
    list.insert(list.begin(), Json{{"earlier", earlier}});
  }
  return list;
}

}  // namespace t1000
