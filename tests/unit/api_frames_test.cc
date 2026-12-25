// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/frames.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace t1000 {
namespace {

std::string Frame(const std::string& message) {
  const auto header = FrameHeader(message.size());
  return std::string(header.begin(), header.end()) + message;
}

std::vector<std::string> TakeAll(FrameReader& reader) {
  std::vector<std::string> messages;
  while (auto message = reader.Take()) {
    messages.push_back(*message);
  }
  return messages;
}

TEST(FrameHeaderTest, HasTheMostSignificantByteFirst) {
  const auto header = FrameHeader(0x01020384);
  EXPECT_EQ(std::string(header.begin(), header.end()), "\x01\x02\x03\x84");
}

TEST(FrameReaderTest, FindsTheMessagesHoweverTheyAreSplit) {
  const std::vector<std::string> sent = {"{}", "", std::string(300, 'x'), "a"};
  std::string stream;
  for (const std::string& message : sent) {
    stream += Frame(message);
  }
  for (size_t first = 0; first <= stream.size(); ++first) {
    for (const size_t second : {first, (first + stream.size()) / 2}) {
      FrameReader reader;
      std::vector<std::string> received;
      for (const std::string& part :
           {stream.substr(0, first), stream.substr(first, second - first),
            stream.substr(second)}) {
        reader.Add(part);
        for (std::string& message : TakeAll(reader)) {
          received.push_back(std::move(message));
        }
      }
      EXPECT_EQ(received, sent) << "split at " << first << " and " << second;
    }
  }
}

TEST(FrameReaderTest, FindsTheMessagesByteByByte) {
  FrameReader reader;
  std::vector<std::string> received;
  for (const char byte : Frame("one") + Frame("two")) {
    reader.Add({&byte, 1});
    for (std::string& message : TakeAll(reader)) {
      received.push_back(std::move(message));
    }
  }
  EXPECT_EQ(received, (std::vector<std::string>{"one", "two"}));
}

TEST(FrameReaderTest, TellsOfALongMessageBeforeItIsThere) {
  FrameReader reader;
  reader.Add(Frame("ok") + std::string("\xff\xff\xff", 3));
  EXPECT_FALSE(reader.IsNextLongerThan(2));
  EXPECT_TRUE(reader.IsNextLongerThan(1));
  EXPECT_EQ(reader.Take(), "ok");
  EXPECT_FALSE(reader.IsNextLongerThan(2)) << "its length is not complete";
  reader.Add("\xff");
  EXPECT_FALSE(reader.IsNextLongerThan(0xffffffff));
  EXPECT_TRUE(reader.IsNextLongerThan(0xfffffffe));
  EXPECT_EQ(reader.Take(), std::nullopt);
}

}  // namespace
}  // namespace t1000
