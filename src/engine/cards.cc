// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/cards.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <system_error>
#include <utility>

#include "commands/base64.h"
#include "commands/json.h"

namespace t1000 {
namespace {

constexpr std::string_view kNodeName = "renderD";
constexpr ViewSize kTrialSize{64, 64};
constexpr EngineViewId kTrialView = 1;
constexpr std::chrono::seconds kTrialLimit{10};
constexpr std::chrono::seconds kPictureLimit{3};

class TrialPage final : public CardTrial,
                        public EngineSessionEvents,
                        public EngineViewStream,
                        public std::enable_shared_from_this<TrialPage> {
 public:
  TrialPage(std::shared_ptr<TaskQueue> core, Done done)
      : core_(std::move(core)), done_(std::move(done)) {}
  ~TrialPage() override {
    CancelTimers();
    if (session_) {
      session_->Terminate();
    }
  }

  void Start(const StartSession& start) {
    timer_ = core_->PostDelayed(kTrialLimit, [weak = weak_from_this()] {
      if (const auto alive = weak.lock()) {
        alive->Complete(alive->DeadlineReason());
      }
    });
    session_ = start(weak_from_this());
    if (!session_) {
      Complete("the engine could not start the trial");
    }
  }

  void Cancel() override { Complete("T1000 stopped during the trial"); }

  void OnPrepared(const ProtectionReached& protection,
                  const std::vector<std::string>& capabilities) override {
    if (outcome_) {
      return;
    }
    if (std::find(capabilities.begin(), capabilities.end(), "gpu_pictures") ==
        capabilities.end()) {
      EndWork(ReasonAgainstCard(protection.limits));
    } else if (!session_->Accept()) {
      EndWork("the engine refused the trial");
    }
  }
  void OnGraphics(const Graphics& graphics) override {
    if (graphics.card.empty()) {
      EndWork(graphics.why_cpu.empty() ? "the engine used the CPU in the trial"
                                       : graphics.why_cpu);
    }
  }
  void OnStateChanged(const std::string& state) override {
    if (!outcome_ && state == kEngineStateActive &&
        !session_->CreateView(kTrialView, kTrialSize, shared_from_this())) {
      EndWork("the engine could not draw the trial");
    }
  }
  void OnClosed(const std::string& reason) override {
    const std::string error =
        outcome_.value_or("the engine crashed in the trial");
    Complete(error.empty() && reason != "closed"
                 ? "the engine crashed in the trial"
                 : error);
  }
  void OnViewReady(EngineViewId view) override {
    if (!outcome_) {
      request_ = session_->Navigate(view, CardTrialPage());
      if (request_ == 0) {
        EndWork("the engine could not load the trial");
      }
    }
  }
  void OnViewClosed(EngineViewId, const std::string&) override {
    if (!outcome_) {
      EndWork("the engine lost the trial page");
    }
  }
  void OnTitleChanged(EngineViewId, uint64_t, const std::string&) override {}
  void OnNavigationComplete(EngineViewId,
                            uint64_t request,
                            uint64_t document,
                            int status) override {
    if (!outcome_ && request != 0 && request == request_) {
      if (status < 0 || document == 0) {
        EndWork("the engine could not load the trial");
      } else {
        document_ = document;
      }
    }
  }
  void OnGeometry(uint64_t, const ViewSize&) override {}
  void OnDropDown(const std::optional<ViewRect>&) override {}
  void OnPicture(const PictureInfo& info, const PixelReader& read) override {
    Observe(info, read, false);
  }
  void OnCardPicture(const PictureInfo& info,
                     std::shared_ptr<CardPicture> card) override {
    Observe(
        info,
        [card](uint8_t* pixels, size_t size) {
          return card->Read(pixels, size);
        },
        true);
  }

 private:
  // Reading runs on the stream thread, never on the core. Only four sampled
  // colors cross back. A late frame cannot revive a stopped trial.
  void Observe(const PictureInfo& info, const PixelReader& read, bool on_card) {
    const int stage = ReadCardTrialPicture(info, read);
    core_->Post(
        [weak = weak_from_this(), document = info.document, stage, on_card] {
          if (const auto alive = weak.lock()) {
            alive->SawPicture(document, stage, on_card);
          }
        });
  }
  void SawPicture(uint64_t document, int stage, bool on_card) {
    if (outcome_ || document_ == 0 || document != document_) {
      return;
    }
    if (!picture_timer_) {
      picture_timer_ =
          core_->PostDelayed(kPictureLimit, [weak = weak_from_this()] {
            if (const auto alive = weak.lock(); alive && !alive->outcome_) {
              alive->Complete(alive->DeadlineReason());
            }
          });
    }
    if (!on_card) {
      EndWork("the engine used the CPU in the trial");
    } else if (stage < 0) {
      last_bad_picture_ = "the picture could not be read in the trial";
    } else if (stage == 0) {
      last_bad_picture_ = "the picture had wrong colors in the trial";
    } else {
      seen_ |= stage;
      if (seen_ == 3) {
        EndWork("");
      }
    }
  }
  std::string DeadlineReason() const {
    if (outcome_) {
      return outcome_->empty() ? "the engine hung in the trial" : *outcome_;
    }
    return last_bad_picture_.empty() ? "the engine hung in the trial"
                                     : last_bad_picture_;
  }
  void CancelTimers() {
    for (auto* timer : {&timer_, &picture_timer_}) {
      if (*timer) {
        core_->Cancel(**timer);
        timer->reset();
      }
    }
  }
  void EndWork(const std::string& error) {
    if (outcome_ || !done_) {
      return;
    }
    outcome_ = error;
    session_->Terminate();
    // Normally OnClosed reports only after Alloy has reaped the private guest.
    // The original deadline also bounds a missing teardown callback.
  }
  void Complete(const std::string& error) {
    const auto done = std::exchange(done_, {});
    if (!done) {
      return;
    }
    CancelTimers();
    if (const auto session = std::exchange(session_, {})) {
      session->Terminate();
    }
    outcome_ = error;
    done(error);
  }

  const std::shared_ptr<TaskQueue> core_;
  Done done_;
  std::shared_ptr<EngineSession> session_;
  std::optional<TaskQueue::TaskId> timer_;
  std::optional<TaskQueue::TaskId> picture_timer_;
  std::optional<std::string> outcome_;
  std::string last_bad_picture_;
  uint64_t request_ = 0;
  uint64_t document_ = 0;
  int seen_ = 0;
};

// Whether Alloy takes this as a render node in |directory|.
bool IsRenderNode(const std::filesystem::path& node,
                  const std::filesystem::path& directory) {
  const std::string name = node.filename();
  return node.parent_path() == directory && name.starts_with(kNodeName) &&
         name.size() > kNodeName.size() &&
         std::all_of(name.begin() + kNodeName.size(), name.end(),
                     [](char digit) { return digit >= '0' && digit <= '9'; });
}

// Why this user cannot use the node, or "".
std::string ProblemWith(const std::filesystem::path& node) {
  if (access(node.c_str(), R_OK | W_OK) == 0) {
    return "";
  }
  return errno == EACCES ? "this user may not open " + node.string() +
                               " (on most systems the group \"render\" may)"
                         : node.string() + ": " + std::strerror(errno);
}

std::vector<std::filesystem::path> NodesIn(
    const std::filesystem::path& directory) {
  std::vector<std::filesystem::path> nodes;
  std::error_code error;
  for (std::filesystem::directory_iterator entry(directory, error), end;
       !error && entry != end; entry.increment(error)) {
    if (IsRenderNode(entry->path(), directory)) {
      nodes.push_back(entry->path());
    }
  }
  // Linux numbers them with three digits.
  std::sort(nodes.begin(), nodes.end());
  return nodes;
}

// The node behind |configured|, which can be a link, or why there is none.
std::filesystem::path Resolve(const std::filesystem::path& configured,
                              const std::filesystem::path& directory,
                              std::string& problem) {
  std::error_code error;
  const std::filesystem::path node =
      std::filesystem::canonical(configured, error);
  if (error) {
    problem = configured.string() + ": " + error.message();
  } else if (!IsRenderNode(node, directory)) {
    problem = configured.string() + " does not lead to a render node like " +
              (directory / "renderD128").string();
  }
  return node;
}

}  // namespace

std::shared_ptr<CardTrial> CardTrial::Start(std::shared_ptr<TaskQueue> core,
                                            const StartSession& start,
                                            Done done) {
  auto trial = std::make_shared<TrialPage>(std::move(core), std::move(done));
  trial->Start(start);
  return trial;
}

std::string CardTrialPage() {
  // No fonts, network, plugins, storage or sound. The lower left square changes
  // every few animation frames; the other three catch channel/order mistakes.
  return "data:text/html;base64," + ToBase64(R"html(<!doctype html>
<style>html,body{margin:0;width:64px;height:64px}
body{display:grid;grid-template:32px 32px/32px 32px}
div:nth-child(1){background:rgb(200,30,60)}
div:nth-child(2){background:rgb(20,160,70)}
div:nth-child(3){background:rgb(40,80,220)}
div:nth-child(4){background:rgb(250,210,10)}</style>
<div></div><div></div><div id="moving"></div><div></div>
<script>let n=0;function next(){moving.style.background=
(++n%20<10)?"rgb(40,80,220)":"rgb(255,255,255)";
requestAnimationFrame(next)}requestAnimationFrame(next)</script>)html");
}

int ReadCardTrialPicture(const PictureInfo& info, const PixelReader& read) {
  if (info.surface != Surface::kPage || info.width != kTrialSize.width ||
      info.height != kTrialSize.height || info.stride != 4u * info.width) {
    return -1;
  }
  std::array<uint8_t, 64 * 64 * 4> pixels{};
  if (!read(pixels.data(), pixels.size())) {
    return -1;
  }
  const auto matches = [&pixels](int x, int y, std::array<int, 4> wanted) {
    const size_t offset = 4 * (64 * y + x);
    for (size_t c = 0; c < wanted.size(); ++c) {
      if (std::abs(pixels[offset + c] - wanted[c]) > 2) {
        return false;
      }
    }
    return true;
  };
  if (!matches(16, 16, {60, 30, 200, 255}) ||
      !matches(48, 16, {70, 160, 20, 255}) ||
      !matches(48, 48, {10, 210, 250, 255})) {
    return 0;
  }
  if (matches(16, 48, {220, 80, 40, 255})) {
    return 1;
  }
  return matches(16, 48, {255, 255, 255, 255}) ? 2 : 0;
}

FoundCards FindCards(const CardsConfig& config,
                     const std::filesystem::path& directory) {
  FoundCards found;
  if (!config.enabled) {
    found.why_none = "graphics.card is \"none\"";
    return found;
  }
  std::vector<std::filesystem::path> nodes;
  if (config.node.empty()) {
    nodes = NodesIn(directory);
  } else {
    nodes = {Resolve(config.node, directory, found.why_none)};
    if (!found.why_none.empty()) {
      return found;
    }
  }
  for (const std::filesystem::path& node : nodes) {
    const std::string problem = ProblemWith(node);
    if (problem.empty()) {
      found.nodes.push_back(node);
    } else if (found.why_none.empty()) {
      found.why_none = problem;
    }
  }
  if (!found.nodes.empty()) {
    found.why_none.clear();
  } else if (found.why_none.empty()) {
    found.why_none = "there is no graphics card in " + directory.string();
  }
  return found;
}

std::string ReasonAgainstCard(const std::string& limits) {
  const Json read = Json::parse(limits, nullptr, false);
  if (read.is_object()) {
    const auto reason = read.find("gpu_pictures");
    if (reason != read.end() && reason->is_string()) {
      return *reason;
    }
  }
  return "the browser does not say why";
}

Cards::Cards(FoundCards found,
             Open open,
             std::function<void(const std::string&)> tell)
    : found_(std::move(found)), open_(std::move(open)), tell_(std::move(tell)) {
  if (found_.nodes.empty()) {
    ready_ = true;
    tell_("pages are drawn on the CPU: " + found_.why_none);
  }
}

Cards::~Cards() {
  if (trial_) {
    trial_->Cancel();
  }
}

void Cards::StartTrials(std::shared_ptr<TaskQueue> core, Trial trial) {
  core_ = std::move(core);
  start_trial_ = std::move(trial);
  TryNext();
}

void Cards::WhenReady(TaskQueue::Task ready) {
  if (ready_) {
    ready();
  } else {
    waiting_.push_back(std::move(ready));
  }
}

std::shared_ptr<CardReader> Cards::Choose() {
  return ready_ ? reader_ : nullptr;
}

void Cards::TryNext() {
  ready_ = false;
  while (!candidate_ && !found_.nodes.empty()) {
    const std::string node = found_.nodes.front();
    CardReader::Opened opened = open_(node);
    candidate_ = std::move(opened.reader);
    if (candidate_) {
      core_->Post([weak = weak_from_this(), node] {
        if (const auto alive = weak.lock()) {
          alive->trial_ = alive->start_trial_(
              alive->candidate_, [weak, node](const std::string& error) {
                if (const auto cards = weak.lock()) {
                  cards->TrialEnded(node, error);
                }
              });
        }
      });
      return;
    } else {
      Refuse(node, opened.error);
    }
  }
  TellReady();
}

void Cards::TrialEnded(const std::string& node, const std::string& error) {
  trial_.reset();
  if (error.empty()) {
    reader_ = std::exchange(candidate_, nullptr);
    tell_("pages are drawn on the graphics card " + node);
    TellReady();
  } else {
    candidate_.reset();
    Refuse(node, error);
    TryNext();
  }
}

void Cards::TellReady() {
  ready_ = true;
  const auto waiting = std::exchange(waiting_, {});
  for (const auto& ready : waiting) {
    ready();
  }
}

void Cards::Refuse(const std::string& node, const std::string& reason) {
  const auto refused =
      std::find(found_.nodes.begin(), found_.nodes.end(), node);
  if (refused == found_.nodes.end()) {
    return;  // Another session has said so.
  }
  const bool was_selected = refused == found_.nodes.begin();
  const bool was_ready = ready_;
  if (was_selected) {
    reader_.reset();
  }
  found_.nodes.erase(refused);
  found_.why_none = node + ": " + reason;
  tell_("the graphics card " + found_.why_none + ". " +
        (found_.nodes.empty() ? "New pages are drawn on the CPU"
                              : "New sessions try the next one"));
  if (was_selected && was_ready && core_) {
    TryNext();
  }
}

void Cards::HasReadPicture(const std::string& node) {
  if (suspected_ == node) {
    suspected_.clear();
  }
}

void Cards::HasEndedEarly(const std::string& node, const std::string& reason) {
  if (reason != "failed") {
    return;  // Alloy names all that it knows, and none of that is the card.
  }
  if (suspected_ != node) {
    suspected_ = node;
    return;
  }
  suspected_.clear();
  Refuse(node, "two sessions in a row ended before their first read picture");
}

}  // namespace t1000
