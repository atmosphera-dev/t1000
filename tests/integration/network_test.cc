// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What real pages load.
#include <gtest/gtest.h>

#include <functional>
#include <string>

#include "session_fixture.h"

namespace t1000 {
namespace {

const std::string kPerson = InputCaller({"Ann", CallerKind::kPerson});

class NetworkTest : public SessionTest {
 protected:
  void Open() {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
  }
  void Show(const std::string& html) {
    server_.SetPage("/shop", "<!doctype html><title>shop</title>" + html);
    ExpectLoads(tab_, "/shop", "shop");
  }

  ListRequestsResult List(const NetworkQuery& query = {}) {
    Pending<ListRequestsResult> result;
    manager_->ListRequests(tab_, query, result.Function());
    return result.Get();
  }
  // The latest request for |path|, or an empty one.
  NetworkRequest Find(const std::string& path, bool has_private = false) {
    NetworkQuery query;
    query.text = path;
    query.has_private = has_private;
    const ListRequestsResult list = List(query);
    return list.network.requests.empty() ? NetworkRequest()
                                         : list.network.requests.back();
  }
  // The same, once it has ended.
  NetworkRequest WaitFor(const std::string& path) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    NetworkRequest request = Find(path);
    while (request.is_pending && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      request = Find(path);
    }
    EXPECT_FALSE(request.is_pending) << path;
    return request;
  }
  ReadRequestResult Read(const std::string& request, RequestPart part) {
    Pending<ReadRequestResult> result;
    manager_->ReadRequest(tab_, request, part, false, result.Function());
    return result.Get();
  }

  // The page asks for |path| and reads the answer.
  void Fetch(const std::string& path, const std::string& options = "{}") {
    Run("await (await fetch('" + path + "', " + options + ")).text()");
  }
  // Runs it for a person and waits for its promise.
  void Run(const std::string& script) {
    Pending<RunScriptResult> result;
    manager_->Do([&, done = result.Function()](SessionActions& actions) {
      RunScriptOptions options;
      options.script = script;
      actions.RunScript(tab_, kPerson, options, nullptr, done);
    });
    const RunScriptResult ran = result.Get();
    EXPECT_EQ(ran.script.outcome, ScriptResult::Outcome::kDone)
        << ran.script.error;
  }

  std::string session_;
  std::string tab_;
};

TEST_F(NetworkTest, ListsWhatAPageLoads) {
  Open();
  Show("");
  EXPECT_FALSE(List().network.is_complete);
  Show("<img src=/no-picture><script src=/no-script></script>");
  const NetworkRequest page = WaitFor("/shop");
  EXPECT_TRUE(List().network.is_complete);
  EXPECT_EQ(page.kind, "document");
  EXPECT_EQ(page.status, 200);
  EXPECT_EQ(page.type, "text/html");
  EXPECT_GT(page.bytes, 0u);
  EXPECT_TRUE(page.milliseconds);
  EXPECT_EQ(WaitFor("/no-picture").status, 404);
  EXPECT_EQ(WaitFor("/no-picture").kind, "image");
  EXPECT_EQ(WaitFor("/no-script").kind, "script");
  NetworkQuery failed;
  failed.only_failed = true;
  for (const NetworkRequest& request : List(failed).network.requests) {
    EXPECT_EQ(request.status, 404) << request.url;
  }
  EXPECT_GE(List(failed).network.requests.size(), 2u);
}

TEST_F(NetworkTest, ReadsWhatWasSentAndReceived) {
  Open();
  Show("");
  List();
  Fetch("/upload",
        "{method: 'POST', body: 'a=\u00e4&b=2', "
        "headers: {'X-Shop': 'yes'}}");
  const NetworkRequest upload = WaitFor("/upload");
  EXPECT_EQ(upload.method, "POST");
  EXPECT_EQ(upload.kind, "fetch");
  const ReadRequestResult headers = Read(upload.handle, RequestPart::kHeaders);
  EXPECT_EQ(headers.request.sent.at("x-shop"), "yes");
  EXPECT_EQ(headers.request.received.at("cache-control"), "no-store");
  EXPECT_EQ(Read(upload.handle, RequestPart::kSentBody).body, "a=\u00e4&b=2");
  const ReadRequestResult received =
      Read(upload.handle, RequestPart::kReceivedBody);
  EXPECT_FALSE(received.is_base64);
  EXPECT_NE(received.body.find("uploaded"), std::string::npos) << received.body;
  EXPECT_EQ(Read("r99", RequestPart::kHeaders).problem,
            ReadRequestResult::Problem::kUnknown);
  // Without anything sent.
  Fetch("/page/a");
  EXPECT_EQ(Read(WaitFor("/page/a").handle, RequestPart::kSentBody).problem,
            ReadRequestResult::Problem::kNoBody);
}

TEST_F(NetworkTest, TellsErrorsRedirectsAndWhatIsOnItsWay) {
  Open();
  Show("");
  List();
  Run("await fetch('http://localhost:1/').catch(() => 0)");
  EXPECT_TRUE(WaitFor("localhost:1/").error.starts_with("net::ERR_"));
  Fetch("/moved/page/b");
  const NetworkRequest moved = WaitFor("/moved/page/b");
  EXPECT_TRUE(moved.is_redirect);
  EXPECT_GE(moved.status, 301);
  EXPECT_EQ(WaitFor("/page/b").status, 200);
  Run("fetch('/held').then(answer => answer.text()); return 1");
  ASSERT_TRUE(server_.WaitForHeldRequest());
  const NetworkRequest held = Find("/held");
  EXPECT_TRUE(held.is_pending);
  EXPECT_EQ(Read(held.handle, RequestPart::kReceivedBody).problem,
            ReadRequestResult::Problem::kNotComplete);
  server_.Release();
  EXPECT_EQ(WaitFor("/held").status, 200);
}

// More than the browser keeps, and more than one message may have.
TEST_F(NetworkTest, SurvivesALargeAnswer) {
  Open();
  Show("");
  List();
  server_.SetPage("/large", std::string(size_t{80} << 20, 'x'));
  Run("(await (await fetch('/large')).text()).length");
  const NetworkRequest large = WaitFor("/large");
  EXPECT_GT(large.bytes, uint64_t{80} << 20);
  EXPECT_EQ(Read(large.handle, RequestPart::kReceivedBody).problem,
            ReadRequestResult::Problem::kNoBody);
  EXPECT_FALSE(List().has_stopped);
}

// A person logs in under a blindfold. The cookie goes with all that follows.
TEST_F(NetworkTest, KeepsALoginUnderABlindfoldPrivate) {
  Open();
  Show("");
  List();
  const auto on_core = [this](const std::function<void()>& work) {
    Pending<bool> done;
    core_->queue()->Post([work, tell = done.Function()] {
      work();
      tell(true);
    });
    done.Get();
  };
  on_core([this] { manager_->BlindfoldBegan(session_); });
  Run("document.cookie = 'sid=hunter2'");
  Fetch("/page/login");
  on_core([this] { manager_->BlindfoldEnded(session_); });
  EXPECT_NE(Find("/page/login", /*has_private=*/true).handle, "");
  EXPECT_EQ(Find("/page/login").handle, "");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Pending<ReadPageResult> read;  // Waits until the blindfold is really over.
  manager_->ReadPage(tab_, {}, read.Function());
  EXPECT_FALSE(read.Get().error);
  Fetch("/page/basket");
  const NetworkRequest basket = WaitFor("/page/basket");
  ASSERT_NE(basket.handle, "");
  EXPECT_EQ(basket.sent.at("cookie"), "sid=...");
  EXPECT_EQ(Find("/page/basket", true).sent.at("cookie"), "sid=hunter2");
}

}  // namespace
}  // namespace t1000
