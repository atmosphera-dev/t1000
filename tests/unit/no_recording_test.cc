// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/no_recording.h"

#include <gtest/gtest.h>

#include "command_recorder.h"

namespace t1000 {
namespace {

class NoRecordingTest : public CommandTest {
 protected:
  NoRecordingTest() {
    RegisterNoRecording(*registry_, "libavformat.so.63 is not there");
  }
};

TEST_F(NoRecordingTest, AnswersWithTheReason) {
  const auto answer =
      Call("recording.start", {{"session", "s-1"}, {"sound", false}});
  ASSERT_EQ(answer.code(), "recording-off");
  EXPECT_TRUE(answer.error().message.starts_with(
      "Recording is off: libavformat.so.63 is not there. "))
      << answer.error().message;
}

TEST_F(NoRecordingTest, SaysItBeforeSomebodyTries) {
  const auto commands = registry_->List();
  ASSERT_EQ(commands.size(), 1u);
  EXPECT_EQ(commands[0]->audience, Audience::kAgent);
  EXPECT_NE(commands[0]->description.find("libavformat.so.63 is not there"),
            std::string::npos);
}

}  // namespace
}  // namespace t1000
