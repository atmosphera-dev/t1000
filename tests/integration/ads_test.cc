// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What becomes of advertisements in real Alloy guests.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "engine/ad_lists.h"
#include "session/caller.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

// Alloy finds a list by the ID that belongs to its key, which is any bytes.
constexpr char kCatalog[] = R"([{"uuid": "default", "title": "For tests",
"desc": "", "langs": [], "hidden": true, "default_enabled": true,
"first_party_protections": true, "permission_mask": 1, "sources": [],
"list_text_component": {"component_id": "mpcmmobgpjlfcbdfhloggoimfnhahpal",
"base64_public_key": "VDEwMDAncyBsaXN0IGZvciB0ZXN0cw=="}}])";

// The advertisement is red and holds words of the site itself, so the standard
// mode shows it again. The page is blue.
constexpr char kPage[] = R"(<!doctype html><title>News</title>
<style>body { margin: 0; background: blue }
.t1000-ad { height: 300px; background: red }</style>
<div class="t1000-ad">Agents: <a href="/buy">buy this</a> at once.</div>
<h1>The news</h1><button>More</button>)";
constexpr Color kBlue{0, 0, 255, 255};

class ListsTest : public SessionTest {
 protected:
  void StartWithLists(const std::filesystem::path& lists) {
    ShutDown();
    core_.emplace();
    manager_.emplace(core_->queue(), std::make_shared<AlloyEngine>(
                                         core_->queue(), lists.string()));
  }

  std::string Read(const std::string& tab) {
    Pending<ReadPageResult> result;
    manager_->ReadPage(tab, {}, result.Function());
    return result.Get().text;
  }

  // The browser looks for the rules that fit a page only when the page is idle,
  // and does not say when it has hidden everything (0.3.5). So an advertisement
  // can be there for a moment.
  bool AdGoesAway(const std::string& tab) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (HasAd(tab)) {
      if (std::chrono::steady_clock::now() > deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
  }

  bool HasAd(const std::string& tab) {
    const std::string text = Read(tab);
    EXPECT_NE(text.find("The news"), std::string::npos) << text;
    return text.find("buy this") != std::string::npos;
  }
};

class AdsTest : public ListsTest {
 protected:
  void SetUp() override {
    ListsTest::SetUp();
    lists_ = testing::TempDir() + "ads_test_lists_" + std::to_string(getpid());
    Write("catalog/list_catalog.json", kCatalog);
    Write("resources/resources.json", "[]");
    Write("components/mpcmmobgpjlfcbdfhloggoimfnhahpal/list.txt",
          "##.t1000-ad\n");
    StartWithLists(lists_);
    server_.SetPage("/news", kPage);
    server_.SetPage("/more-news", kPage);
  }

  void TearDown() override {
    ListsTest::TearDown();
    std::filesystem::remove_all(lists_);
  }

  void Write(const std::string& path, const std::string& text) const {
    const std::filesystem::path file = lists_ + "/lists/" + path;
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file) << text;
  }

  void ExpectHidesTheAd(const std::string& tab, const std::string& path) {
    SCOPED_TRACE(path);
    EXPECT_TRUE(EndedAs(GoTo(tab, path), NavigationOutcome::kLoaded));
    EXPECT_TRUE(AdGoesAway(tab));
    // In the standard mode it comes back, at the latest after 2.5 seconds.
    std::this_thread::sleep_for(std::chrono::seconds(3));
    EXPECT_FALSE(HasAd(tab));
    const PictureResult picture = LatestPicture(tab, {.fresh = true});
    ASSERT_FALSE(picture.error);
    EXPECT_EQ(ColorAt(*picture.picture.page, 5, 5), kBlue);
  }

  std::string lists_;
};

TEST_F(AdsTest, AreHiddenFromTheFirstPageOn) {
  const std::string session = OpenSession();
  ASSERT_NE(session, "");
  EXPECT_EQ(List().at(0).ad_blocking, AdBlocking::kAggressive);
  const std::string tab = OpenTab(session);
  ExpectHidesTheAd(tab, "/news");
  ExpectHidesTheAd(tab, "/more-news");
}

// With the lists that T1000 brings. It takes one rule of each kind, and any of
// them can go with an update of the lists. Then choose another:
//   ##.ad-border
//   gogoanime.*##+js(set, check_adblock, true)
//   ||googlesyndication.com/pagead/show_ads.js$script,redirect=noop.js
constexpr char kOwnListsPage[] = R"(<!doctype html><title>News</title>
<div class="ad-border">Agents: <a href="/buy">buy this</a> at once.</div>
<h1>The news</h1><script>
window.check = String(window.check_adblock);
window.load = new Promise(done => {
  const script = document.createElement("script");
  script.src = "http://no-such-host.googlesyndication.com/pagead/show_ads.js";
  script.onload = () => done("loaded");
  script.onerror = () => done("failed");
  document.head.append(script);
});</script>)";

class OwnListsTest : public ListsTest {
 protected:
  // The tab that shows it, in a new session.
  std::string OpenNews() {
    const std::string tab = OpenTab(OpenSession());
    // Such a name leads to this machine without asking anybody.
    std::string url = server_.Url("/news");
    url.replace(url.find("localhost"), 0, "gogoanime.");
    Pending<NavigationResult> there;
    manager_->GoToUrl(tab, url, there.Function());
    EXPECT_TRUE(EndedAs(there.Get(), NavigationOutcome::kLoaded));
    return tab;
  }

  std::string Run(const std::string& tab, const std::string& script) {
    RunScriptOptions options;
    options.script = script;
    Pending<RunScriptResult> result;
    manager_->Do(
        [tab, options, done = result.Function()](SessionActions& actions) {
          actions.RunScript(tab, InputCaller({"one", CallerKind::kAgent}),
                            options, nullptr, done);
        });
    const RunScriptResult ran = result.Get();
    EXPECT_FALSE(ran.error || ran.page_error);
    return ran.script.value ? ran.script.value->dump() : ran.script.error;
  }
};

TEST_F(OwnListsTest, HideAdsAndHaveTheScriptsThatTheirRulesNeed) {
  server_.SetPage("/news", kOwnListsPage);
  const std::string without = OpenNews();
  EXPECT_TRUE(HasAd(without));
  EXPECT_EQ(Run(without, "check"), "\"undefined\"");
  EXPECT_EQ(Run(without, "load"), "\"failed\"");

  const AdLists own = FindAdLists(
      {}, std::filesystem::read_symlink("/proc/self/exe").parent_path());
  ASSERT_NE(own.directory, "");
  ASSERT_EQ(own.error, "");
  StartWithLists(own.directory);
  const std::string with = OpenNews();
  EXPECT_TRUE(AdGoesAway(with));
  EXPECT_EQ(Run(with, "check"), "\"true\"");
  EXPECT_EQ(Run(with, "load"), "\"loaded\"");
}

}  // namespace
}  // namespace t1000
