// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/picture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace t1000 {
namespace {

PictureInfo Info(int width, int height) {
  PictureInfo info;
  info.width = width;
  info.height = height;
  info.stride = static_cast<size_t>(width) * 4;
  return info;
}

PixelReader Fill(uint8_t value) {
  return [value](uint8_t* pixels, size_t size) {
    std::fill_n(pixels, size, value);
    return true;
  };
}

bool IsFilledWith(const Picture& picture, uint8_t value) {
  return std::all_of(picture.pixels(), picture.pixels() + picture.size(),
                     [value](uint8_t byte) { return byte == value; });
}

TEST(PicturePoolTest, CopiesPixelsAndFacts) {
  PicturePool pool("t-1");
  PictureInfo info = Info(3, 2);
  info.surface = Surface::kDropDown;
  info.document = 7;
  info.generation = 8;
  info.sequence = 9;
  info.capture_time_us = 10;
  info.scale = 1.5;
  const auto picture = pool.Copy(info, [](uint8_t* pixels, size_t size) {
    for (size_t i = 0; i < size; ++i) {
      pixels[i] = static_cast<uint8_t>(i);
    }
    return true;
  });
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->tab(), "t-1");
  EXPECT_EQ(picture->info().surface, Surface::kDropDown);
  EXPECT_EQ(picture->info().document, 7u);
  EXPECT_EQ(picture->info().generation, 8u);
  EXPECT_EQ(picture->info().sequence, 9u);
  EXPECT_EQ(picture->info().capture_time_us, 10u);
  EXPECT_EQ(picture->info().scale, 1.5);
  ASSERT_EQ(picture->size(), 24u);
  for (size_t i = 0; i < picture->size(); ++i) {
    EXPECT_EQ(picture->pixels()[i], i);
  }
}

TEST(PicturePoolTest, UsesTheMemoryOfAPictureNobodyHoldsAgain) {
  PicturePool pool("t-1");
  auto first = pool.Copy(Info(8, 8), Fill(1));
  const uint8_t* const memory = first->pixels();
  auto also_first = first;
  first.reset();
  EXPECT_EQ(pool.usage().held, 1u) << "still held once";
  also_first.reset();
  EXPECT_EQ(pool.usage().held, 0u);
  EXPECT_EQ(pool.usage().spare, 1u);
  const auto second = pool.Copy(Info(8, 8), Fill(2));
  EXPECT_EQ(second->pixels(), memory);
  EXPECT_EQ(pool.usage().spare, 0u);
}

TEST(PicturePoolTest, NeverChangesAPictureThatIsHeld) {
  PicturePool pool("t-1");
  std::vector<std::shared_ptr<const Picture>> held;
  for (uint8_t value = 0; value < 10; ++value) {
    held.push_back(pool.Copy(Info(16, 16), Fill(value)));
  }
  for (uint8_t value = 0; value < 10; ++value) {
    EXPECT_TRUE(IsFilledWith(*held[value], value));
  }
}

TEST(PicturePoolTest, KeepsOnlyAFewBuffers) {
  PicturePool pool("t-1");
  std::vector<std::shared_ptr<const Picture>> held;
  for (int i = 0; i < 10; ++i) {
    held.push_back(pool.Copy(Info(16, 16), Fill(0)));
  }
  EXPECT_EQ(pool.usage().held, 10u);
  held.clear();
  EXPECT_EQ(pool.usage().held, 0u);
  EXPECT_EQ(pool.usage().spare, PicturePool::kMaxSpare);
}

TEST(PicturePoolTest, FreesBuffersOfAnOldSize) {
  PicturePool pool("t-1");
  auto old = pool.Copy(Info(16, 16), Fill(0));
  pool.Copy(Info(16, 16), Fill(0));
  EXPECT_EQ(pool.usage().spare, 1u);
  const auto now = pool.Copy(Info(8, 8), Fill(0));
  EXPECT_EQ(pool.usage().spare, 0u);
  old.reset();
  EXPECT_EQ(pool.usage().spare, 0u);
  EXPECT_EQ(pool.usage().held, 1u);
}

TEST(PicturePoolTest, MakesNoPictureWithoutPixels) {
  PicturePool pool("t-1");
  const auto fail = [](uint8_t*, size_t) { return false; };
  EXPECT_FALSE(pool.Copy(Info(8, 8), fail));
  EXPECT_EQ(pool.usage().held, 0u);
  EXPECT_FALSE(pool.Copy(Info(0, 8), Fill(0)));
  EXPECT_FALSE(pool.Copy(Info(8, -1), Fill(0)));
  PictureInfo narrow = Info(8, 8);
  narrow.stride = 31;
  EXPECT_FALSE(pool.Copy(narrow, Fill(0)));
}

TEST(PicturePoolTest, PicturesOutliveThePool) {
  std::optional<PicturePool> pool("t-1");
  const auto picture = pool->Copy(Info(16, 16), Fill(5));
  pool.reset();
  EXPECT_TRUE(IsFilledWith(*picture, 5));
}

// One on the card, which counts how often it is read.
class FakeCardPicture final : public CardPicture {
 public:
  explicit FakeCardPicture(std::atomic<int>& reads, bool is_fine = true)
      : works(is_fine), reads_(reads) {}

  bool Read(uint8_t* pixels, size_t size) override {
    ++reads_;
    std::fill_n(pixels, size, uint8_t{7});
    return works;
  }

  std::atomic<bool> works;

 private:
  std::atomic<int>& reads_;
};

TEST(PicturePoolTest, ReadsAPictureOnTheCardOnceAndOnlyIfSomebodyWantsIt) {
  PicturePool pool("t-1");
  std::atomic<int> reads = 0;
  auto card = std::make_shared<FakeCardPicture>(reads);
  const std::weak_ptr<CardPicture> place = card;
  const auto picture = pool.Keep(Info(16, 16), std::move(card));
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->size(), 1024u);
  EXPECT_EQ(reads, 0);
  EXPECT_EQ(pool.usage().held, 0u);
  EXPECT_FALSE(place.expired());
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i) {
    threads.emplace_back([&] { EXPECT_TRUE(IsFilledWith(*picture, 7)); });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
  EXPECT_EQ(reads, 1);
  EXPECT_EQ(pool.usage().held, 1u);
  EXPECT_TRUE(place.expired()) << "others can have it now";
}

TEST(PicturePoolTest, TriesAgainToReadFromTheCard) {
  PicturePool pool("t-1");
  std::atomic<int> reads = 0;
  const auto card = std::make_shared<FakeCardPicture>(reads, false);
  const auto picture = pool.Keep(Info(16, 16), card);
  EXPECT_EQ(picture->pixels(), nullptr);
  EXPECT_EQ(pool.usage().held, 0u);
  card->works = true;
  EXPECT_TRUE(IsFilledWith(*picture, 7));
  EXPECT_EQ(reads, 2);
}

TEST(PicturePoolTest, PicturesOnTheCardOutliveThePool) {
  std::optional<PicturePool> pool("t-1");
  std::atomic<int> reads = 0;
  const auto picture =
      pool->Keep(Info(16, 16), std::make_shared<FakeCardPicture>(reads));
  EXPECT_FALSE(pool->Keep(Info(0, 16), nullptr));
  pool.reset();
  EXPECT_TRUE(IsFilledWith(*picture, 7));
}

TEST(PicturePoolTest, MayBeUsedOnSeveralThreads) {
  PicturePool pool("t-1");
  std::vector<std::thread> threads;
  for (uint8_t value = 1; value <= 4; ++value) {
    threads.emplace_back([&pool, value] {
      for (int round = 0; round < 200; ++round) {
        const auto picture = pool.Copy(Info(16, 16 + round % 2), Fill(value));
        EXPECT_TRUE(IsFilledWith(*picture, value));
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
  EXPECT_EQ(pool.usage().held, 0u);
}

}  // namespace
}  // namespace t1000
