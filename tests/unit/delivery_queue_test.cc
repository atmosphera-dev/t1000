// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/delivery_queue.h"

#include <gtest/gtest.h>

#include <string>
#include <thread>
#include <vector>

namespace t1000 {
namespace {

class DeliveryQueueTest : public testing::Test {
 protected:
  void PostTask(const std::string& name) {
    EXPECT_TRUE(queue_.PostTask([this, name] { taken_.push_back(name); }));
  }

  // The names of everything in the queue, in order.
  std::vector<std::string> TakeAll() {
    queue_.Close();
    while (auto item = queue_.Take()) {
      if (const auto* const task = std::get_if<DeliveryQueue::Task>(&*item)) {
        (*task)();
      } else {
        const EventText& event = std::get<EventText>(*item);
        taken_.push_back(event.name + event.json);
      }
    }
    return taken_;
  }

  DeliveryQueue queue_{2};
  std::vector<std::string> taken_;
};

using Names = std::vector<std::string>;

TEST_F(DeliveryQueueTest, KeepsTheOrderAcrossKinds) {
  PostTask("1");
  queue_.PostEvent({"2", ""});
  PostTask("3");
  queue_.PostEvent({"4", ""});
  PostTask("5");
  EXPECT_EQ(TakeAll(), (Names{"1", "2", "3", "4", "5"}));
}

TEST_F(DeliveryQueueTest, DropsTheOldestEventsButNoTask) {
  PostTask("1");
  queue_.PostEvent({"a", ""});
  PostTask("2");
  queue_.PostEvent({"b", ""});
  queue_.PostEvent({"c", ""});
  queue_.PostEvent({"d", ""});
  PostTask("3");
  EXPECT_EQ(TakeAll(),
            (Names{"1", "events.dropped{\"count\":2}", "2", "c", "d", "3"}));
}

TEST_F(DeliveryQueueTest, CountsAgainAfterItHasTold) {
  for (const char* name : {"a", "b", "c"}) {
    queue_.PostEvent({name, ""});
  }
  const auto told = queue_.Take();
  EXPECT_EQ(std::get<EventText>(*told).json, "{\"count\":1}");
  queue_.PostEvent({"d", ""});
  EXPECT_EQ(TakeAll(), (Names{"events.dropped{\"count\":1}", "c", "d"}));
}

TEST_F(DeliveryQueueTest, TakesNothingOnceClosed) {
  PostTask("1");
  queue_.Close();
  EXPECT_FALSE(queue_.PostTask([] {}));
  queue_.PostEvent({"a", ""});
  EXPECT_EQ(TakeAll(), Names{"1"});
}

TEST_F(DeliveryQueueTest, WakesTheThreadThatWaits) {
  int taken = 0;
  std::thread taker([&] {
    while (queue_.Take()) {
      ++taken;
    }
  });
  PostTask("1");
  queue_.PostEvent({"a", ""});
  queue_.Close();
  taker.join();
  EXPECT_EQ(taken, 2);
}

}  // namespace
}  // namespace t1000
