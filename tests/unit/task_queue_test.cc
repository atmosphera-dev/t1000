// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/task_queue.h"

#include <gtest/gtest.h>

#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fake_clock.h"

namespace t1000 {
namespace {

using std::chrono::hours;
using std::chrono::seconds;

class TaskQueueTest : public testing::Test {
 protected:
  TaskQueue::Task Log(const std::string& text) {
    return [this, text] { log_ += text; };
  }

  // A task that does nothing, but owns something that posts to the queue when
  // it goes, as a session or a manager may do.
  TaskQueue::Task PostsWhenDestroyed() {
    std::shared_ptr<void> owned(nullptr, [this](void*) {
      log_ += queue_.Post([] {}) ? "posted " : "refused ";
    });
    return [owned = std::move(owned)] {};
  }

  FakeClock clock_;
  TaskQueue queue_{clock_.AsClock()};
  std::string log_;
};

TEST_F(TaskQueueTest, RunsTasksInTheOrderPosted) {
  EXPECT_TRUE(queue_.Post(Log("a")));
  EXPECT_TRUE(queue_.Post(Log("b")));
  EXPECT_TRUE(queue_.Post(Log("c")));
  queue_.RunDue();
  EXPECT_EQ(log_, "abc");
}

TEST_F(TaskQueueTest, RunsATaskPostedByATaskAfterThoseWaiting) {
  queue_.Post([this] {
    queue_.Post(Log("c"));
    log_ += "a";
  });
  queue_.Post(Log("b"));
  queue_.RunDue();
  EXPECT_EQ(log_, "abc");
}

TEST_F(TaskQueueTest, RunsDelayedTasksWhenDueAndInDueOrder) {
  queue_.PostDelayed(seconds(20), Log("c"));
  queue_.PostDelayed(seconds(10), Log("a"));
  queue_.PostDelayed(seconds(10), Log("b"));
  clock_.Advance(seconds(9));
  queue_.RunDue();
  EXPECT_EQ(log_, "");
  clock_.Advance(seconds(1));
  queue_.RunDue();
  EXPECT_EQ(log_, "ab");
  clock_.Advance(hours(1));
  queue_.RunDue();
  EXPECT_EQ(log_, "abc");
}

TEST_F(TaskQueueTest, RunsAnOverdueTaskBeforeOnePostedLater) {
  queue_.PostDelayed(seconds(1), Log("a"));
  clock_.Advance(seconds(2));
  queue_.Post(Log("b"));
  queue_.RunDue();
  EXPECT_EQ(log_, "ab");
}

TEST_F(TaskQueueTest, TreatsANegativeDelayAsNone) {
  queue_.Post(Log("a"));
  queue_.PostDelayed(seconds(-5), Log("b"));
  queue_.RunDue();
  EXPECT_EQ(log_, "ab");
}

TEST_F(TaskQueueTest, CancelsATaskOnce) {
  const auto id = queue_.PostDelayed(seconds(1), Log("a"));
  queue_.PostDelayed(seconds(1), Log("b"));
  ASSERT_TRUE(id);
  EXPECT_TRUE(queue_.Cancel(*id));
  EXPECT_FALSE(queue_.Cancel(*id));
  clock_.Advance(seconds(1));
  queue_.RunDue();
  EXPECT_EQ(log_, "b");
}

TEST_F(TaskQueueTest, CannotCancelATaskThatRan) {
  const auto id = queue_.PostDelayed(seconds(0), Log("a"));
  queue_.RunDue();
  ASSERT_TRUE(id);
  EXPECT_FALSE(queue_.Cancel(*id));
}

// The tests below hang if the queue destroys a task while it holds its lock.

TEST_F(TaskQueueTest, ACancelledTaskMayUseTheQueueWhenDestroyed) {
  const auto id = queue_.PostDelayed(seconds(1), PostsWhenDestroyed());
  ASSERT_TRUE(id);
  EXPECT_TRUE(queue_.Cancel(*id));
  queue_.RunDue();
  EXPECT_EQ(log_, "posted ");
}

TEST_F(TaskQueueTest, ARefusedTaskMayUseTheQueueWhenDestroyed) {
  queue_.Stop();
  EXPECT_FALSE(queue_.Post(PostsWhenDestroyed()));
  EXPECT_EQ(log_, "refused ");
}

TEST_F(TaskQueueTest, ARefusedDelayedTaskMayUseTheQueueWhenDestroyed) {
  queue_.Stop();
  EXPECT_FALSE(queue_.PostDelayed(seconds(1), PostsWhenDestroyed()));
  EXPECT_EQ(log_, "refused ");
}

TEST_F(TaskQueueTest, ATaskThatRanMayUseTheQueueWhenDestroyed) {
  queue_.Post(PostsWhenDestroyed());
  queue_.RunDue();
  EXPECT_EQ(log_, "posted ");
}

TEST_F(TaskQueueTest, ADroppedTaskMayUseTheQueueWhenDestroyed) {
  queue_.PostDelayed(seconds(1), PostsWhenDestroyed());
  queue_.Stop();
  queue_.Run();
  EXPECT_EQ(log_, "refused ");
}

TEST_F(TaskQueueTest, FinishesWhatIsDueAndDropsTheRestWhenStopped) {
  const auto alive = std::make_shared<int>(0);
  queue_.Post(Log("a"));
  queue_.PostDelayed(seconds(1), [this, alive] { log_ += "never"; });
  queue_.Post(Log("b"));
  queue_.Stop();
  EXPECT_FALSE(queue_.Post(Log("refused")));
  EXPECT_FALSE(queue_.PostDelayed(seconds(1), Log("refused")));
  queue_.Run();
  EXPECT_EQ(log_, "ab");
  EXPECT_EQ(alive.use_count(), 1);
}

TEST_F(TaskQueueTest, LetsTheLastTasksPostFollowUpWork) {
  queue_.Post([this] {
    log_ += "a";
    queue_.Post([this] {
      log_ += "b";
      queue_.Post(Log("c"));
    });
  });
  queue_.Stop();
  queue_.Run();
  EXPECT_EQ(log_, "abc");
  EXPECT_FALSE(queue_.Post(Log("refused")));
}

TEST(CoreThreadTest, RunsTasksOnOneOtherThread) {
  std::vector<std::thread::id> threads;
  CoreThread core;
  for (int i = 0; i < 3; ++i) {
    core.queue()->Post(
        [&threads] { threads.push_back(std::this_thread::get_id()); });
  }
  core.Stop();
  ASSERT_EQ(threads.size(), 3u);
  EXPECT_NE(threads[0], std::this_thread::get_id());
  EXPECT_EQ(threads[1], threads[0]);
  EXPECT_EQ(threads[2], threads[0]);
}

TEST(CoreThreadTest, WakesForADelayedTaskWithTheRealClock) {
  CoreThread core;
  std::promise<void> ran;
  core.queue()->PostDelayed(std::chrono::milliseconds(1),
                            [&ran] { ran.set_value(); });
  ran.get_future().wait();
}

TEST(CoreThreadTest, WakesForATaskDueBeforeTheOneItWaitsFor) {
  CoreThread core;
  std::promise<void> ran;
  core.queue()->PostDelayed(hours(10), [] {});
  core.queue()->Post([&] {
    core.queue()->PostDelayed(std::chrono::milliseconds(1),
                              [&ran] { ran.set_value(); });
  });
  ran.get_future().wait();
}

TEST(CoreThreadTest, KeepsTheOrderOfEachThreadThatPosts) {
  constexpr int kThreads = 4;
  constexpr int kTasks = 500;
  // Only the core thread touches this, so there is no lock.
  std::vector<std::vector<int>> seen(kThreads);
  CoreThread core;
  std::vector<std::thread> posters;
  for (int thread = 0; thread < kThreads; ++thread) {
    posters.emplace_back([&, thread] {
      for (int task = 0; task < kTasks; ++task) {
        core.queue()->Post(
            [&seen, thread, task] { seen[thread].push_back(task); });
      }
    });
  }
  for (std::thread& poster : posters) {
    poster.join();
  }
  core.Stop();
  for (const std::vector<int>& tasks : seen) {
    ASSERT_EQ(tasks.size(), static_cast<size_t>(kTasks));
    for (int task = 0; task < kTasks; ++task) {
      EXPECT_EQ(tasks[task], task);
    }
  }
}

TEST(CoreThreadTest, RunsEveryAcceptedTaskWhenStoppedMeanwhile) {
  int ran = 0;
  int accepted = 0;
  CoreThread core;
  std::promise<void> started;
  std::thread poster([&] {
    while (core.queue()->Post([&ran] { ++ran; })) {
      if (++accepted == 1) {
        started.set_value();
      }
    }
  });
  started.get_future().wait();
  core.Stop();
  poster.join();
  EXPECT_EQ(ran, accepted);
}

TEST(CoreThreadTest, ItsQueueRefusesTasksAfterTheThreadHasEnded) {
  std::shared_ptr<TaskQueue> queue;
  {
    CoreThread core;
    queue = core.queue();
  }
  EXPECT_FALSE(queue->Post([] { FAIL(); }));
}

}  // namespace
}  // namespace t1000
