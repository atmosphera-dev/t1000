// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a session has stored under a blindfold stays hidden from agents when the
// blindfold is over.
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "session_command_test.h"

namespace t1000 {
namespace {

const std::string kSecret = "hunter2";

class AfterBlindfoldTest : public SessionCommandTest {
 protected:
  void SetUp() override {
    OpenTab();
    GoTo("Shop", {Make(2, "button", "Buy")});
  }

  Json In(Json more = Json::object()) const {
    more["session"] = session_;
    return more;
  }

  std::shared_ptr<PageRequests> Page() {
    return engine->sessions.at(0)->requests();
  }

  void StartDownload(const std::string& name,
                     const std::string& content = kSecret) {
    EXPECT_TRUE(
        Page()->OnDownload(1, name, {name, "text/plain", "http://a/" + name}));
    EXPECT_TRUE(Page()->OnDownloadBytes(name, 0, content));
    Run();
  }
  void EndDownload(const std::string& name) {
    EXPECT_TRUE(Page()->OnDownloadComplete(name));
    Run();
  }

  static ClipboardOffer Offer(const std::string& text) {
    ClipboardOffer offer;
    offer.formats = {"text/plain"};
    offer.size = text.size();
    return offer;
  }
  void Copy(const std::string& text) {
    EXPECT_TRUE(Page()->OnClipboardOffer(1, Offer(text)));
    Page()->OnClipboardWrite(1, Offer(text), {{{"text/plain", text}}, ""});
    Run();
  }

  // All that an agent can get out of the session, and what plugins heard after
  // the first |before| events.
  std::string AllForAgents(size_t before) {
    std::string all;
    const auto add = [&all](const CallAnswer& answer) {
      all += ToText(answer.code().empty() ? answer.value()
                                          : ErrorJson(answer.error())) +
             "\n";
    };
    add(Ask("session.list"));
    add(Ask("events.read", In()));
    add(Ask("help.status", In()));
    add(Ask("clipboard.read", In()));
    add(Ask("download.list", In()));
    for (int download = 1; download < 5; ++download) {
      add(Ask("download.read", In({{"download", download}})));
    }
    for (size_t i = before; i < emitted_.size(); ++i) {
      all += emitted_[i].name + " " + ToText(emitted_[i].data) + "\n";
    }
    return all;
  }

  static bool Has(const std::string& all, const std::string& part) {
    return all.find(part) != std::string::npos;
  }
};

TEST_F(AfterBlindfoldTest, AgentsFindNoDownloadOfThatTime) {
  StartDownload("before", "open");
  EndDownload("before");
  StartDownload("ends-within");
  StartDownload("spans-it");
  const size_t before = emitted_.size();
  Blindfold(true);
  EndDownload("ends-within");
  StartDownload("ends-later");
  StartDownload("tax-form");
  EndDownload("tax-form");
  Blindfold(false);
  EndDownload("spans-it");
  EndDownload("ends-later");

  const Json list = Ask("download.list", In()).value()["downloads"];
  ASSERT_EQ(list.size(), 1u) << ToText(list);
  EXPECT_EQ(list[0]["name"], "before");
  EXPECT_EQ(Ask("download.read", In({{"download", 1}})).value()["text"],
            "open");
  for (int download = 2; download < 6; ++download) {
    EXPECT_EQ(Ask("download.read", In({{"download", download}})).code(),
              "unknown-download");
    EXPECT_EQ(Ask("download.remove", In({{"download", download}})).code(),
              "unknown-download");
  }
  // People see all of it. The events about their calls do not tell it.
  const CallAnswer all_of_them = CallAs(kPerson, "download.list", In());
  EXPECT_EQ(all_of_them.value()["downloads"].size(), 5u);
  EXPECT_EQ(
      CallAs(kPerson, "download.read", In({{"download", 5}})).value()["text"],
      kSecret);
  EXPECT_EQ(CallAs(kPerson, "download.remove", In({{"download", 5}})).code(),
            "");
  // Both know of the first one.
  Ask("download.remove", In({{"download", 1}}));
  const std::string all = AllForAgents(before);
  for (const char* part : {"ends-later", "tax-form", kSecret.c_str()}) {
    EXPECT_FALSE(Has(all, part)) << part << " in " << all;
  }
  for (const Event& event : emitted_) {
    if (event.name == "download.ended") {
      EXPECT_EQ(event.data["name"], "before");
    }
  }
}

TEST_F(AfterBlindfoldTest, AgentsDoNotGetWhatWasCopied) {
  Copy("open");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "open");
  const size_t before = emitted_.size();
  Blindfold(true);
  Copy(kSecret);
  Blindfold(false);
  const CallAnswer hidden = Ask("clipboard.read", In());
  EXPECT_EQ(hidden.value()["private"], true);
  EXPECT_FALSE(hidden.value().contains("text"));
  // A page may still paste it. Agents do not even hear how long it is.
  EXPECT_EQ(
      Page()->Clipboard(ClipboardBuffer::kCopyPaste).formats.at("text/plain"),
      kSecret);
  Page()->OnClipboardRead(1, ClipboardBuffer::kCopyPaste, "text/plain");
  Run();
  EXPECT_EQ(CallAs(kPerson, "clipboard.read", In()).value()["text"], kSecret);
  const std::string all = AllForAgents(before);
  EXPECT_FALSE(Has(all, kSecret)) << all;
  EXPECT_FALSE(Has(all, "\"size\":" + std::to_string(kSecret.size()))) << all;

  Copy("new");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "new");
}

TEST_F(AfterBlindfoldTest, ACopyThatArrivesLaterIsStillPrivate) {
  Blindfold(true);
  EXPECT_TRUE(Page()->OnClipboardOffer(1, Offer(kSecret)));
  const size_t before = emitted_.size();
  Blindfold(false);
  Page()->OnClipboardWrite(1, Offer(kSecret), {{{"text/plain", kSecret}}, ""});
  Run();
  EXPECT_EQ(Ask("clipboard.read", In()).value()["private"], true);
  const std::string all = AllForAgents(before);
  EXPECT_FALSE(Has(all, kSecret)) << all;
  EXPECT_FALSE(Has(all, "clipboard.written")) << all;
  Copy("new");
  EXPECT_EQ(Ask("clipboard.read", In()).value()["text"], "new");
}

TEST_F(AfterBlindfoldTest, AgentsCannotAnswerAFilePickerOfThatTime) {
  int answers = 0;
  const auto open = [&](uint64_t request) {
    Page()->OnFilePicker(1, request, {},
                         [&answers](const auto&) { ++answers; });
    Run();
  };
  open(1);
  const size_t before = emitted_.size();
  Blindfold(true);
  open(2);
  Blindfold(false);
  const Json files = Json::array({{{"name", "a.txt"}, {"text", "x"}}});
  EXPECT_EQ(Ask("files.answer", In({{"picker", 2}, {"files", files}})).code(),
            "unknown-picker");
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 2}})).code(), "unknown-picker");
  EXPECT_EQ(answers, 0);
  EXPECT_EQ(
      CallAs(kPerson, "files.answer", In({{"picker", 2}, {"files", files}}))
          .code(),
      "");
  EXPECT_EQ(answers, 1);
  for (size_t i = before; i < emitted_.size(); ++i) {
    EXPECT_FALSE(emitted_[i].name.starts_with("filepicker."));
  }
  const Json events = Ask("events.read", In()).value()["list"];
  EXPECT_EQ(
      std::count_if(events.begin(), events.end(),
                    [](const Json& event) { return event.contains("picker"); }),
      1)
      << ToText(events);
  EXPECT_EQ(Ask("files.refuse", In({{"picker", 1}})).code(), "");
  EXPECT_EQ(answers, 2);
}

TEST_F(AfterBlindfoldTest, AgentsDoNotHearOfTheEndOfAHiddenPopup) {
  const auto ended = [this](uint64_t popup) {
    const size_t before = emitted_.size();
    Engine().OnPopupEnded(popup);
    Run();
    return std::any_of(
        emitted_.begin() + static_cast<std::ptrdiff_t>(before), emitted_.end(),
        [](const Event& event) { return event.name == "popup.ended"; });
  };
  Engine().OnPopupOffered(1, 7, "http://a/open");
  Run();
  Blindfold(true);
  Engine().OnPopupOffered(1, 8, "http://a/" + kSecret);
  Run();
  Blindfold(false);
  EXPECT_FALSE(ended(8));
  EXPECT_TRUE(ended(7));
}

TEST_F(AfterBlindfoldTest, TheListOfSessionsHasNoTitleOfAPageOfThatTime) {
  const auto title = [this](const Caller& caller) {
    return CallAs(caller, "session.list")
        .value()["sessions"][0]["tabs"][0]["title"];
  };
  Blindfold(true);
  Load(kSecret);
  // The next page has no title, so the engine does not tell any.
  Engine().OnNavigationComplete(1, 0, ++document_, 200);
  Show({});
  Blindfold(false);
  EXPECT_EQ(title(kPerson), kSecret);
  EXPECT_EQ(title(kAgent), "");
  for (const Event& event : emitted_) {
    EXPECT_FALSE(Has(ToText(event.data), kSecret)) << ToText(event.data);
  }
  Load("Shop");
  EXPECT_EQ(title(kAgent), "Shop");
}

TEST_F(AfterBlindfoldTest, TheListOfSessionsIsNotOlderThanTheEndOfABlindfold) {
  Blindfold(true);
  CallAnswer answer;
  registry_->Call("mcp", kAgent, "session.list", Json::object(),
                  answer.Function());
  // Between the look at the sessions and the answer.
  core_->Post([this] {
    core_->Post(
        [this] { services.sharing->TurnBlindfoldOff(kPerson, session_); });
  });
  Run();
  ASSERT_TRUE(answer);
  EXPECT_EQ(answer.code(), "blindfold-changed");
}

}  // namespace
}  // namespace t1000
