// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reading real pages in a real Alloy guest.
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/alloy_engine.h"
#include "page_server.h"
#include "print_types.h"
#include "session/session_manager.h"

namespace t1000 {
namespace {

using std::chrono::seconds;

// Only a stuck test waits this long.
constexpr seconds kPatience{90};

class PageTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(CheckAlloyAbi().matches);
    core_.emplace();
    manager_.emplace(core_->queue(),
                     std::make_shared<AlloyEngine>(core_->queue()));
    const auto session = Wait<OpenSessionResult>(
        [&](auto done) { manager_->OpenSession({}, done); });
    // See "Known problem" in docs/DEVELOPMENT.md.
    ASSERT_FALSE(session.error)
        << (session.engine_reason == "failed" &&
                    session.protection.filesystem.empty()
                ? "KNOWN ALLOY START FAILURE"
                : "the session did not start");
    const auto tab = Wait<OpenTabResult>(
        [&](auto done) { manager_->OpenTab(session.session, {}, done); });
    ASSERT_FALSE(tab.error);
    tab_ = tab.tab;
  }

  void TearDown() override {
    if (!manager_) {
      return;  // SetUp() has stopped before that.
    }
    Wait<bool>([&](auto done) { manager_->Shutdown([done] { done(true); }); });
    core_->Stop();
  }

  // What |start| gives to the function it is passed. A default one, and a
  // failed test, if there is nothing in time.
  template <typename Result>
  static Result Wait(
      const std::function<void(std::function<void(const Result&)>)>& start) {
    const auto promise = std::make_shared<std::promise<Result>>();
    std::future<Result> future = promise->get_future();
    start([promise](const Result& result) { promise->set_value(result); });
    if (future.wait_for(kPatience) != std::future_status::ready) {
      ADD_FAILURE() << "no result";
      return Result();
    }
    return future.get();
  }

  void GoTo(const std::string& path) {
    const auto result = Wait<NavigationResult>(
        [&](auto done) { manager_->GoToUrl(tab_, server_.Url(path), done); });
    EXPECT_TRUE(EndedAs(result, NavigationOutcome::kLoaded));
  }

  ReadPageResult Read(const ReadPageOptions& options = {}) {
    return Wait<ReadPageResult>(
        [&](auto done) { manager_->ReadPage(tab_, options, done); });
  }

  // The page without the header.
  std::string Body(const ReadPageOptions& options = {}) {
    const ReadPageResult result = Read(options);
    EXPECT_FALSE(result.error);
    const size_t header = result.text.find("\n\n");
    if (header == std::string::npos) {
      ADD_FAILURE() << "no header: " << result.text;
      return "";
    }
    return result.text.substr(header + 2);
  }

  // The page as soon as it has this text in it.
  std::string BodyWith(const std::string& text) {
    const auto end = std::chrono::steady_clock::now() + kPatience;
    std::string body;
    do {
      body = Body();
      if (body.find(text) != std::string::npos) {
        return body;
      }
    } while (std::chrono::steady_clock::now() < end);
    ADD_FAILURE() << "never seen: " << text;
    return body;
  }

  LocateResult Locate(const std::string& ref) {
    return Wait<LocateResult>(
        [&](auto done) { manager_->LocateElement(tab_, ref, done); });
  }

  PageServer server_;
  std::optional<CoreThread> core_;
  std::optional<SessionManager> manager_;
  std::string tab_;
};

TEST_F(PageTest, DescribesAForm) {
  server_.SetPage("/form", R"(<!doctype html><title>Order</title>
<h1>Your order</h1>
<form aria-label="Order">
<label>Email <input type="email" value="a@b.c" required></label>
<label>Password <input type="password" value="secret"></label>
<label>Note <textarea>one
two</textarea></label>
<label><input type="checkbox" checked> Gift</label>
<fieldset><legend>Size</legend>
<label><input type="radio" name="size" checked> Small</label>
<label><input type="radio" name="size"> Large</label></fieldset>
<label>Country <select><option>Norway<option selected>Sweden</select></label>
<label>Volume <input type="range" min="0" max="10" value="3"></label>
<button type="button" disabled>Save</button>
<button type="button" aria-expanded="false">More</button>
</form>
<p>Some <b>bold</b> text with <a href="/x">a link</a> inside.</p>
<div hidden>Hidden</div><div aria-hidden="true">Hidden <button>too</button></div>
<div style="visibility:hidden">Hidden as well</div>)");
  GoTo("/form");
  const std::string text = Read().text;
  EXPECT_TRUE(text.starts_with("Page: \"Order\"\nTab: " + tab_ +
                               ", viewport 1280x800\n\n"))
      << text;
  EXPECT_EQ(Body(),
            "- heading \"Your order\" [ref=e1] [level=1]\n"
            "- form \"Order\" [ref=e2]\n"
            "  - textbox \"Email\" [ref=e3] [required]: \"a@b.c\"\n"
            "  - textbox \"Password\" [ref=e4]: "
            "\"\u2022\u2022\u2022\u2022\u2022\u2022\"\n"
            "  - textbox \"Note\" [ref=e5]: \"one\\ntwo\"\n"
            "  - checkbox \"Gift\" [ref=e6] [checked]\n"
            "  - group \"Size\"\n"
            "    - radio \"Small\" [ref=e7] [checked]\n"
            "    - radio \"Large\" [ref=e8]\n"
            "  - combobox \"Country\" [ref=e9] [collapsed] [2 options]: "
            "\"Sweden\"\n"
            "  - slider \"Volume\" [ref=e10]: \"3\"\n"
            "  - button \"Save\" [ref=e11] [disabled]\n"
            "  - button \"More\" [ref=e12] [collapsed]\n"
            "- text: Some bold text with\n"
            "- link \"a link\" [ref=e13]\n"
            "- text: inside.\n");
}

TEST_F(PageTest, DescribesFramesInTheirPlace) {
  server_.SetPage("/outer", R"(<!doctype html><title>Outer</title>
<body style="margin:0"><button>Before</button>
<iframe title="Middle" src="/middle"
  style="position:absolute;left:100px;top:200px;border:0"></iframe>
<button>After</button>)");
  server_.SetPage("/middle", R"(<!doctype html><body style="margin:0">
<button style="position:absolute;left:10px;top:20px;width:50px;height:30px">
In the middle</button>
<iframe title="Inner" src="/inner" height="20"></iframe>)");
  server_.SetPage("/inner", "<!doctype html><button>Inside</button>");
  GoTo("/outer");
  EXPECT_EQ(Body(),
            "- button \"Before\" [ref=e1]\n"
            "- iframe \"Middle\" [ref=e2] [scrollable]\n"
            "  - button \"In the middle\" [ref=e3]\n"
            "  - iframe \"Inner\" [ref=e4] [scrollable]\n"
            "    - button \"Inside\" [ref=e5]\n"
            "- button \"After\" [ref=e6]\n");
  const LocateResult place = Locate("e3");
  EXPECT_FALSE(place.error);
  ASSERT_TRUE(place.bounds);
  EXPECT_EQ(place.bounds->x, 110);
  EXPECT_EQ(place.bounds->y, 220);
  EXPECT_EQ(place.bounds->width, 50);
  EXPECT_EQ(place.bounds->height, 30);
  EXPECT_TRUE(place.in_view);
}

TEST_F(PageTest, ReferencesSurviveChangesOfThePageAround) {
  server_.SetPage("/list", R"(<!doctype html>
<ul><li><button>One</button><li><button>Two</button></ul>
<script>
fetch('/held').then(() => {
  const list = document.querySelector('ul');
  list.firstElementChild.remove();
  list.insertAdjacentHTML('afterbegin', '<li><button>Zero</button>');
  list.insertAdjacentHTML('beforeend', '<li><button>Three</button>');
  // Alloy describes the whole page anew when a frame comes.
  document.body.insertAdjacentHTML('beforeend',
      '<iframe title="Late" src="/late"></iframe>');
});
</script>)");
  server_.SetPage("/late", "<!doctype html><button>In frame</button>");
  GoTo("/list");
  EXPECT_EQ(Body(),
            "- list\n"
            "  - button \"One\" [ref=e1]\n"
            "  - button \"Two\" [ref=e2]\n");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  server_.Release();
  BodyWith("In frame");
  ReadPageOptions two;
  two.root = "e2";
  EXPECT_EQ(Body(two), "- button \"Two\" [ref=e2]\n");
  EXPECT_EQ(Locate("e1").error, PageError::kStaleReference);
  const std::string body = Body();
  EXPECT_EQ(body.find("\"One\""), std::string::npos);
  const size_t zero = body.find("\"Zero\"");
  const size_t second = body.find("\"Two\" [ref=e2]");
  const size_t three = body.find("\"Three\"");
  EXPECT_NE(three, std::string::npos) << body;
  EXPECT_LT(zero, second) << body;
  EXPECT_LT(second, three) << body;
}

TEST_F(PageTest, AnotherPageMakesReferencesStale) {
  server_.SetPage("/a", R"(<!doctype html><title>A</title>
<button>Save</button><div style="height:3000px"></div><button>Far</button>)");
  server_.SetPage("/b", "<!doctype html><title>B</title><button>Save</button>");
  GoTo("/a");
  EXPECT_EQ(Body(),
            "- button \"Save\" [ref=e1]\n"
            "- button \"Far\" [ref=e2]\n");
  EXPECT_NE(Read().text.find(", scrolled down 0 of "), std::string::npos);
  const LocateResult far = Locate("e2");
  EXPECT_TRUE(far.bounds);
  EXPECT_FALSE(far.in_view);
  GoTo("/b");
  EXPECT_EQ(Locate("e1").error, PageError::kStaleReference);
  EXPECT_EQ(Body(), "- button \"Save\" [ref=e3]\n");
  EXPECT_EQ(Locate("e1").error, PageError::kStaleReference);
}

}  // namespace
}  // namespace t1000
