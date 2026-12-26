// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/session_files.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "print_files.h"

namespace t1000 {
namespace {

const Caller kPerson{"Ann", CallerKind::kPerson};

constexpr EngineViewId kView = 1;
constexpr EngineViewId kOtherView = 2;
constexpr uint64_t kLimit = 100;

using Details = std::map<std::string, std::string>;

// What a page was told.
struct Answers {
  int count = 0;
  std::optional<PickedFiles> last;
};

class SessionFilesTest : public testing::Test {
 protected:
  void SetUp() override {
    files_.AddTab(kView, "tab");
    files_.AddTab(kOtherView, "other");
  }

  void Offer(uint64_t request,
             PickerKind kind = PickerKind::kFile,
             EngineViewId view = kView) {
    PickerOffer offer;
    offer.kind = kind;
    offer.accept = {"image/*", ".pdf"};
    files_.OnFilePicker(view, request, offer,
                        [this](const std::optional<PickedFiles>& picked) {
                          ++answers_.count;
                          answers_.last = picked;
                        });
  }

  void ExpectNotice(const std::string& kind,
                    const std::string& tab,
                    const Details& details) {
    ASSERT_FALSE(notices_.empty());
    EXPECT_EQ(notices_.back().kind, kind);
    EXPECT_EQ(notices_.back().tab, tab);
    EXPECT_EQ(notices_.back().details, details);
  }

  static ClipboardOffer OfferOf(ClipboardBuffer buffer,
                                const ClipboardContents& contents) {
    ClipboardOffer offer;
    offer.buffer = buffer;
    for (const auto& [format, bytes] : contents.formats) {
      offer.formats.push_back(format);
      offer.size += bytes.size();
    }
    return offer;
  }

  // What an engine does with a page's write.
  void Write(EngineViewId view,
             ClipboardBuffer buffer,
             const ClipboardContents& contents) {
    const ClipboardOffer offer = OfferOf(buffer, contents);
    if (const auto start = files_.OnClipboardOffer(view, offer)) {
      EXPECT_TRUE(files_.OnClipboardWrite(view, offer, contents, *start));
    }
  }

  static ClipboardContents Text(const std::string& text) {
    return {{{"text/plain", text}}, ""};
  }

  Answers answers_;
  std::vector<PageNotice> notices_;
  int clipboard_changes_ = 0;
  uint64_t period_ = 0;
  SessionFiles files_{
      kLimit,
      {[this] { return period_; }, [this](EngineViewId) { return period_; },
       [this](PageNotice notice) { notices_.push_back(notice); },
       [this] { ++clipboard_changes_; }}};
};

TEST_F(SessionFilesTest, TellsOfADownloadFromStartToEnd) {
  EXPECT_TRUE(files_.OnDownload(kView, "key", {"a.txt", "text/plain", "u"}));
  ExpectNotice("download.started", "tab",
               {{"download", "1"}, {"name", "a.txt"}, {"type", "text/plain"}});
  EXPECT_TRUE(files_.OnDownloadResized("key", 0));
  EXPECT_TRUE(files_.OnDownloadBytes("key", 0, "hello"));
  EXPECT_EQ(files_.DownloadSize("key"), 5u);
  EXPECT_EQ(files_.DownloadBytes("key", 1, 2), "el");
  EXPECT_EQ(notices_.size(), 1u);
  EXPECT_TRUE(files_.OnDownloadComplete("key"));
  ExpectNotice("download.ended", "tab",
               {{"download", "1"},
                {"name", "a.txt"},
                {"type", "text/plain"},
                {"state", "complete"},
                {"size", "5"}});
  EXPECT_FALSE(files_.DownloadSize("key"));
  EXPECT_EQ(files_.ReadDownload(kPerson, 1, 0, 10).bytes, "hello");
}

TEST_F(SessionFilesTest, TellsOnceWhyADownloadFailed) {
  const std::vector<std::pair<DownloadFailure, std::string>> reasons = {
      {DownloadFailure::kInterrupted, "interrupted"},
      {DownloadFailure::kCancelled, "cancelled"},
      {DownloadFailure::kPageGone, "page-gone"}};
  for (const auto& [failure, name] : reasons) {
    notices_.clear();
    files_.OnDownload(kView, name, {});
    files_.OnDownloadFailed(name, failure);
    files_.OnDownloadFailed(name, DownloadFailure::kPageGone);
    ASSERT_EQ(notices_.size(), 2u);
    EXPECT_EQ(notices_[1].details["state"], "failed");
    EXPECT_EQ(notices_[1].details["reason"], name);
  }
}

TEST_F(SessionFilesTest, TellsOnceThatADownloadIsTooLarge) {
  files_.OnDownload(kView, "key", {});
  EXPECT_FALSE(files_.OnDownloadBytes("key", 0, std::string(kLimit + 1, 'x')));
  EXPECT_FALSE(files_.OnDownloadBytes("key", 0, "x"));
  EXPECT_FALSE(files_.OnDownloadResized("key", 0));
  EXPECT_FALSE(files_.OnDownloadComplete("key"));
  files_.OnDownloadFailed("key", DownloadFailure::kInterrupted);
  ASSERT_EQ(notices_.size(), 2u);
  EXPECT_EQ(notices_[1].details["reason"], "too-large");
  files_.OnDownload(kView, "other", {});
  EXPECT_FALSE(files_.OnDownloadResized("other", kLimit + 1));
  EXPECT_EQ(notices_.back().details["reason"], "too-large");
}

TEST_F(SessionFilesTest, RemovesDownloads) {
  files_.OnDownload(kView, "done", {});
  files_.OnDownloadBytes("done", 0, std::string(kLimit, 'x'));
  files_.OnDownloadComplete("done");
  EXPECT_FALSE(files_.RemoveDownload(kPerson, 2));
  EXPECT_TRUE(files_.RemoveDownload(kPerson, 1));
  EXPECT_FALSE(files_.RemoveDownload(kPerson, 1));
  EXPECT_EQ(notices_.size(), 2u);  // Those from before.
  EXPECT_TRUE(files_.ListDownloads(kPerson).empty());

  files_.OnDownload(kView, "running", {});
  EXPECT_TRUE(files_.OnDownloadBytes("running", 0, std::string(kLimit, 'x')));
  EXPECT_TRUE(files_.RemoveDownload(kPerson, 2));
  EXPECT_EQ(notices_.back().kind, "download.ended");
  EXPECT_EQ(notices_.back().details["reason"], "cancelled");
  EXPECT_TRUE(files_.ListDownloads(kPerson).empty());
  EXPECT_FALSE(files_.OnDownloadBytes("running", 0, "x"));
  EXPECT_FALSE(files_.OnDownloadComplete("running"));
  files_.OnDownloadFailed("running", DownloadFailure::kInterrupted);
  EXPECT_EQ(notices_.size(), 4u);
}

TEST_F(SessionFilesTest, RefusesADownloadItKnows) {
  EXPECT_TRUE(files_.OnDownload(kView, "key", {}));
  EXPECT_FALSE(files_.OnDownload(kView, "key", {}));
  EXPECT_EQ(notices_.size(), 1u);
}

TEST_F(SessionFilesTest, AnswersAPicker) {
  Offer(7);
  ExpectNotice(
      "filepicker.opened", "tab",
      {{"picker", "1"}, {"kind", "file"}, {"accept", "image/*, .pdf"}});
  ASSERT_EQ(files_.ListPickers(kPerson).size(), 1u);
  EXPECT_EQ(files_.ListPickers(kPerson)[0].id, 1u);
  EXPECT_EQ(files_.ListPickers(kPerson)[0].tab, "tab");
  EXPECT_FALSE(files_.AnswerPicker(kPerson, 1, {{"a.txt", "", "secret"}}));
  ExpectNotice("filepicker.ended", "tab",
               {{"picker", "1"},
                {"state", "answered"},
                {"names", "a.txt"},
                {"files", "1"},
                {"size", "6"}});
  EXPECT_EQ(answers_.count, 1);
  ASSERT_TRUE(answers_.last);
  EXPECT_EQ(answers_.last->at(0)->content, "secret");
  EXPECT_TRUE(files_.ListPickers(kPerson).empty());
  EXPECT_EQ(files_.AnswerPicker(kPerson, 1, {{"a.txt", "", ""}}),
            PickerError::kUnknownPicker);
  // Alloy tells of every request that ended, also of this one.
  files_.OnFilePickerGone(kView, 7);
  EXPECT_EQ(notices_.size(), 2u);
}

TEST_F(SessionFilesTest, APickerWaitsAfterABadAnswer) {
  Offer(7);
  EXPECT_EQ(files_.AnswerPicker(kPerson, 1, {{"a", "", ""}, {"b", "", ""}}),
            PickerError::kTooManyFiles);
  EXPECT_EQ(answers_.count, 0);
  EXPECT_EQ(notices_.size(), 1u);
  EXPECT_FALSE(files_.AnswerPicker(kPerson, 1, {{"a", "", ""}}));
  EXPECT_EQ(answers_.count, 1);
}

TEST_F(SessionFilesTest, RefusesAPicker) {
  Offer(7, PickerKind::kFolder);
  EXPECT_TRUE(files_.RefusePicker(kPerson, 1));
  ExpectNotice("filepicker.ended", "tab",
               {{"picker", "1"}, {"state", "refused"}});
  EXPECT_EQ(answers_.count, 1);
  EXPECT_FALSE(answers_.last);
  EXPECT_FALSE(files_.RefusePicker(kPerson, 1));
}

TEST_F(SessionFilesTest, ForgetsAPickerWhosePageWentAway) {
  // Requests are numbered in each view.
  Offer(7);
  Offer(7, PickerKind::kFiles, kOtherView);
  files_.OnFilePickerGone(kOtherView, 8);
  EXPECT_EQ(files_.ListPickers(kPerson).size(), 2u);
  files_.OnFilePickerGone(kOtherView, 7);
  ExpectNotice("filepicker.ended", "other",
               {{"picker", "2"}, {"state", "gone"}});
  files_.RemoveTab(kView);
  ExpectNotice("filepicker.ended", "tab", {{"picker", "1"}, {"state", "gone"}});
  EXPECT_TRUE(files_.ListPickers(kPerson).empty());
  EXPECT_EQ(answers_.count, 0);
}

TEST_F(SessionFilesTest, SharesTheClipboardBetweenTabs) {
  const uint64_t before =
      files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste);
  EXPECT_NE(before, 0u);
  Write(kView, ClipboardBuffer::kCopyPaste, Text("copied"));
  ExpectNotice("clipboard.written", "tab",
               {{"formats", "text/plain"}, {"size", "6"}});
  EXPECT_NE(files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste),
            before);
  EXPECT_EQ(clipboard_changes_, 1);
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats.at("text/plain"),
            "copied");
  files_.OnClipboardRead(kOtherView, ClipboardBuffer::kCopyPaste, "text/plain");
  ExpectNotice("clipboard.read", "other",
               {{"format", "text/plain"}, {"size", "6"}});
  files_.OnClipboardRead(kOtherView, ClipboardBuffer::kCopyPaste, "text/html");
  EXPECT_EQ(notices_.size(), 2u);
}

TEST_F(SessionFilesTest, ReplacesTheWholeClipboard) {
  Write(kView, ClipboardBuffer::kCopyPaste,
        {{{"text/html", "<b>"}, {"text/plain", "b"}}, "u"});
  EXPECT_FALSE(files_.WriteClipboard(kPerson, Text("mine")));
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats,
            Text("mine").formats);
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->source_url, "");
  EXPECT_EQ(clipboard_changes_, 2);
}

TEST_F(SessionFilesTest, RefusesFormatNamesThatPagesCannotRead) {
  files_.WriteClipboard(kPerson, Text("before"));
  for (const std::string name : {"", "\u00e9", "a\x01\xff"}) {
    EXPECT_EQ(files_.WriteClipboard(kPerson, {{{name, "x"}}, ""}),
              ClipboardError::kBadFormat);
  }
  EXPECT_EQ(
      files_.WriteClipboard(kPerson, {{{std::string("a\0", 2), "x"}}, ""}),
      ClipboardError::kBadFormat);
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats,
            Text("before").formats);
}

TEST_F(SessionFilesTest, RefusesAClipboardThatIsTooLarge) {
  constexpr auto kCopyPaste = ClipboardBuffer::kCopyPaste;
  const std::string half(kClipboardLimit / 2, 'x');
  EXPECT_FALSE(
      files_.WriteClipboard(kPerson, {{{"a", half}, {"b", half}}, ""}));
  files_.WriteClipboard(kPerson, Text("before"));
  EXPECT_EQ(
      files_.WriteClipboard(kPerson, {{{"a", half}, {"b", half + "x"}}, ""}),
      ClipboardError::kTooLarge);
  EXPECT_FALSE(
      files_.OnClipboardOffer(kView, {kCopyPaste, {"a"}, kClipboardLimit + 1}));
  ExpectNotice("clipboard.refused", "tab",
               {{"formats", "a"},
                {"size", std::to_string(kClipboardLimit + 1)},
                {"reason", "too-large"}});
  EXPECT_FALSE(files_.OnClipboardOffer(
      kView, {ClipboardBuffer::kSelection, {"a"}, ~uint64_t{0}}));
  EXPECT_EQ(notices_.size(), 1u);
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats,
            Text("before").formats);
}

TEST_F(SessionFilesTest, BoundsWhatIsStillArriving) {
  const ClipboardOffer all = {
      ClipboardBuffer::kCopyPaste, {"a"}, kClipboardLimit};
  const ClipboardOffer one = {ClipboardBuffer::kCopyPaste, {"a"}, 1};
  EXPECT_TRUE(files_.OnClipboardOffer(kView, all));
  EXPECT_FALSE(files_.OnClipboardOffer(kOtherView, one));
  files_.OnClipboardLost(all);
  EXPECT_TRUE(files_.OnClipboardOffer(kView, all));
  EXPECT_TRUE(files_.OnClipboardWrite(kView, all, {}, {}));
  EXPECT_TRUE(files_.OnClipboardOffer(kOtherView, one));
}

TEST_F(SessionFilesTest, KeepsTheSelectionApart) {
  files_.WriteClipboard(kPerson, Text("copied"));
  const uint64_t version =
      files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste);
  Write(kView, ClipboardBuffer::kSelection, Text("marked"));
  EXPECT_TRUE(notices_.empty());
  EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats,
            Text("copied").formats);
  EXPECT_EQ(files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste),
            version);
  EXPECT_EQ(files_.Clipboard(kView, ClipboardBuffer::kSelection).formats,
            Text("marked").formats);
}

TEST_F(SessionFilesTest, TellsOfFixedAnswers) {
  files_.OnAnswered(kView, kMenuRefused);
  ExpectNotice("menu.refused", "tab", {});
}

TEST_F(SessionFilesTest, HasNothingAfterTheEnd) {
  files_.OnDownload(kView, "done", {});
  files_.OnDownloadBytes("done", 0, "x");
  files_.OnDownloadComplete("done");
  files_.OnDownload(kView, "running", {});
  Offer(7);
  files_.WriteClipboard(kPerson, Text("copied"));
  const uint64_t version =
      files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste);
  notices_.clear();
  clipboard_changes_ = 0;
  files_.End();
  EXPECT_TRUE(files_.ListDownloads(kPerson).empty());
  EXPECT_TRUE(files_.ListPickers(kPerson).empty());
  EXPECT_TRUE(files_.ReadClipboard(kPerson).contents->formats.empty());
  EXPECT_NE(files_.ClipboardVersion(kView, ClipboardBuffer::kCopyPaste),
            version);

  EXPECT_FALSE(files_.OnDownloadBytes("running", 0, "x"));
  EXPECT_FALSE(files_.OnDownload(kView, "new", {}));
  files_.OnDownloadFailed("running", DownloadFailure::kPageGone);
  EXPECT_EQ(answers_.count, 0);
  Offer(8);
  EXPECT_EQ(answers_.count, 1);
  EXPECT_FALSE(answers_.last);
  Write(kView, ClipboardBuffer::kCopyPaste, Text("late"));
  EXPECT_FALSE(files_.OnClipboardWrite(kView, {}, Text("late"), {}))
      << "it began before the end";
  EXPECT_FALSE(files_.WriteClipboard(kPerson, Text("late")));
  files_.OnAnswered(kView, kMenuRefused);
  EXPECT_TRUE(files_.ReadClipboard(kPerson).contents->formats.empty());
  EXPECT_TRUE(notices_.empty());
  EXPECT_EQ(clipboard_changes_, 0);
}

// The rest of this is in after_blindfold_test.cc.
TEST_F(SessionFilesTest, TellsOfPrivateThingsInTheirOwnPeriod) {
  period_ = 1;
  files_.OnActed(kView, true);  // Only a person can paste it.
  Offer(1);
  files_.OnDownload(kView, "key", {"a.txt", "text/plain", "u"});
  Write(kView, ClipboardBuffer::kCopyPaste, Text("private"));
  period_ = 2;
  // The only notice since the last call, with its period.
  const auto told = [this] {
    const std::vector<PageNotice> notices = std::exchange(notices_, {});
    return notices.size() == 1
               ? notices[0].kind + " " + std::to_string(notices[0].period)
               : std::to_string(notices.size()) + " notices";
  };
  notices_.clear();
  files_.OnDownloadComplete("key");
  EXPECT_EQ(told(), "download.ended 1");
  files_.OnClipboardRead(kView, ClipboardBuffer::kCopyPaste, "text/plain");
  EXPECT_EQ(told(), "clipboard.read 1");
  files_.OnFilePickerGone(kView, 1);
  EXPECT_EQ(told(), "filepicker.ended 1");
  Write(kView, ClipboardBuffer::kCopyPaste, Text("open"));
  EXPECT_EQ(told(), "clipboard.written 2");
  files_.OnClipboardRead(kView, ClipboardBuffer::kCopyPaste, "text/plain");
  EXPECT_EQ(told(), "clipboard.read 2");
}

TEST_F(SessionFilesTest, TakesACopyOnlyInThePeriodInWhichItBegan) {
  ClipboardOffer offer = OfferOf(ClipboardBuffer::kCopyPaste, Text("late"));
  offer.size = kClipboardLimit;
  for (const uint64_t later : {1, 2, 3}) {
    period_ = 0;
    Write(kView, ClipboardBuffer::kCopyPaste, Text("early"));
    const auto start = files_.OnClipboardOffer(kView, offer);
    ASSERT_TRUE(start) << "what came too late takes no room";
    notices_.clear();
    period_ = later;
    EXPECT_FALSE(files_.OnClipboardWrite(kView, offer, Text("late"), *start));
    EXPECT_EQ(files_.ReadClipboard(kPerson).contents->formats,
              Text("early").formats);
    EXPECT_TRUE(notices_.empty());
  }
}

TEST_F(SessionFilesTest, EachTabHasThePrivateClipboardOnlyForAPerson) {
  const auto has = [this](EngineViewId view) {
    return !files_.Clipboard(view, ClipboardBuffer::kCopyPaste).formats.empty();
  };
  const auto version = [this](EngineViewId view) {
    return files_.ClipboardVersion(view, ClipboardBuffer::kCopyPaste);
  };
  period_ = 1;
  files_.OnActed(kView, true);
  Write(kView, ClipboardBuffer::kCopyPaste, Text("private"));
  EXPECT_TRUE(has(kView));
  EXPECT_FALSE(has(kOtherView)) << "nobody has touched it";
  const uint64_t nothing = version(kOtherView);
  files_.OnActed(kOtherView, true);
  EXPECT_TRUE(has(kOtherView));
  EXPECT_NE(version(kOtherView), nothing);
  files_.OnActed(kOtherView, false);
  EXPECT_FALSE(has(kOtherView));
  EXPECT_TRUE(has(kView));
  files_.OnActed(kOtherView, true);
  EXPECT_FALSE(has(kOtherView)) << "it may still read for the agent";
  Write(kView, ClipboardBuffer::kCopyPaste, Text("again"));
  EXPECT_TRUE(has(kOtherView));
  EXPECT_FALSE(has(99));
}

TEST_F(SessionFilesTest, AnsweringAPickerCountsAsActing) {
  const Caller agent{"claude", CallerKind::kAgent};
  const auto has = [this] {
    return !files_.Clipboard(kView, ClipboardBuffer::kCopyPaste)
                .formats.empty();
  };
  Offer(1);
  Offer(2);
  Offer(3);
  period_ = 1;
  files_.OnActed(kView, true);
  Write(kView, ClipboardBuffer::kCopyPaste, Text("private"));
  EXPECT_FALSE(files_.AnswerPicker(kPerson, 1, {{"a", "", ""}}));
  EXPECT_TRUE(has());
  EXPECT_FALSE(files_.AnswerPicker(agent, 2, {{"a", "", ""}}));
  EXPECT_FALSE(has());
  Write(kView, ClipboardBuffer::kCopyPaste, Text("private"));
  files_.OnActed(kView, true);
  EXPECT_TRUE(has());
  EXPECT_TRUE(files_.RefusePicker(agent, 3));
  EXPECT_FALSE(has());
}

TEST_F(SessionFilesTest, EmptiesOnlyAPrivateClipboard) {
  Write(kView, ClipboardBuffer::kSelection, Text("marked"));
  period_ = 1;
  Write(kView, ClipboardBuffer::kCopyPaste, Text("private"));
  period_ = 2;
  clipboard_changes_ = 0;
  files_.EmptyPrivateClipboard();
  // Pages have to hear that there is nothing more to paste.
  EXPECT_EQ(clipboard_changes_, 1);
  EXPECT_TRUE(
      files_.Clipboard(kView, ClipboardBuffer::kCopyPaste).formats.empty());
  EXPECT_EQ(files_.Clipboard(kView, ClipboardBuffer::kSelection).formats,
            Text("marked").formats);
  files_.EmptyPrivateClipboard();
  EXPECT_EQ(clipboard_changes_, 1);
}

}  // namespace
}  // namespace t1000
