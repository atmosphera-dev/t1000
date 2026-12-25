// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pictures of real Alloy guests, without the session manager.
#include "engine/engine.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "processes.h"

namespace t1000 {
namespace {

// Only a stuck test waits this long.
constexpr std::chrono::seconds kPatience{90};
constexpr EngineViewId kView = 1;

using Color = std::array<int, 4>;

Color ColorAt(const Picture& picture, int x, int y) {
  const uint8_t* const pixel =
      picture.pixels() + picture.info().stride * y + size_t{4} * x;
  return {pixel[2], pixel[1], pixel[0], pixel[3]};
}

// Opens one page in one view and keeps all pictures of it.
class OnePage final : public EngineSessionEvents,
                      public EngineViewStream,
                      public std::enable_shared_from_this<OnePage> {
 public:
  explicit OnePage(std::string url) : url_(std::move(url)) {}

  void Start(Engine& engine, const ViewSize& size) {
    size_ = size;
    session_ = engine.StartSession({}, weak_from_this());
  }
  void Close() { session_->Close(); }

  void OnPrepared(const ProtectionReached&,
                  const std::vector<std::string>&) override {
    session_->Accept();
  }
  void OnStateChanged(const std::string& state) override {
    if (state == kEngineStateActive) {
      session_->CreateView(kView, size_, shared_from_this());
    }
  }
  void OnClosed(const std::string& reason) override {
    std::lock_guard lock(mutex_);
    close_reason_ = reason;
    changed_.notify_all();
  }
  void OnViewReady(EngineViewId view) override {
    session_->Navigate(view, url_);
  }
  void OnViewClosed(EngineViewId, const std::string&) override {}
  void OnTitleChanged(EngineViewId, uint64_t, const std::string&) override {}
  void OnNavigationComplete(EngineViewId,
                            uint64_t,
                            uint64_t document,
                            int) override {
    std::lock_guard lock(mutex_);
    document_ = document;
    changed_.notify_all();
  }

  void OnGeometry(uint64_t generation, const ViewSize& size) override {
    generation_ = generation;
    configured_ = size;
  }
  void OnDropDown(const std::optional<ViewRect>&) override {}
  void OnPicture(const PictureInfo& info, const PixelReader& read) override {
    EXPECT_EQ(info.generation, generation_);
    EXPECT_EQ(info.scale, configured_.scale);
    std::lock_guard lock(mutex_);
    pictures_.push_back(pool_.Copy(info, read));
    EXPECT_TRUE(pictures_.back());
    changed_.notify_all();
  }

  // A picture of the page once it has loaded and is no longer white, or null if
  // the session ended.
  std::shared_ptr<const Picture> WaitForPicture() {
    std::unique_lock lock(mutex_);
    std::shared_ptr<const Picture> found;
    changed_.wait_for(lock, kPatience, [&] {
      for (const auto& picture : pictures_) {
        if (document_ != 0 && picture->info().document == document_ &&
            ColorAt(*picture, 0, 0) != Color{255, 255, 255, 255}) {
          found = picture;
        }
      }
      return found || !close_reason_.empty();
    });
    return found;
  }

  std::string WaitForClose() {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, kPatience, [&] { return !close_reason_.empty(); });
    return close_reason_;
  }

 private:
  const std::string url_;
  ViewSize size_;
  std::shared_ptr<EngineSession> session_;
  uint64_t generation_ = 0;  // This and the next on the stream's thread.
  ViewSize configured_;
  std::mutex mutex_;
  std::condition_variable changed_;
  // Everything below is guarded by |mutex_|.
  PicturePool pool_{"tab"};
  uint64_t document_ = 0;
  std::string close_reason_;
  std::vector<std::shared_ptr<const Picture>> pictures_;
};

TEST(AlloyEngineTest, CopiesThePicturesOfAPageAtItsSizeAndScale) {
  ASSERT_TRUE(CheckAlloyAbi().matches);
  PageServer server;
  const auto page = std::make_shared<OnePage>(server.Url("/quarters"));
  std::shared_ptr<const Picture> picture;
  {
    CoreThread core;
    AlloyEngine engine(core.queue());
    core.queue()->Post([&] { page->Start(engine, {400, 300, 2}); });
    picture = page->WaitForPicture();
    core.queue()->Post([&] { page->Close(); });
    // "failed" without a picture may be the known problem in
    // docs/DEVELOPMENT.md.
    EXPECT_EQ(page->WaitForClose(), "closed");
  }
  EXPECT_TRUE(Children().empty());
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->tab(), "tab");
  EXPECT_EQ(picture->info().surface, Surface::kPage);
  ASSERT_EQ(picture->info().width, 800);
  ASSERT_EQ(picture->info().height, 600);
  EXPECT_EQ(picture->info().scale, 2);
  EXPECT_GT(picture->info().sequence, 0u);
  EXPECT_EQ(ColorAt(*picture, 200, 150), (Color{200, 30, 60, 255}));
  EXPECT_EQ(ColorAt(*picture, 600, 150), (Color{20, 160, 70, 255}));
  EXPECT_EQ(ColorAt(*picture, 200, 450), (Color{40, 80, 220, 255}));
  EXPECT_EQ(ColorAt(*picture, 600, 450), (Color{250, 210, 10, 255}));
}

}  // namespace
}  // namespace t1000
