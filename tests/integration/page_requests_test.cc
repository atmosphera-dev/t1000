// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What pages ask for when somebody clicks in them. The engine cannot send input
// yet, so these tests hold Alloy's view themselves and use the engine's part
// that takes the requests.
#include "engine/alloy_page_requests.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "alloy/abi_check.h"
#include "core/task_queue.h"
#include "engine/engine.h"
#include "files/session_files.h"
#include "include/alloy/alloy_guest_session.h"
#include "notices.h"
#include "page_server.h"
#include "print_files.h"
#include "processes.h"

namespace t1000 {
namespace {

const Caller kPerson{"Ann", CallerKind::kPerson};

// Only a stuck test waits this long.
constexpr std::chrono::seconds kPatience{90};

constexpr const char* kSource = "test";

// A condition variable with the state it guards.
class Monitor {
 public:
  template <typename Change>
  void Update(const Change& change) {
    std::lock_guard lock(mutex_);
    change();
    changed_.notify_all();
  }

  // False, and a failed test, if |condition| does not come true in time.
  template <typename Condition>
  bool Wait(const Condition& condition, const std::string& what) {
    std::unique_lock lock(mutex_);
    const bool met = changed_.wait_for(lock, kPatience, condition);
    EXPECT_TRUE(met) << "waited in vain: " << what;
    return met;
  }

  template <typename Read>
  auto Get(const Read& read) {
    std::lock_guard lock(mutex_);
    return read();
  }

 private:
  std::mutex mutex_;
  std::condition_variable changed_;
};

// A view that takes clicks.
class PageView final : public AlloyGuestViewHandler,
                       public AlloyGuestStreamHandler {
 public:
  using Prepare = std::function<void(AlloyGuestView&)>;

  explicit PageView(Prepare prepare) : prepare_(std::move(prepare)) {}
  PageView(const PageView&) = delete;
  PageView& operator=(const PageView&) = delete;

  bool WaitUntilReady() {
    return monitor_.Wait([this] { return generation_ != 0; }, "a view");
  }

  // Loads the page and gives it the keyboard focus. Waits for its first
  // picture: Chromium drops input for a page that has painted nothing yet, and
  // Alloy reports it as accepted all the same.
  void Go(const std::string& url) {
    const uint64_t request = view_->Navigate(url);
    ASSERT_NE(request, 0u);
    monitor_.Wait([&] { return loaded_request_ == request; }, url);
    monitor_.Wait([this] { return painted_document_ == document_; },
                  "a picture of " + url);
    Send("focus", [this](uint64_t document, uint64_t generation) {
      return stream_->SendFocus(kSource, document, generation, true, 1);
    });
  }

  void Press(int button = 0) { SendPointer("down", button, 100); }
  void Move(int x) { SendPointer("move", 0, x); }
  void Lift(int button = 0, int x = 100) { SendPointer("up", button, x); }
  void Click(int button = 0) {
    Press(button);
    Lift(button);
  }

  void Edit(int command) {
    Send("edit", [&](uint64_t document, uint64_t generation) {
      return view_->GetIntegration()->Edit(document, generation, command,
                                           kSource, 1);
    });
  }

  // Pages tell their results in the title.
  void ExpectTitle(const std::string& title) {
    monitor_.Wait([&] { return title_ == title; }, "title " + title);
    EXPECT_EQ(monitor_.Get([this] { return title_; }), title);
  }

  // Drops the references that Alloy needs back to end the session.
  void Release() {
    monitor_.Update([this] {
      view_ = nullptr;
      stream_ = nullptr;
    });
  }

  // AlloyGuestViewHandler:
  void OnReady(CefRefPtr<AlloyGuestView> view) override {
    prepare_(*view);
    const CefRefPtr<AlloyGuestStream> stream = view->GetStream();
    monitor_.Update([&] {
      view_ = view;
      stream_ = stream;
    });
    EXPECT_TRUE(stream->Start(this, 2, 16 << 20));
    EXPECT_TRUE(stream->Configure(800, 600, 1, 30));
  }
  void OnTitleChanged(CefRefPtr<AlloyGuestView>,
                      uint64_t document,
                      const CefString& title) override {
    monitor_.Update([&] {
      document_ = document;
      title_ = title;
    });
  }
  void OnNavigationComplete(CefRefPtr<AlloyGuestView>,
                            uint64_t request,
                            uint64_t document,
                            int status) override {
    EXPECT_EQ(status, 200);
    monitor_.Update([&] {
      loaded_request_ = request;
      document_ = document;
    });
  }
  void OnNavigationStateChanged(CefRefPtr<AlloyGuestView>,
                                const CefString&,
                                bool,
                                bool,
                                bool) override {}
  void OnClosed(CefRefPtr<AlloyGuestView>, const CefString&) override {
    Release();
  }

  // AlloyGuestStreamHandler:
  void OnConfigured(uint64_t generation, int, int, double) override {
    monitor_.Update([&] { generation_ = generation; });
  }
  void OnInteraction(CefRefPtr<AlloyGuestInteraction> interaction) override {
    monitor_.Update(
        [&] { outcomes_[interaction->GetId()] = interaction->GetOutcome(); });
  }
  void OnFrame(CefRefPtr<AlloyGuestFrame> frame) override {
    monitor_.Update([&] { painted_document_ = frame->GetDocumentId(); });
  }
  void OnPopup(bool, const CefRect&, uint64_t) override {}
  void OnWindowOpen(CefRefPtr<AlloyGuestPopup> popup,
                    const CefString&,
                    const CefString&,
                    int,
                    bool,
                    const CefRect&) override {
    popup->Deny();
  }
  void OnWindowRetired(uint64_t, const CefString&) override {}
  void OnCursor(int,
                CefRefPtr<CefBinaryValue>,
                int,
                int,
                int,
                int,
                double,
                uint64_t) override {}
  void OnImeBounds(const CefRange&,
                   const std::vector<CefRect>&,
                   uint64_t) override {}
  void OnUnavailable() override {}
  void OnClosed() override {}

 private:
  void SendPointer(const std::string& action, int button, int x) {
    constexpr uint32_t kLeft = 16;   // EVENTFLAG_LEFT_MOUSE_BUTTON
    constexpr uint32_t kRight = 64;  // EVENTFLAG_RIGHT_MOUSE_BUTTON
    const uint32_t held = action == "up" ? 0 : (button == 0 ? kLeft : kRight);
    Send("pointer " + action, [&](uint64_t document, uint64_t generation) {
      return stream_->SendPointer(kSource, document, generation, 0, x, 100,
                                  action, button, action == "move" ? 0 : 1,
                                  held, 1);
    });
  }

  // Alloy refuses input that was meant for the page before a change of its
  // geometry, which also happens shortly after a load. Nothing has reached the
  // page then, so it is sent again with the new geometry.
  template <typename Action>
  void Send(const std::string& what, const Action& action) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    std::string outcome;
    while (std::chrono::steady_clock::now() < deadline) {
      const auto [document, generation] =
          monitor_.Get([this] { return std::pair(document_, generation_); });
      const uint64_t id = action(document, generation);
      ASSERT_NE(id, 0u) << what;
      ASSERT_TRUE(monitor_.Wait([&] { return outcomes_.contains(id); }, what));
      outcome = monitor_.Get([&] { return outcomes_[id]; });
      if (outcome == "accepted") {
        return;
      }
      ASSERT_TRUE(outcome.starts_with("rejected:")) << what << ": " << outcome;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ADD_FAILURE() << what << ": " << outcome;
  }

  const Prepare prepare_;
  // Set before a test uses the view, and dropped after.
  CefRefPtr<AlloyGuestView> view_;
  CefRefPtr<AlloyGuestStream> stream_;
  Monitor monitor_;  // Guards the rest.
  uint64_t generation_ = 0;
  uint64_t document_ = 0;
  uint64_t loaded_request_ = 0;
  uint64_t painted_document_ = 0;
  // By ID. Alloy numbers our answers to a page's requests in the same series.
  std::map<uint64_t, std::string> outcomes_;
  std::string title_;

  IMPLEMENT_REFCOUNTING(PageView);
};

// A session with its files.
class Guest final : public AlloyGuestSessionHandler {
 public:
  explicit Guest(std::shared_ptr<TaskQueue> core)
      : core_(std::move(core)),
        files_(std::make_shared<SessionFiles>(
            uint64_t{1} << 30,
            SessionFiles::Callbacks{
                [period = period_, step = step_] { return *period += *step; },
                [period = period_, step = step_](EngineViewId) {
                  return *period += *step;
                },
                [notices = notices_](const PageNotice& notice) {
                  notices->Add(notice);
                },
                [] {}})) {}
  Guest(const Guest&) = delete;
  Guest& operator=(const Guest&) = delete;

  // What |use| returns for the files, on the core thread.
  template <typename Use>
  auto With(const Use& use) {
    std::promise<decltype(use(*files_))> result;
    core_->Post([&] { result.set_value(use(*files_)); });
    return result.get_future().get();
  }

  bool Open() {
    const auto settings = AlloyCreateGuestSettings(
        "memory", "keep", std::string(kWriteProtection), false, "");
    const auto session = AlloyStartGuestSession(settings, this);
    monitor_.Update([&] { session_ = closed_ ? nullptr : session; });
    return session &&
           monitor_.Wait([this] { return active_ || closed_; }, "a session") &&
           monitor_.Get([this] { return active_ && !closed_; });
  }

  // From now on nothing begins and ends in the same period, as if there were a
  // short blindfold all the time.
  void KeepMovingOn() {
    With([step = step_](SessionFiles&) { return *step = 2; });
  }
  // Waits until |count| things have asked for the period since then.
  void WaitUntilAskedForPeriod(uint64_t count) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (With([this](SessionFiles&) { return *period_; }) < 2 * count) {
      ASSERT_LT(std::chrono::steady_clock::now(), deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }

  CefRefPtr<PageView> OpenView() {
    const EngineViewId id = ++last_view_;
    With([id](SessionFiles& files) {
      files.AddTab(id, "tab " + std::to_string(id));
      return true;
    });
    const CefRefPtr<PageView> view = new PageView(
        [id, core = core_, files = files_](AlloyGuestView& created) {
          EXPECT_TRUE(StartPageRequests(
              created, id, core, files,
              {[](const CefRefPtr<AlloyGuestDialogRequest>&) {},
               [](uint64_t) {}}));
        });
    EXPECT_TRUE(session_->CreateView(800, 600, view));
    views_.push_back(view);
    EXPECT_TRUE(view->WaitUntilReady());
    return view;
  }

  void Close() {
    for (const auto& view : views_) {
      view->Release();
    }
    const auto session = monitor_.Get([this] { return session_; });
    if (session) {
      session->Close();
      monitor_.Wait([this] { return closed_; }, "the end of a session");
    }
  }

  Notices& notices() { return *notices_; }

  // AlloyGuestSessionHandler:
  void OnPrepared(CefRefPtr<AlloyGuestSession> session,
                  CefRefPtr<AlloyGuestProtection>,
                  CefRefPtr<AlloyGuestCapabilities>) override {
    session->Accept();
  }
  void OnStateChanged(CefRefPtr<AlloyGuestSession>,
                      const CefString& state) override {
    if (state == "ACTIVE") {
      monitor_.Update([this] { active_ = true; });
    }
  }
  void OnClosed(CefRefPtr<AlloyGuestSession>, const CefString&) override {
    monitor_.Update([this] {
      closed_ = true;
      session_ = nullptr;
    });
  }

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<Notices> notices_ = std::make_shared<Notices>();
  // For the core thread.
  const std::shared_ptr<uint64_t> period_ = std::make_shared<uint64_t>(0);
  const std::shared_ptr<uint64_t> step_ = std::make_shared<uint64_t>(0);
  const std::shared_ptr<SessionFiles> files_;
  std::vector<CefRefPtr<PageView>> views_;
  EngineViewId last_view_ = 0;
  Monitor monitor_;  // Guards the rest.
  bool active_ = false;
  bool closed_ = false;
  CefRefPtr<AlloyGuestSession> session_;

  IMPLEMENT_REFCOUNTING(Guest);
};

// A page that runs |script| for every click. The script sets the title through
// show(), also for what it awaits and what fails.
std::string PageThat(const std::string& script, const std::string& body = "") {
  return "<!doctype html><title>ready</title>"
         "<style>html,body,.all{margin:0;width:100%;height:100%}</style>" +
         body +
         "<script>const show=text=>document.title=text;"
         "onclick=async()=>{try{" +
         script + "}catch(error){show(error.name)}}</script>";
}

class PageRequestsTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(CheckAlloyAbi().matches); }

  void TearDown() override {
    for (const auto& guest : guests_) {
      guest->Close();
    }
    core_.Stop();
    for (const Process& left : Descendants(getpid())) {
      ADD_FAILURE() << "left running: " << left.id << " " << left.command;
    }
  }

  // Null, and a failed test, if the session does not start.
  CefRefPtr<Guest> OpenGuest() {
    guests_.push_back(new Guest(core_.queue()));
    if (guests_.back()->Open()) {
      return guests_.back();
    }
    ADD_FAILURE() << "the session did not start";
    return nullptr;
  }

  // A new view with this page in it.
  CefRefPtr<PageView> OpenPage(Guest& guest, const std::string& html) {
    const std::string path = "/test/" + std::to_string(++pages_);
    server_.SetPage(path, html);
    const CefRefPtr<PageView> view = guest.OpenView();
    view->Go(server_.Url(path));
    return view;
  }

  PageServer server_;
  CoreThread core_;
  std::vector<CefRefPtr<Guest>> guests_;
  int pages_ = 0;
};

// Sends the chosen files to the server, one by one, and shows what they are.
constexpr const char* kUploadScript =
    "const input=document.querySelector('input');"
    "input.oncancel=()=>show('cancelled');"
    "input.onchange=async()=>{let names=[];for(const file of input.files){"
    "names.push([file.webkitRelativePath||file.name,file.type,file.size]);"
    "await fetch('/upload',{method:'POST',body:file})}show(names.join(' '))};"
    "input.click();";

TEST_F(PageRequestsTest, HandsFilesToAPage) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const auto page = OpenPage(
      *guest, PageThat(kUploadScript,
                       "<input type=file multiple hidden accept='.txt,.bin'>"));
  const std::string large = PageServer::FileContent(5'000'000);
  page->Click();
  PageNotice notice = guest->notices().Wait("filepicker.opened");
  EXPECT_EQ(notice.tab, "tab 1");
  EXPECT_EQ(notice.details["kind"], "files");
  EXPECT_EQ(notice.details["accept"], ".txt, .bin");
  const auto error = guest->With([&](SessionFiles& files) {
    return files.AnswerPicker(
        kPerson, 1,
        {{"empty.txt", "", ""}, {"\u05e9 \u20ac.bin", "x/large", large}});
  });
  EXPECT_FALSE(error);
  page->ExpectTitle("empty.txt,text/plain,0 \u05e9 \u20ac.bin,x/large,5000000");
  const std::vector<std::string> uploads = server_.Uploads();
  ASSERT_EQ(uploads.size(), 2u);
  EXPECT_EQ(uploads[0], "");
  EXPECT_TRUE(uploads[1] == large);
}

TEST_F(PageRequestsTest, HandsAFolderToAPage) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const auto page =
      OpenPage(*guest, PageThat(kUploadScript,
                                "<input type=file webkitdirectory "
                                "hidden>"));
  page->Click();
  EXPECT_EQ(guest->notices().Wait("filepicker.opened").details["kind"],
            "folder");
  EXPECT_FALSE(guest->With([](SessionFiles& files) {
    return files.AnswerPicker(
        kPerson, 1,
        {{"top/sub/b.txt", "", "second"}, {"top/a.txt", "", "first"}});
  }));
  page->ExpectTitle("top/a.txt,text/plain,5 top/sub/b.txt,text/plain,6");
  EXPECT_EQ(server_.Uploads(), (std::vector<std::string>{"first", "second"}));
}

TEST_F(PageRequestsTest, APageMayReadAFolderButNotWriteIt) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const auto page = OpenPage(
      *guest,
      PageThat("const top=await showDirectoryPicker();let found=[];"
               "for await(const name of top.keys())found.push(name);"
               "const sub=await top.getDirectoryHandle('sub');"
               "const file=await sub.getFileHandle('b.txt');"
               "found.sort();found.push((await top.resolve(file)).join('/'));"
               "found.push(await(await file.getFile()).text());"
               "try{await top.getFileHandle('new',{create:true})}"
               "catch(error){found.push(error.name)}show(found.join(' '));"));
  page->Click();
  guest->notices().Wait("filepicker.opened");
  EXPECT_FALSE(guest->With([](SessionFiles& files) {
    return files.AnswerPicker(
        kPerson, 1,
        {{"top/sub/b.txt", "", "second"}, {"top/a.txt", "", "first"}});
  }));
  page->ExpectTitle("a.txt sub sub/b.txt second NotAllowedError");
}

TEST_F(PageRequestsTest, TellsAPageThatItsPickerWasRefused) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const auto page =
      OpenPage(*guest, PageThat(kUploadScript, "<input type=file hidden>"));
  page->Click();
  EXPECT_EQ(guest->notices().Wait("filepicker.opened").details["kind"], "file");
  EXPECT_TRUE(guest->With(
      [](SessionFiles& files) { return files.RefusePicker(kPerson, 1); }));
  page->ExpectTitle("cancelled");
}

TEST_F(PageRequestsTest, APickerEndsWithItsPage) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const auto page =
      OpenPage(*guest, PageThat(kUploadScript, "<input type=file hidden>"));
  page->Click();
  guest->notices().Wait("filepicker.opened");
  page->Go(server_.Url("/page/next"));
  EXPECT_EQ(guest->notices().Wait("filepicker.ended").details["state"], "gone");
  EXPECT_EQ(guest->With([](SessionFiles& files) {
    return files.AnswerPicker(kPerson, 1, {{"a", "", ""}});
  }),
            PickerError::kUnknownPicker);
}

constexpr const char* kPasteScript =
    "show('read:'+await navigator.clipboard.readText());";

TEST_F(PageRequestsTest, CopiesInOneTabAndPastesInAnotherOfTheSameSession) {
  const auto guest = OpenGuest();
  const auto other = OpenGuest();
  ASSERT_TRUE(guest && other);
  const std::string text = "\u05e9 \u20ac \U0001F600";
  const auto from =
      OpenPage(*guest, PageThat("await navigator.clipboard.writeText('" + text +
                                "');show('written');"));
  const auto to = OpenPage(*guest, PageThat(kPasteScript));
  const auto elsewhere = OpenPage(*other, PageThat(kPasteScript));
  from->Click();
  from->ExpectTitle("written");
  EXPECT_EQ(guest->notices().Wait("clipboard.written").tab, "tab 1");
  to->Click();
  to->ExpectTitle("read:" + text);
  EXPECT_EQ(guest->notices().Wait("clipboard.read").tab, "tab 2");
  elsewhere->Click();
  elsewhere->ExpectTitle("read:");
  EXPECT_EQ(other->notices().Count("clipboard.written"), 0u);

  const auto read = [](SessionFiles& files) {
    return *files.ReadClipboard(kPerson).contents;
  };
  EXPECT_EQ(guest->With(read).formats.at("text/plain"), text);
  EXPECT_TRUE(other->With(read).formats.empty());
}

TEST_F(PageRequestsTest, RefusesACopyThatCameTooLate) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  guest->With([](SessionFiles& files) {
    return files.WriteClipboard(kPerson, {{{"text/plain", "before"}}, ""});
  });
  const auto page = OpenPage(
      *guest,
      PageThat("await navigator.clipboard.writeText('late');show('written');"));
  const auto to = OpenPage(*guest, PageThat(kPasteScript));
  guest->KeepMovingOn();
  page->Click();
  // Chromium tells the page so whatever the answer is.
  page->ExpectTitle("written");
  guest->WaitUntilAskedForPeriod(2);  // At its start and at its end.
  to->Click();
  to->ExpectTitle("read:before");
  EXPECT_EQ(guest->notices().Count("clipboard.written"), 0u);
}

TEST_F(PageRequestsTest, RefusesACopyThatIsTooLargeAndKeepsTheOldOne) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  guest->With([](SessionFiles& files) {
    return files.WriteClipboard(kPerson, {{{"text/plain", "before"}}, ""});
  });
  const auto page = OpenPage(
      *guest,
      PageThat("await navigator.clipboard.writeText('x'.repeat(" +
               std::to_string(kClipboardLimit + 1) + "));show('written');"));
  const auto to = OpenPage(*guest, PageThat(kPasteScript));
  page->Click();
  EXPECT_EQ(guest->notices().Wait("clipboard.refused").details,
            (std::map<std::string, std::string>{
                {"formats", "text/plain"},
                {"size", std::to_string(kClipboardLimit + 1)},
                {"reason", "too-large"}}));
  to->Click();
  to->ExpectTitle("read:before");
}

TEST_F(PageRequestsTest, EditsWithTheClipboardOfTheSession) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);
  const std::string editor =
      "<div class=all contenteditable>one <b>two</b></div>";
  const auto page = OpenPage(
      *guest, PageThat("", editor) +
                  "<script>document.onclick=()=>show('clicked');"
                  "document.oncopy=()=>show('copied');document.onpaste=event=>{"
                  "event.preventDefault();const data=event.clipboardData;"
                  "show(data.getData('text/html')+'|'+data.getData('text'))}"
                  "</script>");
  page->Click();
  // Alloy brings a click and an edit to the page on different ways, and accepts
  // both before they are there. An edit can overtake the click.
  page->ExpectTitle("clicked");
  page->Edit(MENU_ID_SELECT_ALL);
  page->Edit(MENU_ID_COPY);
  page->ExpectTitle("copied");
  guest->notices().Wait("clipboard.written");
  const ClipboardContents copied = guest->With([](SessionFiles& files) {
    return *files.ReadClipboard(kPerson).contents;
  });
  EXPECT_EQ(copied.formats.at("text/plain"), "one two");
  EXPECT_NE(copied.formats.at("text/html").find("two</b>"), std::string::npos);

  EXPECT_FALSE(guest->With([](SessionFiles& files) {
    return files.WriteClipboard(
        kPerson,
        {{{"text/plain", "\u20ac"}, {"text/html", "<i>\u20ac</i>"}}, ""});
  }));
  page->Edit(MENU_ID_PASTE);
  page->ExpectTitle("<i>\u20ac</i>|\u20ac");
}

TEST_F(PageRequestsTest, AnswersWhatItDoesNotSupportSoThatPagesGoOn) {
  const auto guest = OpenGuest();
  ASSERT_TRUE(guest);

  const auto save = OpenPage(*guest, PageThat("await showSaveFilePicker();"));
  save->Click();
  save->ExpectTitle("AbortError");
  guest->notices().Wait("savepicker.refused");

  const auto full =
      OpenPage(*guest, PageThat("await document.body.requestFullscreen();"
                                "show(!!document.fullscreenElement+' '+"
                                "innerWidth+'x'+innerHeight);"));
  full->Click();
  full->ExpectTitle("true 800x600");
  guest->notices().Wait("fullscreen.allowed");

  const auto menu = OpenPage(*guest, PageThat("show('clicked');") +
                                         "<script>oncontextmenu=()=>"
                                         "show('menu');</script>");
  menu->Click(/*button=*/2);
  menu->ExpectTitle("menu");
  guest->notices().Wait("menu.refused");
  menu->Click();
  menu->ExpectTitle("clicked");

  const auto drag = OpenPage(
      *guest,
      PageThat("show('clicked');", "<div class=all draggable=true>drag</div>") +
          "<script>ondragstart=event=>event.dataTransfer."
          "setData('text','x');ondragend=event=>show('ended '"
          "+event.dataTransfer.dropEffect);</script>");
  drag->Press();
  for (const int x : {105, 115, 130}) {
    drag->Move(x);
  }
  drag->ExpectTitle("ended none");
  guest->notices().Wait("drag.refused");
  drag->Lift(0, 130);
  drag->Click();
  drag->ExpectTitle("clicked");
}

}  // namespace
}  // namespace t1000
