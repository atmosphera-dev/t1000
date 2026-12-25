// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_SETTLED_H_
#define T1000_FEED_SETTLED_H_

#include <chrono>
#include <functional>
#include <memory>
#include <optional>

#include "core/task_queue.h"
#include "feed/tab_feed.h"

namespace t1000 {

struct SettleOptions {
  // The page counts as finished after this long without a new picture.
  TaskQueue::Duration quiet = std::chrono::milliseconds(500);
  // A page that never stops moving is taken as it is after this long.
  TaskQueue::Duration limit = std::chrono::seconds(5);
};

// A page goes on drawing for a moment after it has loaded: images appear and
// scripts change it. This waits until it seems to be finished and calls |done|
// once with a fresh picture, or with nothing when the tab ends. A stale picture
// does not count, so after a navigation it waits for the new page. If there is
// no fresh one when the limit is over, it takes the first that comes, however
// long that takes.
//
// Call it on the thread that runs |core|, which is also where |done| is called.
void WhenSettled(std::shared_ptr<TaskQueue> core,
                 std::shared_ptr<TabFeed> feed,
                 const SettleOptions& options,
                 std::function<void(std::optional<FeedPicture>)> done);

}  // namespace t1000

#endif  // T1000_FEED_SETTLED_H_
