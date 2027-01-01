// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cards.h"

#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "fake_clock.h"
#include "fake_engine.h"

namespace t1000 {
namespace {

namespace fs = std::filesystem;
using Names = std::vector<std::string>;

class FindCardsTest : public testing::Test {
 protected:
  void SetUp() override { fs::create_directories(directory_); }
  void TearDown() override { fs::remove_all(directory_); }

  std::string Add(const std::string& name) {
    std::ofstream(directory_ / name) << "";
    return directory_ / name;
  }

  const fs::path directory_ =
      testing::TempDir() + "cards_test_" + std::to_string(getpid());
};

TEST_F(FindCardsTest, TakesTheRenderNodesInTheirOrder) {
  const std::string second = Add("renderD129");
  const std::string first = Add("renderD128");
  Add("card0");
  const FoundCards found = FindCards({}, directory_);
  EXPECT_EQ(found.nodes, (Names{first, second}));
  EXPECT_EQ(found.why_none, "");
  EXPECT_EQ(FindCards({true, second}, directory_).nodes, Names{second});
}

TEST_F(FindCardsTest, FollowsTheConfiguredLink) {
  const std::string node = Add("renderD129");
  fs::create_directory(directory_ / "by-path");
  const fs::path link = directory_ / "by-path/pci-0000:03:00.0-render";
  fs::create_symlink("../renderD129", link);
  const FoundCards found = FindCards({true, link}, directory_);
  EXPECT_EQ(found.nodes, Names{node}) << "Alloy takes nothing else";
  EXPECT_EQ(found.why_none, "");
}

TEST_F(FindCardsTest, TakesOnlyRenderNodes) {
  const std::string end = " does not lead to a render node like " +
                          (directory_ / "renderD128").string();
  fs::create_directory(directory_ / "more");
  for (const char* const name :
       {"card0", "renderD", "renderD12x", "more/renderD128"}) {
    const std::string node = Add(name);
    const FoundCards found = FindCards({true, node}, directory_);
    EXPECT_EQ(found.nodes, Names()) << name;
    EXPECT_EQ(found.why_none, node + end);
  }
  EXPECT_EQ(FindCards({}, directory_).nodes, Names());
}

TEST_F(FindCardsTest, SaysWhyThereIsNone) {
  const auto why = [this](const CardsConfig& config) {
    const FoundCards found = FindCards(config, directory_);
    EXPECT_EQ(found.nodes, Names());
    return found.why_none;
  };
  EXPECT_EQ(why({}), "there is no graphics card in " + directory_.string());
  EXPECT_EQ(FindCards({}, directory_ / "none").why_none,
            "there is no graphics card in " + (directory_ / "none").string());
  const std::string node = Add("renderD128");
  EXPECT_EQ(why({false, {}}), "graphics.card is \"none\"");
  EXPECT_EQ(why({true, directory_ / "renderD7"}),
            (directory_ / "renderD7").string() + ": No such file or directory");
  fs::permissions(node, fs::perms::none);
  if (geteuid() != 0) {  // Root may open everything.
    EXPECT_EQ(why({}), "this user may not open " + node +
                           " (on most systems the group \"render\" may)");
  }
}

class CardsTest : public testing::Test {
 protected:
  // Cards that cannot be opened, which is all that a test has everywhere.
  Cards Make(const Names& nodes) {
    return Cards(
        {nodes, ""},
        [this](const std::string& node) {
          opened_.push_back(node);
          return CardReader::Opened{nullptr, "broken"};
        },
        [this](const std::string& line) { told_.push_back(line); });
  }

  Names opened_;
  Names told_;
};

TEST_F(CardsTest, TriesEachCardOnceAndSaysSo) {
  Cards cards = Make({"a", "b"});
  cards.StartTrials(std::make_shared<TaskQueue>(), {});
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(opened_, (Names{"a", "b"}));
  EXPECT_EQ(told_, (Names{"the graphics card a: broken. New sessions try the "
                          "next one",
                          "the graphics card b: broken. New pages are drawn "
                          "on the CPU"}));
  EXPECT_EQ(cards.why_none(), "b: broken");
}

TEST_F(CardsTest, SaysAtOnceIfThereIsNone) {
  Cards cards({{}, "there is no graphics card"}, nullptr,
              [this](const std::string& line) { told_.push_back(line); });
  EXPECT_EQ(told_,
            Names{"pages are drawn on the CPU: there is no graphics card"});
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(cards.why_none(), "there is no graphics card");
}

TEST_F(CardsTest, DoesNotChooseOneThatASessionHasRefused) {
  Cards cards = Make({"a", "b"});
  cards.Refuse("b", "too old");
  cards.Refuse("b", "too old");
  EXPECT_EQ(told_.size(), 1u) << "several sessions may find out";
  cards.StartTrials(std::make_shared<TaskQueue>(), {});
  EXPECT_FALSE(cards.Choose());
  EXPECT_EQ(opened_, Names{"a"});
}

TEST_F(CardsTest, ForgivesASessionThatEndedForAnotherReason) {
  Cards cards = Make({"a", "b"});
  for (int i = 0; i < 3; ++i) {
    cards.HasEndedEarly("a", "refused");
  }
  cards.HasEndedEarly("a", "failed");
  cards.HasReadPicture("a");
  cards.HasEndedEarly("a", "failed");
  EXPECT_EQ(told_, Names());
  cards.StartTrials(std::make_shared<TaskQueue>(), {});
  EXPECT_EQ(opened_, (Names{"a", "b"}));
}

TEST_F(CardsTest, RefusesACardWithWhichSessionsKeepFailing) {
  Cards cards = Make({"a", "b"});
  cards.HasEndedEarly("a", "failed");
  cards.HasReadPicture("b");
  cards.HasEndedEarly("a", "failed");
  EXPECT_EQ(
      told_,
      Names{"the graphics card a: two sessions in a row ended "
            "before their first read picture. New sessions try the next one"});
  // That was not about this one.
  cards.HasEndedEarly("b", "failed");
  EXPECT_EQ(told_.size(), 1u);
  cards.StartTrials(std::make_shared<TaskQueue>(), {});
  EXPECT_EQ(opened_, Names{"b"});
}

TEST_F(CardsTest, PreparationIsNotAReadPicture) {
  Cards cards = Make({"a"});
  // Preparation no longer reports success to Cards at all.
  cards.HasEndedEarly("a", "failed");
  cards.HasEndedEarly("a", "failed");
  EXPECT_FALSE(told_.empty())
      << "preparation cannot forgive a card without a read picture";
}

TEST_F(CardsTest, WaitersRunOnlyAfterSelectionHasFinished) {
  Cards cards = Make({"a", "b"});
  Names order;
  cards.WhenReady([&] { order.push_back("first"); });
  cards.WhenReady([&] { order.push_back("second"); });
  EXPECT_FALSE(cards.ready());
  EXPECT_TRUE(order.empty());
  EXPECT_FALSE(cards.Choose());
  EXPECT_TRUE(opened_.empty());
  cards.StartTrials(std::make_shared<TaskQueue>(), {});
  EXPECT_TRUE(cards.ready());
  EXPECT_EQ(opened_, (Names{"a", "b"}));
  EXPECT_EQ(order, (Names{"first", "second"}));
  cards.WhenReady([&] { order.push_back("third"); });
  EXPECT_EQ(order, (Names{"first", "second", "third"}));
}

TEST(CardSessionHealthTest, FailureBeforeCleanupIsStillAnEarlyFailure) {
  CardSessionHealth health;
  health.EngineFailed();
  health.EndRequested();  // SessionManager reacts to FAILED with Close.
  health.EndRequested();  // Its forced teardown must not change the origin.
  EXPECT_TRUE(health.EndedEarly());
}

TEST(CardSessionHealthTest, AnIntentionalStopDoesNotBlameTheCard) {
  CardSessionHealth health;
  health.EndRequested();
  health.EngineFailed();  // Even a failed teardown was requested first.
  EXPECT_FALSE(health.EndedEarly());
}

TEST(CardSessionHealthTest, OnlyAReadPictureMakesASessionSuccessful) {
  CardSessionHealth health;
  EXPECT_TRUE(health.EndedEarly());
  EXPECT_TRUE(health.ReadPicture());
  EXPECT_FALSE(health.ReadPicture());
  health.EngineFailed();
  EXPECT_FALSE(health.EndedEarly());
}

class TrialPicture final : public CardPicture {
 public:
  explicit TrialPicture(int stage) : stage_(stage) {}
  bool Read(uint8_t* pixels, size_t size) override {
    if (size != 64 * 64 * 4 || stage_ < 0) {
      return false;
    }
    std::fill_n(pixels, size, 0);
    const std::array<std::array<uint8_t, 4>, 4> colors = {
        {{60, 30, 200, 255},
         {70, 160, 20, 255},
         stage_ == 2 ? std::array<uint8_t, 4>{255, 255, 255, 255}
                     : std::array<uint8_t, 4>{220, 80, 40, 255},
         {10, 210, 250, 255}}};
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        const auto& color = colors[2 * (y / 32) + x / 32];
        std::copy(color.begin(), color.end(), pixels + 4 * (64 * y + x));
      }
    }
    if (stage_ == 0) {
      std::fill_n(pixels, size, 255);
    }
    return true;
  }

 private:
  const int stage_;
};

class CardTrialTest : public testing::Test {
 protected:
  void TearDown() override {
    if (trial_) {
      trial_->Cancel();
    }
  }
  void Start() {
    trial_ = CardTrial::Start(
        core_,
        [this](std::weak_ptr<EngineSessionEvents> events) {
          return engine_.StartSession({.allow_unprotected = true}, events);
        },
        [this](const std::string& error) {
          EXPECT_FALSE(result_);
          result_ = error;
        });
  }
  FakeEngineSession& session() { return *engine_.sessions.at(0); }
  void OpenPage() {
    session().events()->OnPrepared({}, {"gpu_pictures"});
    EXPECT_FALSE(result_);
    session().events()->OnStateChanged("ACTIVE");
    session().events()->OnViewReady(1);
    session().events()->OnNavigationComplete(1, 1, 9, 200);
  }
  void Picture(int stage,
               uint64_t document = 9,
               bool card = true,
               int width = 64) {
    PictureInfo info;
    info.document = document;
    info.width = width;
    info.height = 64;
    info.stride = 4u * width;
    auto picture = std::make_shared<TrialPicture>(stage);
    if (card) {
      session().streams.at(0)->OnCardPicture(info, picture);
    } else {
      session().streams.at(0)->OnPicture(
          info, [picture](uint8_t* pixels, size_t size) {
            return picture->Read(pixels, size);
          });
    }
    core_->RunDue();
  }
  void Pass(std::chrono::seconds duration) {
    clock_.Advance(duration);
    core_->RunDue();
  }
  void Expire() { Pass(std::chrono::seconds(10)); }
  FakeClock clock_;
  std::shared_ptr<TaskQueue> core_ =
      std::make_shared<TaskQueue>(clock_.AsClock());
  FakeEngine engine_;
  std::shared_ptr<CardTrial> trial_;
  std::optional<std::string> result_;
};

TEST_F(CardTrialTest, APreparedGuestThatDiesHasNotPassed) {
  Start();
  OpenPage();
  session().events()->OnClosed("failed");
  EXPECT_EQ(result_, "the engine crashed in the trial");
  Expire();
  EXPECT_EQ(result_, "the engine crashed in the trial");
}

TEST_F(CardTrialTest, AGuestThatDiesBeforePreparationHasNotPassed) {
  Start();
  session().events()->OnClosed("failed");
  EXPECT_EQ(result_, "the engine crashed in the trial");
}

TEST_F(CardTrialTest, ReadsColorsAndMotionThenWaitsForGuestCleanup) {
  Start();
  OpenPage();
  Picture(0, 8);  // An old document cannot fail or pass the trial.
  Picture(1);
  EXPECT_NE(session().calls.back(), "terminate");
  Picture(1);
  EXPECT_FALSE(result_);
  Picture(2);
  EXPECT_EQ(session().calls.back(), "terminate");
  EXPECT_FALSE(result_) << "the guest has not been reaped";
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_EQ(*result_, "");
  Expire();
}

TEST_F(CardTrialTest, GoodPicturesDoNotForgiveAFailedFinalCallback) {
  Start();
  OpenPage();
  Picture(1);
  Picture(2);
  session().events()->OnClosed("failed");
  EXPECT_EQ(result_, "the engine crashed in the trial");
}

TEST_F(CardTrialTest, BlankAndWrongSizeCanBeFollowedByBothGoodStages) {
  Start();
  OpenPage();
  Picture(0);
  EXPECT_NE(session().calls.back(), "terminate");
  Picture(1, 9, true, 63);
  EXPECT_NE(session().calls.back(), "terminate");
  Picture(1);
  Picture(2);
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_EQ(*result_, "");
}

TEST_F(CardTrialTest, PersistentWrongColorsFailAtThePictureDeadline) {
  Start();
  OpenPage();
  Picture(0);
  EXPECT_NE(session().calls.back(), "terminate");
  Pass(std::chrono::seconds(2));
  Picture(0);
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture had wrong colors in the trial");
}

TEST_F(CardTrialTest,
       AWrongPictureBetweenTheTwoGoodStagesDoesNotRefuseTheCard) {
  Start();
  OpenPage();
  Picture(1);
  Picture(0);
  EXPECT_NE(session().calls.back(), "terminate");
  Picture(2);
  session().events()->OnClosed("closed");
  ASSERT_TRUE(result_);
  EXPECT_EQ(*result_, "");
}

TEST_F(CardTrialTest, AnUnreadablePictureCanBeFollowedByBothGoodStages) {
  Start();
  OpenPage();
  Picture(-1);
  EXPECT_NE(session().calls.back(), "terminate");
  Picture(1);
  Picture(2);
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "");
  Expire();
}

TEST_F(CardTrialTest, TheLastBadPictureReasonWinsAtThePictureDeadline) {
  Start();
  OpenPage();
  Picture(0);
  Pass(std::chrono::seconds(2));
  Picture(-1);
  Picture(1);  // Good evidence does not erase the last bad reason.
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture could not be read in the trial");
}

TEST_F(CardTrialTest, WrongColorsCanReplaceAnUnreadablePictureReason) {
  Start();
  OpenPage();
  Picture(-1);
  Pass(std::chrono::seconds(2));
  Picture(0);
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture had wrong colors in the trial");
}

TEST_F(CardTrialTest, LateBadPicturesCannotExtendTheOverallDeadline) {
  Start();
  OpenPage();
  Pass(std::chrono::seconds(8));
  Picture(0);
  Pass(std::chrono::seconds(1));
  Picture(-1);
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture could not be read in the trial");
  Pass(std::chrono::seconds(2));  // No second completion at the picture limit.
}

TEST_F(CardTrialTest, ALateStillPictureCannotExtendTheOverallDeadline) {
  Start();
  OpenPage();
  Pass(std::chrono::seconds(8));
  Picture(1);
  Pass(std::chrono::seconds(1));
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the engine hung in the trial");
}

TEST_F(CardTrialTest, OnlyTheLoadedDocumentStartsThePictureDeadline) {
  Start();
  OpenPage();
  Picture(0, 8);
  Pass(std::chrono::seconds(4));
  EXPECT_FALSE(result_);
  Picture(-1);
  Pass(std::chrono::seconds(2));
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture could not be read in the trial");
}

TEST_F(CardTrialTest, BadPicturesDoNotHideACrash) {
  Start();
  OpenPage();
  Picture(0);
  session().events()->OnClosed("failed");
  EXPECT_EQ(result_, "the engine crashed in the trial");
  Expire();
}

TEST_F(CardTrialTest, BadPicturesDoNotDelayASoftwareFallback) {
  Start();
  OpenPage();
  Picture(0);
  Picture(1, 9, false);
  EXPECT_EQ(session().calls.back(), "terminate");
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine used the CPU in the trial");
  Expire();
}

TEST_F(CardTrialTest, ThePictureDeadlineDoesNotShortenTerminalTeardown) {
  Start();
  OpenPage();
  Picture(0);
  Picture(1);
  Picture(2);
  Pass(std::chrono::seconds(3));
  EXPECT_FALSE(result_) << "terminal teardown still has the overall deadline";
  session().events()->OnClosed("failed");
  EXPECT_EQ(result_, "the engine crashed in the trial");
  Expire();
}

TEST_F(CardTrialTest, BadEvidenceDoesNotReplaceAHungTeardown) {
  Start();
  OpenPage();
  Picture(0);
  Picture(1);
  Picture(2);
  Expire();
  EXPECT_EQ(result_, "the engine hung in the trial");
}

TEST_F(CardTrialTest, DestructionCancelsAPendingPictureTrial) {
  Start();
  OpenPage();
  Picture(0);
  session().streams.clear();  // Release the view's shared ownership.
  trial_.reset();
  EXPECT_EQ(session().calls.back(), "terminate");
  Expire();
  EXPECT_FALSE(result_);
}

TEST_F(CardTrialTest, EndsAHungGuestEvenWithoutItsFinalCallback) {
  Start();
  Expire();
  EXPECT_EQ(result_, "the engine hung in the trial");
  EXPECT_EQ(session().calls.back(), "terminate");
}

TEST_F(CardTrialTest, AStillPictureIsNotMotion) {
  Start();
  OpenPage();
  Picture(1);
  Pass(std::chrono::seconds(2));
  Picture(1);
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the engine hung in the trial");
}

TEST_F(CardTrialTest, RefusesWrongColorsAtThePictureDeadline) {
  Start();
  OpenPage();
  Picture(0);
  Pass(std::chrono::seconds(2));
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture had wrong colors in the trial");
}

TEST_F(CardTrialTest, RefusesUnreadablePicturesAtThePictureDeadline) {
  Start();
  OpenPage();
  Picture(-1);
  Pass(std::chrono::seconds(2));
  EXPECT_FALSE(result_);
  Pass(std::chrono::seconds(1));
  EXPECT_EQ(result_, "the picture could not be read in the trial");
}

TEST_F(CardTrialTest, DoesNotCreditASoftwareFallback) {
  Start();
  OpenPage();
  Picture(1, 9, false);
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine used the CPU in the trial");
}

TEST_F(CardTrialTest, CancellationEndsTheTrialAndIgnoresLateFrames) {
  Start();
  OpenPage();
  auto stream = session().streams.at(0);
  auto events = session().events();
  Picture(0);
  trial_->Cancel();
  EXPECT_EQ(result_, "T1000 stopped during the trial");
  Picture(1);
  Picture(2);
  events->OnClosed("closed");
  Expire();
}

TEST_F(CardTrialTest, RejectedStartDoesNotWaitForTheDeadline) {
  engine_.starts = false;
  Start();
  EXPECT_EQ(result_, "the engine could not start the trial");
}

TEST_F(CardTrialTest, MissingCapabilityExplainsTheFallback) {
  Start();
  ProtectionReached protection;
  protection.limits = R"({"gpu_pictures":"not available"})";
  session().events()->OnPrepared(protection, {});
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "not available");
}

TEST_F(CardTrialTest, RefusedAcceptanceEndsTheTrial) {
  Start();
  session().accepts = false;
  session().events()->OnPrepared({}, {"gpu_pictures"});
  session().events()->OnClosed("refused");
  EXPECT_EQ(result_, "the engine refused the trial");
}

TEST_F(CardTrialTest, RefusedViewEndsTheTrial) {
  Start();
  session().creates_views = false;
  session().events()->OnStateChanged("ACTIVE");
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine could not draw the trial");
}

TEST_F(CardTrialTest, RefusedNavigationEndsTheTrial) {
  Start();
  session().accepts_urls = false;
  OpenPage();
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine could not load the trial");
}

TEST_F(CardTrialTest, FailedNavigationEndsTheTrial) {
  Start();
  OpenPage();
  session().events()->OnNavigationComplete(1, 1, 9, -2);
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine could not load the trial");
}

TEST_F(CardTrialTest, AClosedViewEndsTheTrial) {
  Start();
  OpenPage();
  session().events()->OnViewClosed(1, "failed");
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine lost the trial page");
}

TEST_F(CardTrialTest, GraphicsFallbackCannotPassAsASuccess) {
  Start();
  session().events()->OnGraphics({});
  session().events()->OnClosed("closed");
  EXPECT_EQ(result_, "the engine used the CPU in the trial");
}

TEST_F(CardTrialTest, TeardownIsBoundedToo) {
  Start();
  OpenPage();
  Picture(1);
  Picture(2);
  Expire();
  EXPECT_EQ(result_, "the engine hung in the trial");
}

TEST(CardTrialPictureTest, ChecksSizeSurfaceAndReadResult) {
  PictureInfo info;
  info.width = info.height = 64;
  info.stride = 256;
  TrialPicture picture(1);
  const PixelReader read = [&picture](uint8_t* pixels, size_t size) {
    return picture.Read(pixels, size);
  };
  EXPECT_EQ(ReadCardTrialPicture(info, read), 1);
  info.surface = Surface::kDropDown;
  EXPECT_EQ(ReadCardTrialPicture(info, read), -1);
  info.surface = Surface::kPage;
  info.width = 63;
  EXPECT_EQ(ReadCardTrialPicture(info, read), -1);
  info.width = 64;
  info.stride = 255;
  EXPECT_EQ(ReadCardTrialPicture(info, read), -1);
  EXPECT_TRUE(CardTrialPage().starts_with("data:text/html;base64,"));
}

TEST(ReasonAgainstCardTest, IsWhatAlloySays) {
  EXPECT_EQ(ReasonAgainstCard(R"({"gpu_pictures": "no such node"})"),
            "no such node");
  for (const char* const limits :
       {"", "no JSON", "[]", "{}", R"({"gpu_pictures": false})",
        R"({"gpu_pictures": {"why": "x"}})", R"({"gpu_pictures": null})"}) {
    EXPECT_EQ(ReasonAgainstCard(limits), "the browser does not say why")
        << limits;
  }
}

// 4x2 pixels with a plane for the pixels and a small one beside them.
class IsReadableTest : public testing::Test {
 protected:
  void SetUp() override {
    image_.format = 0x34325241;  // "AR24"
    image_.width = 4;
    image_.height = 2;
    image_.planes.push_back({Memory(64 + 32 + 16), 32, 64});
    image_.planes.push_back({Memory(24), 8, 16});
  }

  static UniqueFd Memory(off_t size) {
    UniqueFd memory(memfd_create("cards_test", MFD_CLOEXEC));
    EXPECT_EQ(ftruncate(memory.get(), size), 0);
    return memory;
  }

  bool Reads(size_t size = 32) const { return IsReadable(image_, size); }

  CardImage image_;
};

TEST_F(IsReadableTest, TakesPlanesThatFitIntoTheirMemory) {
  EXPECT_TRUE(Reads());
  image_.planes.pop_back();
  EXPECT_TRUE(Reads());
}

TEST_F(IsReadableTest, RefusesAnotherSizeOrFormat) {
  EXPECT_FALSE(Reads(31));
  image_.format = 0;
  EXPECT_FALSE(Reads());
}

TEST_F(IsReadableTest, RefusesPixelsBeyondTheirMemory) {
  image_.planes[0].memory = Memory(64 + 32 + 15);
  EXPECT_FALSE(Reads()) << "the last row";
  image_.planes[0].memory = Memory(1000);
  image_.planes[0].stride = 15;
  EXPECT_FALSE(Reads()) << "rows that overlap";
  image_.planes[0].stride = 32;
  image_.height = 1 << 28;
  EXPECT_FALSE(Reads(size_t{16} << 28));
}

TEST_F(IsReadableTest, RefusesAnyPlaneBeyondItsMemory) {
  CardImage::Plane& other = image_.planes[1];
  other.stride = 9;
  EXPECT_FALSE(Reads());
  other.stride = 0;
  EXPECT_FALSE(Reads());
  other.stride = 8;
  for (const uint64_t offset : {uint64_t{24}, uint64_t{25}, ~uint64_t{0}}) {
    other.offset = offset;
    EXPECT_FALSE(Reads()) << offset;
  }
  other.offset = 0;
  EXPECT_TRUE(Reads());
  other.memory = UniqueFd();
  EXPECT_FALSE(Reads());
}

TEST(CardReaderTest, SaysWhyItCannotUseANode) {
  EXPECT_EQ(CardReader::Open("/none").error, "No such file or directory");
  const std::string file =
      testing::TempDir() + "card_reader_test_" + std::to_string(getpid());
  std::ofstream(file) << "";
  EXPECT_EQ(CardReader::Open(file).error, "is not a device");
  fs::remove(file);
  EXPECT_FALSE(CardReader::Open("/dev/null").reader);
}

}  // namespace
}  // namespace t1000
