// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/action_requests.h"

#include <gtest/gtest.h>

#include <string>

namespace t1000 {
namespace {

class ActionRequestsTest : public testing::Test {
 protected:
  bool Begin(const std::string& id, const std::string& type = "Fetch") {
    return requests_.Hear("Network.requestWillBeSent",
                          {{"requestId", id}, {"type", type}});
  }
  bool End(const std::string& id, const std::string& how = "loadingFinished") {
    return requests_.Hear("Network." + how, {{"requestId", id}});
  }

  ActionRequests requests_;
};

TEST_F(ActionRequestsTest, KnowsWhenTheLastOneHasEnded) {
  EXPECT_FALSE(requests_.has_open());
  EXPECT_FALSE(Begin("1"));
  EXPECT_FALSE(Begin("2", "XHR"));
  EXPECT_FALSE(Begin("1")) << "it was redirected";
  EXPECT_TRUE(requests_.has_open());
  EXPECT_FALSE(End("1"));
  EXPECT_FALSE(End("1"));
  EXPECT_TRUE(End("2", "loadingFailed"));
  EXPECT_FALSE(requests_.has_open());
}

TEST_F(ActionRequestsTest, DoesNotKnowThoseFromBefore) {
  EXPECT_FALSE(End("1"));
  EXPECT_FALSE(requests_.has_open());
}

TEST_F(ActionRequestsTest, LeavesOutWhatChangesNoTextOrStaysOpen) {
  for (const char* type : {"Image", "Media", "Font", "Ping", "EventSource",
                           "WebSocket", "Prefetch", "Other", ""}) {
    Begin(type, type);
  }
  EXPECT_FALSE(requests_.has_open());
}

}  // namespace
}  // namespace t1000
