// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pictures of real Alloy guests, without the session manager.
#include "engine/engine.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "processes.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

constexpr EngineViewId kView = 1;

// Opens one page in one view and keeps the latest picture of it.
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
    picture_ = pool_.Copy(info, read);
    EXPECT_TRUE(picture_);
    ++count_;
    changed_.notify_all();
  }

  // Like TabFeed, this reads it only when somebody looks at it.
  void OnCardPicture(const PictureInfo& info,
                     std::shared_ptr<CardPicture> card) override {
    std::lock_guard lock(mutex_);
    picture_ = pool_.Keep(info, std::move(card));
    ++count_;
    ++from_card_;
    changed_.notify_all();
  }
  void OnGraphics(const Graphics& graphics) override {
    std::lock_guard lock(mutex_);
    graphics_ = graphics;
  }

  Graphics graphics() {
    std::lock_guard lock(mutex_);
    return graphics_;
  }
  // So many pictures so far, of the card and of the CPU.
  std::pair<size_t, size_t> Count() {
    std::lock_guard lock(mutex_);
    return {from_card_, count_ - from_card_};
  }
  // Until so many more have come from the card. False if they do not come, also
  // because the session has ended.
  bool WaitForCard(size_t more) {
    std::unique_lock lock(mutex_);
    const size_t wanted = from_card_ + more;
    changed_.wait_for(lock, kPatience, [&] {
      return from_card_ >= wanted || !close_reason_.empty();
    });
    return from_card_ >= wanted;
  }

  // A picture of the page once it has loaded and is no longer white, or null if
  // the session ended.
  std::shared_ptr<const Picture> WaitForPicture() {
    std::unique_lock lock(mutex_);
    std::shared_ptr<const Picture> found;
    changed_.wait_for(lock, kPatience, [&] {
      if (document_ != 0 && picture_ &&
          picture_->info().document == document_ &&
          ColorAt(*picture_, 0, 0) != Color{255, 255, 255, 255}) {
        found = picture_;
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
  Graphics graphics_;
  size_t count_ = 0;      // Of pictures so far.
  size_t from_card_ = 0;  // Of these.
  uint64_t document_ = 0;
  std::string close_reason_;
  std::shared_ptr<const Picture> picture_;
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

// Only on a machine with a graphics card that works for this user.
class CardTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(CheckAlloyAbi().matches);
    // Opening an EGL reader alone does not prove that a guest can draw on it.
    const auto page = Open(engine_, "<body style='background:red'>");
    ASSERT_TRUE(page->WaitForPicture());
    if (page->graphics().card.empty()) {
      GTEST_SKIP() << page->graphics().why_cpu;
    }
    core_.queue()->Post([page] { page->Close(); });
    ASSERT_EQ(page->WaitForClose(), "closed");
    pages_.clear();
  }

  void TearDown() override {
    for (const auto& page : pages_) {
      core_.queue()->Post([page] { page->Close(); });
    }
    for (const auto& page : pages_) {
      EXPECT_EQ(page->WaitForClose(), "closed");
    }
    core_.Stop();
    EXPECT_TRUE(Children().empty());
  }

  std::shared_ptr<OnePage> Open(Engine& engine, const std::string& html) {
    const std::string path = "/page" + std::to_string(pages_.size());
    server_.SetPage(path,
                    "<!doctype html><style>body{margin:0}</style>" + html);
    pages_.push_back(std::make_shared<OnePage>(server_.Url(path)));
    core_.queue()->Post([page = pages_.back(), &engine] {
      page->Start(engine, {400, 300, 1});
    });
    return pages_.back();
  }

  std::vector<std::string> told_;  // Written on the core thread.
  CoreThread core_;
  AlloyEngine engine_{core_.queue(), "", {}, [this](const std::string& line) {
                        told_.push_back(line);
                      }};
  PageServer server_;
  std::vector<std::shared_ptr<OnePage>> pages_;
};

// How far the most different of all bytes are from each other.
int LargestDifference(const Picture& a, const Picture& b) {
  if (a.size() != b.size()) {
    ADD_FAILURE() << "not of the same size";
    return 255;
  }
  int largest = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    largest = std::max(largest, std::abs(a.pixels()[i] - b.pixels()[i]));
  }
  return largest;
}

TEST_F(CardTest, DrawsTheSameAsTheCpu) {
  AlloyEngine without(core_.queue(), "", {.enabled = false});
  const std::string html = R"html(<body style="background:#123456">
<div style="width:200px;height:50px;background:#ff0000"></div>
<div style="width:200px;height:50px;background:rgba(0,255,0,0.5)"></div>
<div style="width:200px;height:50px;background:#0000ff"></div>
<div style="width:400px;height:50px;background:linear-gradient(90deg,#000,#fff)">
</div>)html";
  const auto card = Open(engine_, html);
  const auto cpu = Open(without, html);
  const auto from_card = card->WaitForPicture();
  const auto from_cpu = cpu->WaitForPicture();
  ASSERT_TRUE(from_card);
  ASSERT_TRUE(from_cpu);
  EXPECT_EQ(ColorAt(*from_card, 10, 10), (Color{255, 0, 0, 255}));
  EXPECT_EQ(ColorAt(*from_card, 10, 110), (Color{0, 0, 255, 255}));
  EXPECT_EQ(ColorAt(*from_card, 390, 290), (Color{0x12, 0x34, 0x56, 255}));
  // A card may round in another way.
  EXPECT_LE(LargestDifference(*from_card, *from_cpu), 2);
  EXPECT_NE(card->graphics().card, "");
  EXPECT_EQ(cpu->graphics().card, "");
  EXPECT_EQ(cpu->graphics().why_cpu, "graphics.card is \"none\"");
  EXPECT_EQ(card->Count().second, 0u);
  EXPECT_EQ(cpu->Count().first, 0u);
}

TEST_F(CardTest, DrawsWebGl) {
  const auto page = Open(engine_, R"(<canvas id=c width=400 height=300></canvas>
<script>const gl = c.getContext('webgl');gl.clearColor(0, 1, 0, 1);
gl.clear(gl.COLOR_BUFFER_BIT)</script>)");
  const auto picture = page->WaitForPicture();
  ASSERT_TRUE(picture);
  EXPECT_EQ(ColorAt(*picture, 200, 150), (Color{0, 255, 0, 255}));
}

// A page that never stands still.
constexpr const char* kMoving = R"(<body style="background:#101010"><p>Moving
<script>let n = 0;(function next() {document.body.style.background =
`rgb(${++n % 200 + 16}, 0, 0)`;requestAnimationFrame(next)})()</script>)";

TEST_F(CardTest, GoesOnIfTheProcessThatDrawsIsKilled) {
  const auto page = Open(engine_, kMoving);
  ASSERT_TRUE(page->WaitForPicture());
  EXPECT_EQ(KillDrawer(Children().at(0)), 1u);
  // Those that were on their way are here by then.
  EXPECT_TRUE(page->WaitForCard(30));
  EXPECT_EQ(told_, std::vector<std::string>{"pages are drawn on the graphics "
                                            "card " +
                                            page->graphics().card});
}

TEST_F(CardTest, ServesManySessionsAtOnce) {
  constexpr int kSessions = 20;
  for (int i = 0; i < kSessions; ++i) {
    Open(engine_, kMoving);
  }
  for (const auto& page : pages_) {
    ASSERT_TRUE(page->WaitForPicture());
    EXPECT_NE(page->graphics().card, "");
  }
  // All of them go on.
  for (const auto& page : pages_) {
    EXPECT_TRUE(page->WaitForCard(5));
  }
}

}  // namespace
}  // namespace t1000
