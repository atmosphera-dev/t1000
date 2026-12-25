// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/event_bus.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace t1000 {
namespace {

TEST(EventBusTest, TellsEveryObserverInTheOrderTheyCame) {
  const auto core = std::make_shared<TaskQueue>();
  EventBus events(core);
  std::string log;
  events.AddObserver([&log](const Event& event) { log += "1" + event.name; });
  events.AddObserver(
      [&log](const Event& event) { log += "2" + ToText(event.data); });
  core->RunDue();
  events.Emit({"a", {{"b", 1}}});
  EXPECT_EQ(log, "1a2{\"b\":1}");
}

TEST(EventBusTest, ObserversMissWhatWasEmittedBefore) {
  const auto core = std::make_shared<TaskQueue>();
  EventBus events(core);
  int count = 0;
  events.AddObserver([&count](const Event&) { ++count; });
  events.Emit({"early", Json::object()});
  core->RunDue();
  events.Emit({"late", Json::object()});
  EXPECT_EQ(count, 1);
}

TEST(EventBusTest, OnlyPeopleHearWhatABlindfoldHides) {
  const auto core = std::make_shared<TaskQueue>();
  EventBus events(core);
  std::string others;
  std::string people;
  events.AddObserver([&](const Event& event) { others += event.name; });
  events.AddObserverForPeopleToo([&](const Event& event) {
    if (MayHear(CallerKind::kPerson, event)) {
      people += event.name;
    }
  });
  core->RunDue();
  events.Emit({"a", Json::object()});
  events.Emit({"b", Json::object(), EventReaders::kPeople});
  events.Emit({"c", Json::object(), EventReaders::kOthers});
  EXPECT_EQ(others, "ac");
  EXPECT_EQ(people, "ab");
}

}  // namespace
}  // namespace t1000
