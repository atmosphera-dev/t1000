// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/downloads.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "print_files.h"

namespace t1000 {
namespace {

constexpr uint64_t kLimit = 100;
constexpr uint64_t kAll = ~uint64_t{0};

class DownloadsTest : public testing::Test {
 protected:
  void Start(const std::string& key) {
    ASSERT_TRUE(downloads_.Start(key, "tab", {key + ".txt", "text/plain", ""},
                                 period_));
  }

  const DownloadInfo& Info(const std::string& key) {
    return *downloads_.Find(key);
  }

  void ExpectFailed(const std::string& key, DownloadFailure failure) {
    EXPECT_EQ(Info(key).state, DownloadState::kFailed);
    EXPECT_EQ(Info(key).failure, failure);
    EXPECT_EQ(Info(key).size, 0u);
    EXPECT_EQ(downloads_.Peek(key, 0, kAll), "");
  }

  uint64_t period_ = 0;
  Downloads downloads_{kLimit, [this] { return period_; }};
};

TEST_F(DownloadsTest, HandsOutACompleteDownloadInChunks) {
  Start("a");
  EXPECT_TRUE(downloads_.Write("a", 0, "hello "));
  EXPECT_TRUE(downloads_.Write("a", 6, "world"));
  EXPECT_EQ(Info("a").size, 11u);
  EXPECT_TRUE(downloads_.Complete("a"));
  EXPECT_EQ(Info("a").state, DownloadState::kComplete);

  const DownloadId id = Info("a").id;
  const DownloadChunk first = downloads_.Read(id, 0, 7);
  EXPECT_FALSE(first.error);
  EXPECT_EQ(first.bytes, "hello w");
  EXPECT_EQ(first.file_size, 11u);
  EXPECT_EQ(downloads_.Read(id, 7, 7).bytes, "orld");
  EXPECT_EQ(downloads_.Read(id, 11, 7).bytes, "");
  EXPECT_FALSE(downloads_.Read(id, 11, 7).error);
  EXPECT_EQ(downloads_.Read(id, 12, 7).error, ReadDownloadError::kBadOffset);
}

TEST_F(DownloadsTest, SaysFromWhichPeriodsEachIs) {
  Start("complete");
  Start("failed");
  Start("running");
  Start("too-large");
  period_ = 2;
  downloads_.Complete("complete");
  downloads_.Fail("failed", DownloadFailure::kInterrupted);
  downloads_.Write("too-large", kLimit, "x");
  period_ = 4;
  std::vector<Periods> periods;
  for (const DownloadInfo& info : downloads_.List()) {
    periods.push_back(info.periods);
    EXPECT_EQ(downloads_.PeriodsOf(info.id), info.periods);
  }
  EXPECT_EQ(periods, (std::vector<Periods>{{0, 2}, {0, 2}, {0, 4}, {0, 2}}));
  EXPECT_EQ(downloads_.PeriodsOf(9), std::nullopt);
}

TEST_F(DownloadsTest, KeepsAnEmptyDownload) {
  Start("a");
  EXPECT_TRUE(downloads_.Resize("a", 0));
  EXPECT_TRUE(downloads_.Complete("a"));
  const DownloadChunk chunk = downloads_.Read(Info("a").id, 0, 10);
  EXPECT_FALSE(chunk.error);
  EXPECT_EQ(chunk.bytes, "");
}

TEST_F(DownloadsTest, ReadsOnlyWhatIsComplete) {
  EXPECT_EQ(downloads_.Read(1, 0, 1).error,
            ReadDownloadError::kUnknownDownload);
  Start("a");
  downloads_.Write("a", 0, "x");
  EXPECT_EQ(downloads_.Read(Info("a").id, 0, 1).error,
            ReadDownloadError::kNotComplete);
  EXPECT_EQ(downloads_.Peek("a", 0, kAll), "x");
  downloads_.Fail("a", DownloadFailure::kInterrupted);
  EXPECT_EQ(downloads_.Read(Info("a").id, 0, 1).error,
            ReadDownloadError::kNotComplete);
}

TEST_F(DownloadsTest, ListsThemInOrder) {
  Start("b");
  Start("a");
  const auto list = downloads_.List();
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].id, 1u);
  EXPECT_EQ(list[0].offer.name, "b.txt");
  EXPECT_EQ(list[0].tab, "tab");
  EXPECT_EQ(list[1].id, 2u);
}

TEST_F(DownloadsTest, TakesEachKeyOnce) {
  Start("a");
  EXPECT_FALSE(downloads_.Start("a", "tab", {}, period_));
  downloads_.Complete("a");
  EXPECT_FALSE(downloads_.Start("a", "tab", {}, period_));
  EXPECT_EQ(downloads_.List().size(), 1u);
}

TEST_F(DownloadsTest, ChangesNothingAfterTheEnd) {
  Start("done");
  downloads_.Write("done", 0, "x");
  downloads_.Complete("done");
  EXPECT_FALSE(downloads_.Write("done", 0, "y"));
  EXPECT_FALSE(downloads_.Resize("done", 0));
  EXPECT_FALSE(downloads_.Complete("done"));
  EXPECT_FALSE(downloads_.Fail("done", DownloadFailure::kPageGone));
  EXPECT_EQ(Info("done").state, DownloadState::kComplete);
  EXPECT_EQ(downloads_.Read(Info("done").id, 0, 9).bytes, "x");

  Start("failed");
  downloads_.Fail("failed", DownloadFailure::kCancelled);
  EXPECT_FALSE(downloads_.Fail("failed", DownloadFailure::kPageGone));
  EXPECT_FALSE(downloads_.Complete("failed"));
  ExpectFailed("failed", DownloadFailure::kCancelled);

  EXPECT_FALSE(downloads_.Write("unknown", 0, "x"));
  EXPECT_FALSE(downloads_.Find("unknown"));
}

TEST_F(DownloadsTest, FillsTheLimitExactlyAndNotMore) {
  Start("a");
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(kLimit, 'x')));
  EXPECT_FALSE(downloads_.Write("a", kLimit, "x"));
  ExpectFailed("a", DownloadFailure::kTooLarge);
}

TEST_F(DownloadsTest, CountsAllDownloadsTogether) {
  Start("a");
  Start("b");
  Start("c");
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(60, 'a')));
  EXPECT_TRUE(downloads_.Complete("a"));
  EXPECT_FALSE(downloads_.Write("b", 0, std::string(41, 'b')));
  ExpectFailed("b", DownloadFailure::kTooLarge);
  // The failed one takes no room.
  EXPECT_TRUE(downloads_.Write("c", 0, std::string(40, 'c')));
  EXPECT_EQ(Info("a").size, 60u);
}

TEST_F(DownloadsTest, GivesRoomBackWhenOneFailsOrShrinks) {
  Start("a");
  Start("b");
  Start("c");
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(kLimit, 'a')));
  EXPECT_TRUE(downloads_.Resize("a", 50));
  EXPECT_TRUE(downloads_.Write("b", 0, std::string(50, 'b')));
  EXPECT_TRUE(downloads_.Fail("b", DownloadFailure::kInterrupted));
  EXPECT_TRUE(downloads_.Write("c", 0, std::string(50, 'c')));
}

TEST_F(DownloadsTest, RefusesHugeOffsetsAndSizes) {
  Start("a");
  EXPECT_FALSE(downloads_.Write("a", kAll, "xy"));
  ExpectFailed("a", DownloadFailure::kTooLarge);
  Start("b");
  EXPECT_FALSE(downloads_.Resize("b", kAll));
  ExpectFailed("b", DownloadFailure::kTooLarge);
  Start("c");
  EXPECT_FALSE(downloads_.Write("c", kLimit, "x"));
  ExpectFailed("c", DownloadFailure::kTooLarge);
}

TEST_F(DownloadsTest, OverwritingTakesNoMoreRoom) {
  Start("a");
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(kLimit, 'x')));
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(kLimit, 'y')));
  EXPECT_EQ(Info("a").size, kLimit);
}

TEST_F(DownloadsTest, GivesRoomBackWhenOneIsRemoved) {
  Start("a");
  Start("b");
  EXPECT_TRUE(downloads_.Write("a", 0, std::string(kLimit, 'x')));
  EXPECT_FALSE(downloads_.Cancel(3));
  downloads_.Complete("a");
  EXPECT_FALSE(downloads_.Cancel(1));
  EXPECT_FALSE(downloads_.Remove(3));
  EXPECT_TRUE(downloads_.Remove(1));
  EXPECT_FALSE(downloads_.Find("a"));
  EXPECT_EQ(downloads_.Peek("a", 0, 1), "");
  EXPECT_TRUE(downloads_.Write("b", 0, std::string(kLimit, 'x')));
  ASSERT_TRUE(downloads_.Cancel(2));
  ExpectFailed("b", DownloadFailure::kCancelled);
  EXPECT_TRUE(downloads_.Remove(2));
  Start("c");
  EXPECT_EQ(Info("c").id, 3u);
}

TEST_F(DownloadsTest, ForgetsEverything) {
  Start("a");
  downloads_.Write("a", 0, std::string(kLimit, 'x'));
  downloads_.Clear();
  EXPECT_TRUE(downloads_.List().empty());
  EXPECT_FALSE(downloads_.Write("a", 0, "x"));
  Start("b");
  EXPECT_TRUE(downloads_.Write("b", 0, std::string(kLimit, 'x')));
}

}  // namespace
}  // namespace t1000
