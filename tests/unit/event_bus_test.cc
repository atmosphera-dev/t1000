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

}  // namespace
}  // namespace t1000
