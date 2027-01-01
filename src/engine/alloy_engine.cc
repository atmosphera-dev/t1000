// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_engine.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "engine/alloy_certificates.h"
#include "engine/alloy_input.h"
#include "engine/alloy_page_requests.h"
#include "engine/alloy_page_update.h"
#include "engine/cursor_name.h"
#include "engine/landlock.h"
#include "engine/popup_page.h"
#include "engine/session_clock.h"
#include "include/alloy/alloy_guard.h"
#include "include/alloy/alloy_guest_accessibility.h"
#include "include/alloy/alloy_guest_devtools.h"
#include "include/alloy/alloy_guest_integration.h"
#include "include/alloy/alloy_guest_media.h"
#include "include/alloy/alloy_guest_session.h"
#include "include/alloy/alloy_guest_stream.h"
#include "include/alloy/alloy_status.h"
#include "include/internal/cef_types.h"

namespace t1000 {
namespace {

static_assert(kNavigationCrashed == ALLOY_GUEST_NAVIGATION_RENDERER_CRASHED);
static_assert(kNavigationAborted == ERR_ABORTED);

constexpr const char* kCapabilityNames[] = {
    "linux_lock",  "stream",        "media",
    "integration", "accessibility", "namespace_lock",
    "capture",     "gpu_pictures",  "certificates",
};

ProtectionReached CopyProtection(AlloyGuestProtection& protection) {
  ProtectionReached copy;
  copy.filesystem = protection.GetFilesystem().ToString();
  copy.process_coverage = protection.GetProcessCoverage().ToString();
  copy.scratch = protection.GetScratchBacking().ToString();
  copy.sandbox = protection.GetSandbox().ToString();
  copy.limits = protection.GetLimits().ToString();
  return copy;
}

std::vector<std::string> CopyCapabilities(
    AlloyGuestCapabilities& capabilities) {
  std::vector<std::string> available;
  for (const char* name : kCapabilityNames) {
    if (capabilities.IsAvailable(name)) {
      available.emplace_back(name);
    }
  }
  return available;
}

// Sound comes in packets of 10 ms, and up to 64 of them may wait.
constexpr int kSoundRate = 48000;
constexpr int kSoundFrames = kSoundRate / 100;
constexpr uint32_t kSoundSlots = 64;
constexpr uint64_t kSoundBudget =
    kSoundSlots * kSoundFrames * 2 * sizeof(float);

// How often the clocks are compared.
constexpr int kComparisons = 5;

// The most pictures a second that Alloy makes of a changing page.
constexpr int kFrameRate = 30;

PictureInfo DescribeFrame(AlloyGuestFrame& frame,
                          double scale,
                          std::shared_ptr<const SessionClock> clock) {
  PictureInfo info;
  info.surface = frame.GetSurface() == 0 ? Surface::kPage : Surface::kDropDown;
  info.document = frame.GetDocumentId();
  info.generation = frame.GetGeneration();
  info.sequence = frame.GetSequence();
  info.capture_time_us = frame.GetCaptureTimeUs();
  info.begin_time_us = info.capture_time_us;
  if (frame.HasReferenceTime()) {
    info.begin_time_us =
        std::min(info.begin_time_us, frame.GetReferenceTimeUs());
  }
  info.width = frame.GetWidth();
  info.height = frame.GetHeight();
  info.stride = frame.GetStride();
  info.scale = scale;
  info.clock = std::move(clock);
  return info;
}

// A frame that Alloy has left on the graphics card.
class AlloyCardPicture final : public CardPicture {
 public:
  AlloyCardPicture(CefRefPtr<AlloyGuestFrame> frame,
                   std::shared_ptr<CardReader> card,
                   std::function<void()> read)
      : frame_(std::move(frame)),
        card_(std::move(card)),
        read_(std::move(read)) {}
  AlloyCardPicture(const AlloyCardPicture&) = delete;
  AlloyCardPicture& operator=(const AlloyCardPicture&) = delete;

  // Alloy uses the memory again once nobody holds the frame. It wants a fence
  // only from those who let go before the card is done.
  bool Read(uint8_t* pixels, size_t size) override {
    const CefRefPtr<AlloyGpuBuffer> buffer = frame_->GetGpuBuffer();
    CardImage image;
    image.device = buffer->GetAdapterDevice();
    image.format = buffer->GetDrmFormat();
    image.modifier = buffer->GetModifier();
    image.width = frame_->GetWidth();
    image.height = frame_->GetHeight();
    for (size_t i = 0; i < buffer->GetPlaneCount(); ++i) {
      image.planes.push_back({UniqueFd(buffer->CopyPlaneHandle(i)),
                              buffer->GetPlaneStride(i),
                              buffer->GetPlaneOffset(i)});
    }
    image.finished = UniqueFd(buffer->CopyAcquireFence());
    const bool read = card_->Read(image, pixels, size);
    if (read) {
      read_();
    }
    return read;
  }

 private:
  const CefRefPtr<AlloyGuestFrame> frame_;
  const std::shared_ptr<CardReader> card_;
  const std::function<void()> read_;
};

const char* StorageModeName(StorageMode storage) {
  return storage == StorageMode::kStateless ? "stateless" : "memory";
}

class AlloySession;

// Alloy calls the bridges on the session's own thread, and each view's
// StreamBridge on another one. They copy what an event says and post it to the
// core thread, where AlloySession handles it. Only what a view shows goes
// straight to its stream. They own
// nothing of Alloy's, so its references to them make no cycle, and they outlive
// a session and a core thread that are gone.
class Bridge {
 public:
  using Action = std::function<void(AlloySession&)>;

  Bridge(std::shared_ptr<TaskQueue> core, std::weak_ptr<AlloySession> session)
      : core_(std::move(core)), session_(std::move(session)) {}

  void Post(Action action) const {
    core_->Post([session = session_, action = std::move(action)] {
      if (const auto alive = session.lock()) {
        action(*alive);
      }
    });
  }

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<AlloySession> session_;
};

class SessionBridge final : public AlloyGuestSessionHandler {
 public:
  SessionBridge(Bridge bridge, bool has_lists)
      : bridge_(std::move(bridge)), has_lists_(has_lists) {}
  SessionBridge(const SessionBridge&) = delete;
  SessionBridge& operator=(const SessionBridge&) = delete;

  void OnPrepared(CefRefPtr<AlloyGuestSession> session,
                  CefRefPtr<AlloyGuestProtection> protection,
                  CefRefPtr<AlloyGuestCapabilities> capabilities) override;
  void OnStateChanged(CefRefPtr<AlloyGuestSession> session,
                      const CefString& state) override;
  void OnClosed(CefRefPtr<AlloyGuestSession> session,
                const CefString& reason) override;

 private:
  void TellActive(bool is_aggressive);

  const Bridge bridge_;
  const bool has_lists_;
  // The session is active, and nobody has been told yet.
  bool holds_active_ = false;

  IMPLEMENT_REFCOUNTING(SessionBridge);
};

// Alloy calls this one like the bridge of the session.
class AdModeCallback final : public AlloyGuardUpdateCallback {
 public:
  explicit AdModeCallback(std::function<void(bool applied)> done)
      : done_(std::move(done)) {}
  AdModeCallback(const AdModeCallback&) = delete;
  AdModeCallback& operator=(const AdModeCallback&) = delete;

  void OnComplete(bool applied) override { done_(applied); }

 private:
  const std::function<void(bool applied)> done_;

  IMPLEMENT_REFCOUNTING(AdModeCallback);
};

class StreamBridge final : public AlloyGuestStreamHandler {
 public:
  StreamBridge(Bridge bridge,
               EngineViewId id,
               std::shared_ptr<EngineViewStream> stream,
               std::shared_ptr<const SessionClock> clock,
               std::shared_ptr<CardReader> card)
      : bridge_(std::move(bridge)),
        id_(id),
        stream_(std::move(stream)),
        clock_(std::move(clock)),
        card_(std::move(card)) {}
  StreamBridge(const StreamBridge&) = delete;
  StreamBridge& operator=(const StreamBridge&) = delete;

  void OnConfigured(uint64_t generation,
                    int width,
                    int height,
                    double scale) override;
  void OnFrame(CefRefPtr<AlloyGuestFrame> frame) override;
  void OnPopup(bool visible,
               const CefRect& bounds,
               uint64_t generation) override;
  void OnUnavailable() override;
  void OnInteraction(CefRefPtr<AlloyGuestInteraction> interaction) override;
  void OnWindowOpen(CefRefPtr<AlloyGuestPopup> popup,
                    const CefString& url,
                    const CefString& name,
                    int disposition,
                    bool user_gesture,
                    const CefRect& bounds) override;
  void OnWindowRetired(uint64_t popup, const CefString& reason) override;
  void OnCursor(int type,
                CefRefPtr<CefBinaryValue> pixels,
                int width,
                int height,
                int hotspot_x,
                int hotspot_y,
                double image_scale,
                uint64_t generation) override;

  // Not used:
  void OnImeBounds(const CefRange&,
                   const std::vector<CefRect>&,
                   uint64_t) override {}
  void OnClosed() override {}

 private:
  const Bridge bridge_;
  const EngineViewId id_;
  const std::shared_ptr<EngineViewStream> stream_;
  const std::shared_ptr<const SessionClock> clock_;
  const std::shared_ptr<CardReader> card_;  // Null if the CPU draws.
  double scale_ = 1;                        // Used on the stream's thread only.

  IMPLEMENT_REFCOUNTING(StreamBridge);
};

class ViewBridge final : public AlloyGuestViewHandler {
 public:
  // |prepare| gets the view when it exists, before it goes anywhere. |stream|
  // may be null.
  ViewBridge(Bridge bridge,
             EngineViewId id,
             std::function<void(AlloyGuestView&)> prepare,
             std::shared_ptr<EngineViewStream> stream,
             std::shared_ptr<const SessionClock> clock,
             std::shared_ptr<CardReader> card)
      : bridge_(std::move(bridge)),
        id_(id),
        prepare_(std::move(prepare)),
        stream_(std::move(stream)),
        clock_(std::move(clock)),
        card_(std::move(card)) {}
  ViewBridge(const ViewBridge&) = delete;
  ViewBridge& operator=(const ViewBridge&) = delete;

  void OnReady(CefRefPtr<AlloyGuestView> view) override;
  void OnTitleChanged(CefRefPtr<AlloyGuestView> view,
                      uint64_t document,
                      const CefString& title) override;
  void OnNavigationComplete(CefRefPtr<AlloyGuestView> view,
                            uint64_t request,
                            uint64_t document,
                            int status) override;
  void OnClosed(CefRefPtr<AlloyGuestView> view,
                const CefString& reason) override;

  void OnNavigationStateChanged(CefRefPtr<AlloyGuestView> view,
                                const CefString& url,
                                bool can_go_back,
                                bool can_go_forward,
                                bool is_loading) override;
  void OnRendererGone(CefRefPtr<AlloyGuestView> view,
                      uint64_t document) override;

 private:
  // Starts the stream and the description of the page.
  void Follow(AlloyGuestView& view);

  const Bridge bridge_;
  const EngineViewId id_;
  const std::function<void(AlloyGuestView&)> prepare_;
  const std::shared_ptr<EngineViewStream> stream_;
  const std::shared_ptr<const SessionClock> clock_;
  const std::shared_ptr<CardReader> card_;  // Null if the CPU draws.

  IMPLEMENT_REFCOUNTING(ViewBridge);
};

class CatchUpBridge final : public AlloyEffectiveProtectionCallback {
 public:
  CatchUpBridge(Bridge bridge, EngineViewId id, uint64_t number)
      : bridge_(std::move(bridge)), id_(id), number_(number) {}
  CatchUpBridge(const CatchUpBridge&) = delete;
  CatchUpBridge& operator=(const CatchUpBridge&) = delete;

  void OnComplete(CefRefPtr<AlloyEffectiveProtection> found) override;

 private:
  const Bridge bridge_;
  const EngineViewId id_;
  const uint64_t number_;

  IMPLEMENT_REFCOUNTING(CatchUpBridge);
};

// Alloy calls this one on a thread of its own.
class PageBridge final : public AlloyGuestAccessibilityHandler {
 public:
  PageBridge(Bridge bridge, EngineViewId id)
      : bridge_(std::move(bridge)), id_(id) {}
  PageBridge(const PageBridge&) = delete;
  PageBridge& operator=(const PageBridge&) = delete;

  void OnUpdate(CefRefPtr<CefDictionaryValue> update) override;
  void OnUnavailable() override;
  void OnClosed() override {}

 private:
  const Bridge bridge_;
  const EngineViewId id_;

  IMPLEMENT_REFCOUNTING(PageBridge);
};

// Alloy calls this one on another thread of its own.
class MediaBridge final : public AlloyGuestMediaHandler {
 public:
  // |stream| may be null.
  MediaBridge(Bridge bridge,
              EngineViewId id,
              std::shared_ptr<EngineViewStream> stream,
              std::shared_ptr<const SessionClock> clock)
      : bridge_(std::move(bridge)),
        id_(id),
        stream_(std::move(stream)),
        clock_(std::move(clock)) {}
  MediaBridge(const MediaBridge&) = delete;
  MediaBridge& operator=(const MediaBridge&) = delete;

  void OnClockSample(int64_t offset_us,
                     uint64_t uncertainty_us,
                     uint64_t generation) override;
  void OnAudioPacket(CefRefPtr<AlloyGuestAudioPacket> packet) override;
  void OnStreamState(const CefString&, uint64_t) override {}
  void OnUnavailable() override {}
  void OnClosed() override {}

  // Whether somebody listens to what the view plays.
  bool IsHeard() const { return stream_ && stream_->WantsSound(); }

 private:
  const Bridge bridge_;
  const EngineViewId id_;
  const std::shared_ptr<EngineViewStream> stream_;
  const std::shared_ptr<const SessionClock> clock_;

  IMPLEMENT_REFCOUNTING(MediaBridge);
};

// Alloy calls this one on another thread of its own.
class ToolsBridge final : public AlloyGuestDevToolsHandler {
 public:
  explicit ToolsBridge(std::shared_ptr<EngineToolsReceiver> receiver)
      : receiver_(std::move(receiver)) {}
  ToolsBridge(const ToolsBridge&) = delete;
  ToolsBridge& operator=(const ToolsBridge&) = delete;

  void OnMessage(const void* message, size_t size) override {
    receiver_->OnToolsMessage({static_cast<const char*>(message), size});
  }
  void OnUnavailable() override {}  // OnClosed() follows.
  void OnClosed() override { receiver_->OnToolsClosed(); }

 private:
  const std::shared_ptr<EngineToolsReceiver> receiver_;

  IMPLEMENT_REFCOUNTING(ToolsBridge);
};

// Used on the core thread only, except that it may be destroyed elsewhere once
// that thread has ended. Holds its Alloy references until the final callback.
class AlloySession final : public EngineSession,
                           public std::enable_shared_from_this<AlloySession> {
 public:
  AlloySession(std::shared_ptr<TaskQueue> core,
               std::weak_ptr<EngineSessionEvents> events,
               std::shared_ptr<Cards> cards,
               std::shared_ptr<CardReader> card = nullptr)
      : core_(std::move(core)),
        events_(std::move(events)),
        cards_(std::move(cards)),
        card_(std::move(card)) {}
  AlloySession(const AlloySession&) = delete;
  AlloySession& operator=(const AlloySession&) = delete;

  ~AlloySession() override {
    if (session_) {
      session_->Terminate();
    }
  }

  bool Start(const EngineSessionOptions& options, const std::string& lists) {
    const char* const storage = StorageModeName(options.storage);
    const std::string protection(RequiredProtection(options.allow_unprotected));
    CefRefPtr<AlloyGuestSettings> settings;
    if (card_) {
      // The card draws only if the pictures stay there as well.
      settings = AlloyCreateGuestGpuSettings(storage, "keep", protection,
                                             options.allow_unprotected, lists,
                                             card_->node(), "", true);
      if (!settings) {
        RefuseCard("the browser does not take it");
      }
    }
    if (!settings) {
      settings = AlloyCreateGuestSettings(storage, "keep", protection,
                                          options.allow_unprotected, lists);
    }
    if (settings) {
      session_ = AlloyStartGuestSession(
          settings, new SessionBridge(Link(), !lists.empty()));
    }
    return !!session_;
  }

  void WaitForCards(const EngineSessionOptions& options,
                    const std::string& lists) {
    cards_->WhenReady([weak = weak_from_this(), options, lists] {
      if (const auto session = weak.lock(); session && !session->is_ending_) {
        session->card_ = session->cards_->Choose();
        if (!session->Start(options, lists)) {
          session->Closed("failed");
        }
      }
    });
  }

  void ReadPicture() {
    if (card_health_.ReadPicture()) {
      if (cards_ && card_) {
        cards_->HasReadPicture(card_->node());
      }
    }
  }

  // EngineSession:
  bool Accept() override { return session_ && session_->Accept(); }

  bool CreateView(EngineViewId view,
                  const ViewSize& size,
                  std::shared_ptr<EngineViewStream> stream) override {
    if (!session_ ||
        !session_->CreateView(size.width, size.height,
                              new ViewBridge(Link(), view, Preparation(view),
                                             stream, clock_, card_))) {
      return false;
    }
    views_.emplace(view, View(size, std::move(stream)));
    return true;
  }

  uint64_t Navigate(EngineViewId view, const std::string& url) override {
    AlloyGuestView* const ready = ReadyView(view);
    return ready ? ready->Navigate(url) : 0;
  }
  uint64_t GoBack(EngineViewId view) override {
    AlloyGuestView* const ready = ReadyView(view);
    return ready ? ready->GoBack() : 0;
  }
  uint64_t GoForward(EngineViewId view) override {
    AlloyGuestView* const ready = ReadyView(view);
    return ready ? ready->GoForward() : 0;
  }
  uint64_t Reload(EngineViewId view, bool ignore_cache) override {
    AlloyGuestView* const ready = ReadyView(view);
    return ready ? ready->Reload(ignore_cache) : 0;
  }
  void Stop(EngineViewId view) override {
    if (AlloyGuestView* const ready = ReadyView(view)) {
      ready->Stop();
    }
  }

  void ResizeView(EngineViewId id, const ViewSize& size) override {
    const auto found = views_.find(id);
    if (found != views_.end() && found->second.ready &&
        found->second.geometry.Want(size)) {
      Configure(found->second);
    }
  }

  bool AcceptPopup(EnginePopupId id,
                   EngineViewId view,
                   const ViewSize& size,
                   std::shared_ptr<EngineViewStream> stream) override {
    const auto popup = popups_.extract(id);
    if (popup.empty() || !popup.mapped().popup->Attach(
                             size.width, size.height, size.scale,
                             new ViewBridge(Link(), view, Preparation(view),
                                            stream, clock_, card_))) {
      return false;
    }
    views_.emplace(view, View(size, std::move(stream)))
        .first->second.awaited.emplace();
    return true;
  }

  void RefusePopup(EnginePopupId id) override {
    const auto popup = popups_.extract(id);
    if (!popup.empty()) {
      popup.mapped().popup->Deny();
    }
  }

  void CloseView(EngineViewId view) override {
    const auto found = views_.find(view);
    if (found == views_.end()) {
      return;
    }
    found->second.closing = true;
    if (found->second.view) {
      found->second.view->Close();
    }
  }

  void Close() override {
    card_health_.EndRequested();
    is_ending_ = true;
    if (session_) {
      session_->Close();
    } else {
      ClosedLater("closed");
    }
  }

  void Terminate() override {
    card_health_.EndRequested();
    is_ending_ = true;
    if (session_) {
      session_->Terminate();
    } else {
      ClosedLater("closed");
    }
  }

  void HandlePageRequests(std::weak_ptr<PageRequests> requests) override {
    requests_ = std::move(requests);
  }

  uint64_t SendInput(EngineViewId view,
                     const std::string& source,
                     uint64_t document,
                     uint64_t geometry,
                     const Input& input) override {
    const auto found = views_.find(view);
    if (found == views_.end() || !found->second.ready) {
      return 0;
    }
    return SendAlloyInput(*found->second.view,
                          {source, document, geometry, found->second.drop_down},
                          input);
  }

  bool AnswerDialog(EngineViewId view,
                    uint64_t id,
                    bool accept,
                    const std::string& text) override {
    const auto found = views_.find(view);
    if (found == views_.end()) {
      return false;
    }
    const auto dialog = found->second.dialogs.extract(id);
    return !dialog.empty() && AnswerAlloyDialog(*dialog.mapped(), accept, text);
  }

  void AnnounceClipboardChange() override {
    for (const auto& [id, view] : views_) {
      const auto integration =
          view.view ? view.view->GetIntegration() : nullptr;
      if (integration) {
        integration->ClipboardChanged();
      }
    }
  }

  void OpenTools(EngineViewId id,
                 std::shared_ptr<EngineToolsReceiver> receiver) override {
    const auto found = views_.find(id);
    if (found == views_.end() || found->second.closing) {
      return receiver->OnToolsClosed();
    }
    View& view = found->second;
    view.tools = nullptr;
    view.tools_receiver = std::move(receiver);
    if (view.view) {
      StartTools(view);
    }
  }

  bool SendToTools(EngineViewId id, const std::string& message) override {
    const auto found = views_.find(id);
    if (found == views_.end()) {
      return false;
    }
    View& view = found->second;
    if (view.tools) {
      return view.tools->SendMessage(message.data(), message.size());
    }
    if (view.tools_receiver) {
      view.unsent.push_back(message);
      return true;
    }
    return false;
  }

  void CloseTools(EngineViewId id) override {
    const auto found = views_.find(id);
    if (found != views_.end() && found->second.tools) {
      found->second.tools->Stop();
    }
  }

  // Alloy describes and draws a page anew when the view gets a size, even if
  // that is the one it has. An open list as well.
  void DescribeAgain(EngineViewId view) override {
    const auto found = views_.find(view);
    if (found != views_.end() && found->second.view && !found->second.closing &&
        found->second.configured &&
        found->second.geometry.Want(found->second.geometry.wanted())) {
      Configure(found->second);
    }
  }

  // Alloy sends its answers to such a query in one line with all else that a
  // view tells on its session's own thread.
  void CatchUp(EngineViewId view, uint64_t number) override {
    if (AlloyGuestView* const ready = ReadyView(view)) {
      ready->GetEffectiveProtection("https://t1000.invalid",
                                    new CatchUpBridge(Link(), view, number));
    }
  }

  // All views of a session have the same clock.
  void StartClock(EngineViewId id) override {
    const auto found = views_.find(id);
    if (clock_->ToMachineTime(0) || found == views_.end() ||
        !AttachMedia(id, found->second)) {
      return;
    }
    comparisons_ = 0;
    CompareClocks(id);
  }

  void StartSound(EngineViewId id) override {
    const auto found = views_.find(id);
    if (found == views_.end() || found->second.has_sound ||
        !AttachMedia(id, found->second)) {
      return;
    }
    View& view = found->second;
    view.has_sound = view.view->GetMedia()->Start(
        view.media, kSoundRate, CEF_CHANNEL_LAYOUT_STEREO, kSoundFrames,
        kSoundSlots, kSoundBudget);
  }

  // Taking the sound of a page costs both sides something for as long as it
  // plays. Whoever listens calls StartSound() afterwards, so if nobody does by
  // now, a later one starts it again.
  void StopUnheardSound(EngineViewId id) {
    const auto found = views_.find(id);
    if (found != views_.end() && found->second.has_sound &&
        !found->second.media->IsHeard()) {
      found->second.view->GetMedia()->Stop();
      found->second.has_sound = false;
    }
  }

  void RequestPage(EngineViewId view) override {
    if (const auto page = PageOf(view)) {
      page->Resync();
    }
  }

  bool CanPausePages() const override { return true; }

  void PausePage(EngineViewId view) override {
    if (const auto page = PageOf(view)) {
      page->Pause();
    }
  }

  void ResumePage(EngineViewId view) override {
    if (const auto page = PageOf(view)) {
      page->Resume();
    }
  }

  // For the bridges:
  std::shared_ptr<EngineSessionEvents> events() const { return events_.lock(); }

  // Each comparison takes a way to the guest and back, and the shortest one
  // says the most.
  void ClocksCompared(
      EngineViewId id,
      const std::optional<std::pair<int64_t, uint64_t>>& found) {
    if (found) {
      clock_->Set(found->first, found->second);
    }
    if (comparisons_ < kComparisons) {
      CompareClocks(id);
    }
  }

  void ViewCreated(EngineViewId id, const CefRefPtr<AlloyGuestView>& view) {
    const auto found = views_.find(id);
    if (found == views_.end()) {
      return;
    }
    found->second.view = view;
    if (found->second.closing) {
      view->Close();
    }
    if (found->second.tools_receiver) {
      StartTools(found->second);
    }
  }

  // Nobody gets to use the view until Alloy has begun to describe its page, or
  // says that it cannot. If the view streams, it also needs its size first.
  void PageAnswered(EngineViewId id) {
    const auto found = views_.find(id);
    if (found != views_.end()) {
      found->second.described = true;
      ReportWhenReady(id, found->second);
    }
  }

  // |take| tells a popup's page what has happened, and returns whether it is
  // there now. Nobody gets to use the view before that.
  void LookForPopupPage(EngineViewId id,
                        const std::function<bool(PopupPage&)>& take) {
    const auto found = views_.find(id);
    if (found != views_.end() && found->second.awaited &&
        take(*found->second.awaited)) {
      found->second.awaited.reset();
      ReportWhenReady(id, found->second);
    }
  }

  void ViewConfigured(EngineViewId id,
                      uint64_t generation,
                      const ViewSize& size) {
    const auto found = views_.find(id);
    if (found == views_.end() || found->second.closing) {
      return;
    }
    if (const auto receiver = events()) {
      receiver->OnViewGeometry(id, generation);
    }
    View& view = found->second;
    if (!view.geometry.Reached(size)) {
      Configure(view);
    } else if (!view.ready) {
      view.configured = true;
      ReportWhenReady(id, view);
    } else if (const auto receiver = events()) {
      receiver->OnViewResized(id, size);
    }
  }

  void PopupOffered(EngineViewId opener,
                    EnginePopupId id,
                    const CefRefPtr<AlloyGuestPopup>& popup,
                    const std::string& url) {
    const auto found = views_.find(opener);
    const auto receiver = events();
    if (found == views_.end() || found->second.closing || !receiver) {
      popup->Deny();
      return;
    }
    popups_.emplace(id, Popup{popup, opener});
    receiver->OnPopupOffered(opener, id, url);
  }

  void PopupEnded(EnginePopupId id) {
    const auto receiver = events();
    if (popups_.erase(id) > 0 && receiver) {
      receiver->OnPopupEnded(id);
    }
  }

  // Alloy could not do something. Before the view has its size, that was
  // starting its stream, and such a view is of no use. Nothing asked for later
  // depends on this.
  void StreamUnavailable(EngineViewId id) {
    const auto found = views_.find(id);
    if (found != views_.end() && !found->second.configured) {
      CloseView(id);
    }
  }

  // Alloy tells of the page and of the end of the view on different threads, so
  // these may come after the end. Then nobody wants to know.
  // A page that has opened a dialog says nothing more until it is answered. So
  // a view that still waits for its page is as ready as it gets.
  void DialogOpened(EngineViewId id,
                    const CefRefPtr<AlloyGuestDialogRequest>& request) {
    const auto found = views_.find(id);
    const auto receiver = events();
    if (found == views_.end() || found->second.closing || !receiver) {
      return;
    }
    View& view = found->second;
    const PageDialog dialog = ReadDialog(*request);
    view.dialogs.emplace(dialog.id, request);
    view.described = true;
    view.awaited.reset();
    ReportWhenReady(id, view);
    receiver->OnDialogOpened(id, dialog);
  }

  void DialogEnded(EngineViewId id, uint64_t dialog) {
    const auto found = views_.find(id);
    if (found == views_.end()) {
      return;
    }
    found->second.dialogs.erase(dialog);
    if (const auto receiver = events()) {
      receiver->OnDialogEnded(id, dialog);
    }
  }

  // Alloy asks for a view only once it has told that it is there.
  CertificateAnswer CertificateAsked(uint64_t alloy_view,
                                     const CertificateQuestion& question) {
    const auto receiver = events();
    for (const auto& [id, view] : views_) {
      if (receiver && view.view && view.view->GetId() == alloy_view) {
        return receiver->OnCertificateQuestion(id, question);
      }
    }
    return CertificateAnswer::kRefuseAll;
  }

  void DropDownMoved(EngineViewId id, const std::optional<ViewRect>& bounds) {
    const auto found = views_.find(id);
    if (found != views_.end()) {
      found->second.drop_down = bounds;
    }
  }

  void PageUpdated(EngineViewId id, PageUpdate update) {
    PageAnswered(id);
    const auto receiver = events();
    if (receiver && views_.contains(id)) {
      update.clock = clock_;
      receiver->OnPageUpdate(id, std::move(update));
    }
  }

  void PageUpdateLost(EngineViewId id) {
    PageAnswered(id);
    const auto receiver = events();
    if (receiver && views_.contains(id)) {
      receiver->OnPageUpdateLost(id);
    }
  }

  void ViewClosed(EngineViewId id, const std::string& reason) {
    // Alloy ends these without telling when it closes their opener.
    std::vector<EnginePopupId> orphans;
    for (const auto& [popup, offered] : popups_) {
      if (offered.opener == id) {
        orphans.push_back(popup);
      }
    }
    for (const EnginePopupId popup : orphans) {
      PopupEnded(popup);
    }
    views_.erase(id);
    if (const auto receiver = events()) {
      receiver->OnViewClosed(id, reason);
    }
  }

  void Prepared(const ProtectionReached& reached,
                const std::vector<std::string>& capabilities) {
    if (card_ && std::find(capabilities.begin(), capabilities.end(),
                           "gpu_pictures") == capabilities.end()) {
      RefuseCard(ReasonAgainstCard(reached.limits));
    }
    if (const auto receiver = events()) {
      receiver->OnGraphics(
          card_ ? Graphics{card_->node(), ""}
                : Graphics{"", cards_ ? cards_->why_none() : card_problem_});
      receiver->OnPrepared(reached, capabilities);
    }
  }

  void Closed(const std::string& reason) {
    if (closed_) {
      return;
    }
    closed_ = true;
    if (cards_ && card_ && card_health_.EndedEarly()) {
      cards_->HasEndedEarly(card_->node(), reason);
    }
    views_.clear();
    popups_.clear();
    session_ = nullptr;
    if (const auto receiver = events()) {
      receiver->OnClosed(reason);
    }
  }

  void StateChanged(const std::string& state) {
    if (state == kEngineStateFailed) {
      card_health_.EngineFailed();
    }
    if (const auto receiver = events()) {
      receiver->OnStateChanged(state);
    }
  }

 private:
  struct View {
    View(const ViewSize& size, std::shared_ptr<EngineViewStream> to)
        : geometry(size), stream(std::move(to)), configured(!stream) {}

    CefRefPtr<AlloyGuestView> view;  // Null until Alloy has created it.
    ViewGeometry geometry;
    std::shared_ptr<EngineViewStream> stream;
    std::optional<ViewRect> drop_down;
    CefRefPtr<AlloyGuestDevTools> tools;  // Null until they have started.
    std::shared_ptr<EngineToolsReceiver> tools_receiver;  // Until then.
    std::vector<std::string> unsent;                      // Likewise.
    bool configured;                   // It has its size, or does not stream.
    bool described = false;            // Alloy has begun to describe its page.
    std::optional<PopupPage> awaited;  // Of a popup, until its page is there.
    // Those not answered yet, by their ID.
    std::map<uint64_t, CefRefPtr<AlloyGuestDialogRequest>> dialogs;
    bool ready = false;
    bool closing = false;
    CefRefPtr<MediaBridge> media;  // For its sound and clock, once needed.
    bool has_sound = false;        // It gives its sound.
  };

  struct Popup {
    CefRefPtr<AlloyGuestPopup> popup;
    EngineViewId opener;
  };

  // Null if it is not ready, or gone.
  AlloyGuestView* ReadyView(EngineViewId id) const {
    const auto found = views_.find(id);
    return found != views_.end() && found->second.ready
               ? found->second.view.get()
               : nullptr;
  }

  static void StartTools(View& view) {
    const auto receiver = std::exchange(view.tools_receiver, nullptr);
    const auto commands = std::exchange(view.unsent, {});
    view.tools = view.view->GetDevTools();
    if (!view.tools || !view.tools->Start(new ToolsBridge(receiver))) {
      view.tools = nullptr;
      return receiver->OnToolsClosed();
    }
    for (const std::string& command : commands) {
      if (!view.tools->SendMessage(command.data(), command.size())) {
        // Nobody would ever hear of it. So all of them are over.
        view.tools->Stop();
        view.tools = nullptr;
        return;
      }
    }
  }

  // Null if the view has none yet, or none any more.
  CefRefPtr<AlloyGuestAccessibility> PageOf(EngineViewId id) const {
    const auto found = views_.find(id);
    return found != views_.end() && found->second.view
               ? found->second.view->GetAccessibility()
               : nullptr;
  }

  // For the clock, which needs no sound, and for the sound. False if the view
  // cannot give them yet.
  bool AttachMedia(EngineViewId id, View& view) {
    if (view.media) {
      return true;
    }
    const auto media = view.view ? view.view->GetMedia() : nullptr;
    const CefRefPtr<MediaBridge> bridge =
        new MediaBridge(Link(), id, view.stream, clock_);
    if (media && media->Attach(bridge)) {
      view.media = bridge;
    }
    return !!view.media;
  }

  void CompareClocks(EngineViewId id) {
    const auto found = views_.find(id);
    const auto media = found != views_.end() && found->second.view
                           ? found->second.view->GetMedia()
                           : nullptr;
    if (media && media->SynchronizeClock()) {
      ++comparisons_;
    }
  }

  void ReportWhenReady(EngineViewId id, View& view) {
    if (view.ready || view.closing || !view.described || !view.configured ||
        view.awaited) {
      return;
    }
    view.ready = true;
    if (const auto receiver = events()) {
      receiver->OnViewReady(id);
    }
  }

  void Configure(View& view) {
    const ViewSize& size = view.geometry.wanted();
    if (const auto stream = view.view->GetStream()) {
      stream->Configure(size.width, size.height, size.scale, kFrameRate);
    }
  }

  void RefuseCard(const std::string& reason) {
    if (cards_) {
      cards_->Refuse(card_->node(), reason);
    }
    card_problem_ = reason;
    card_ = nullptr;
  }

  Bridge Link() { return Bridge(core_, weak_from_this()); }

  // Like Alloy's final callback, this must run after the caller has finished
  // using its session. In particular SessionManager's BeginClose still owns a
  // reference into its map until Close() returns.
  void ClosedLater(const std::string& reason) {
    Link().Post([reason](AlloySession& session) { session.Closed(reason); });
  }

  // What a new view needs before its page can ask for anything.
  std::function<void(AlloyGuestView&)> Preparation(EngineViewId id) {
    const AlloyDialogs dialogs{
        [id, bridge = Link()](CefRefPtr<AlloyGuestDialogRequest> request) {
          bridge.Post([id, request](AlloySession& session) {
            session.DialogOpened(id, request);
          });
        },
        [id, bridge = Link()](uint64_t request) {
          bridge.Post([id, request](AlloySession& session) {
            session.DialogEnded(id, request);
          });
        }};
    return [id, core = core_, requests = requests_,
            dialogs](AlloyGuestView& view) {
      StartPageRequests(view, id, core, requests, dialogs);
    };
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<EngineSessionEvents> events_;
  const std::shared_ptr<Cards> cards_;
  std::shared_ptr<CardReader> card_;  // Null if the CPU draws.
  std::string card_problem_;
  CardSessionHealth card_health_;
  bool closed_ = false;
  bool is_ending_ = false;  // Because we want it to.
  const std::shared_ptr<SessionClock> clock_ = std::make_shared<SessionClock>();
  int comparisons_ = 0;  // Of the clocks.
  std::weak_ptr<PageRequests> requests_;
  CefRefPtr<AlloyGuestSession> session_;
  std::map<EngineViewId, View> views_;
  std::map<EnginePopupId, Popup> popups_;  // Those not decided about.
};

void SessionBridge::OnPrepared(CefRefPtr<AlloyGuestSession>,
                               CefRefPtr<AlloyGuestProtection> protection,
                               CefRefPtr<AlloyGuestCapabilities> capabilities) {
  bridge_.Post(
      [reached = CopyProtection(*protection),
       available = CopyCapabilities(*capabilities)](AlloySession& session) {
        session.Prepared(reached, available);
      });
}

void SessionBridge::OnStateChanged(CefRefPtr<AlloyGuestSession> guest,
                                   const CefString& state) {
  if (state == std::string(kEngineStateActive)) {
    // Now, because nobody can have created a view yet. Without a handler Alloy
    // refuses everything.
    guest->SetCertificateHandler(MakeCertificateHandler(
        [bridge = bridge_](uint64_t view, const CertificateQuestion& question,
                           const AnswerCertificate& answer) {
          bridge.Post([view, question, answer](AlloySession& asked) {
            answer(asked.CertificateAsked(view, question));
          });
        }));
    // Each guest starts with the standard mode. Whoever hears that the session
    // is active may open a page at once, so the mode has to count by then.
    holds_active_ = true;
    const CefRefPtr<SessionBridge> self = this;
    if (!guest->SetAdblockMode(ALLOY_ADBLOCK_AGGRESSIVE,
                               new AdModeCallback([self](bool applied) {
                                 self->TellActive(applied);
                               }))) {
      TellActive(false);
    }
    return;
  }
  holds_active_ = false;  // It is closing already.
  bridge_.Post([name = state.ToString()](AlloySession& session) {
    session.StateChanged(name);
  });
}

void SessionBridge::TellActive(bool is_aggressive) {
  if (!std::exchange(holds_active_, false)) {
    return;
  }
  const AdBlocking blocking = !has_lists_     ? AdBlocking::kNone
                              : is_aggressive ? AdBlocking::kAggressive
                                              : AdBlocking::kStandard;
  bridge_.Post([blocking](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnAdBlocking(blocking);
      session.StateChanged(std::string(kEngineStateActive));
    }
  });
}

void SessionBridge::OnClosed(CefRefPtr<AlloyGuestSession>,
                             const CefString& reason) {
  bridge_.Post([text = reason.ToString()](AlloySession& session) {
    session.Closed(text);
  });
}

void ViewBridge::OnReady(CefRefPtr<AlloyGuestView> view) {
  prepare_(*view);
  bridge_.Post([id = id_, view](AlloySession& session) {
    session.ViewCreated(id, view);
  });
  Follow(*view);
}

void PageBridge::OnUpdate(CefRefPtr<CefDictionaryValue> update) {
  std::optional<PageUpdate> read = ReadPageUpdate(*update);
  if (!read) {
    return OnUnavailable();
  }
  // Shared, because an action has to be copyable. It runs once.
  bridge_.Post([id = id_, page = std::make_shared<PageUpdate>(
                              std::move(*read))](AlloySession& session) {
    session.PageUpdated(id, std::move(*page));
  });
}

void PageBridge::OnUnavailable() {
  bridge_.Post(
      [id = id_](AlloySession& session) { session.PageUpdateLost(id); });
}

void MediaBridge::OnAudioPacket(CefRefPtr<AlloyGuestAudioPacket> packet) {
  if (!IsHeard()) {
    bridge_.Post(
        [id = id_](AlloySession& session) { session.StopUnheardSound(id); });
    return;
  }
  SoundInfo info;
  info.time_us = packet->GetReferenceTimeUs();
  info.clock = clock_;
  info.rate = packet->GetSampleRate();
  info.channels = packet->GetChannels();
  info.frames = packet->GetFrames();
  stream_->OnSound(info, [&packet](std::vector<float>& samples) {
    const size_t size = samples.size() * sizeof(float);
    return packet->GetByteSize() == size &&
           packet->ReadSamples(samples.data(), size, 0) == size;
  });
}

void MediaBridge::OnClockSample(int64_t offset_us,
                                uint64_t uncertainty_us,
                                uint64_t generation) {
  // Generation 0 stands for a comparison that failed.
  const auto found = generation > 0
                         ? std::optional(std::pair(offset_us, uncertainty_us))
                         : std::nullopt;
  bridge_.Post([id = id_, found](AlloySession& session) {
    session.ClocksCompared(id, found);
  });
}

void ViewBridge::Follow(AlloyGuestView& view) {
  const CefRefPtr<PageBridge> page = new PageBridge(bridge_, id_);
  const CefRefPtr<AlloyGuestAccessibility> accessibility =
      view.GetAccessibility();
  if (!accessibility || !accessibility->Start(page)) {
    page->OnUnavailable();
  }
  if (!stream_) {
    return;
  }
  const CefRefPtr<AlloyGuestStream> stream = view.GetStream();
  if (!stream ||
      !stream->Start(new StreamBridge(bridge_, id_, stream_, clock_, card_),
                     card_ ? kCardPictureSlots : kPictureSlots,
                     card_ ? kCardPictureBudget : kPictureBudget)) {
    bridge_.Post(
        [id = id_](AlloySession& session) { session.StreamUnavailable(id); });
  }
}

void ViewBridge::OnTitleChanged(CefRefPtr<AlloyGuestView>,
                                uint64_t document,
                                const CefString& title) {
  bridge_.Post([id = id_, document,
                text = title.ToString()](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnTitleChanged(id, document, text);
    }
    session.LookForPopupPage(
        id, [&](PopupPage& page) { return page.TitleChanged(document, text); });
  });
}

void ViewBridge::OnNavigationComplete(CefRefPtr<AlloyGuestView>,
                                      uint64_t request,
                                      uint64_t document,
                                      int status) {
  bridge_.Post([id = id_, request, document, status](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnNavigationComplete(id, request, document, status);
    }
    session.LookForPopupPage(
        id, [&](PopupPage& page) { return page.Loaded(document, status); });
  });
}

void ViewBridge::OnNavigationStateChanged(CefRefPtr<AlloyGuestView>,
                                          const CefString& url,
                                          bool can_go_back,
                                          bool can_go_forward,
                                          bool is_loading) {
  bridge_.Post([id = id_, state = NavigationState{url.ToString(), can_go_back,
                                                  can_go_forward, is_loading}](
                   AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnNavigationState(id, state);
    }
  });
}

void ViewBridge::OnRendererGone(CefRefPtr<AlloyGuestView>, uint64_t) {
  bridge_.Post([id = id_](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnPageCrashed(id);
    }
  });
}

void CatchUpBridge::OnComplete(CefRefPtr<AlloyEffectiveProtection> found) {
  if (!found) {
    return;  // Alloy has given up, which may have overtaken something.
  }
  bridge_.Post([id = id_, number = number_](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnCaughtUp(id, number);
    }
  });
}

void ViewBridge::OnClosed(CefRefPtr<AlloyGuestView>, const CefString& reason) {
  bridge_.Post([id = id_, text = reason.ToString()](AlloySession& session) {
    session.ViewClosed(id, text);
  });
}

void StreamBridge::OnConfigured(uint64_t generation,
                                int width,
                                int height,
                                double scale) {
  scale_ = scale;
  const ViewSize size{width, height, scale};
  stream_->OnGeometry(generation, size);
  bridge_.Post([id = id_, generation, size](AlloySession& session) {
    session.ViewConfigured(id, generation, size);
  });
}

void StreamBridge::OnFrame(CefRefPtr<AlloyGuestFrame> frame) {
  PictureInfo info = DescribeFrame(*frame, scale_, clock_);
  // With a card, some still come from the CPU: while the card's process starts
  // again, or for good if it fails too often.
  if (frame->GetGpuBuffer()) {
    info.stride = size_t{4} * info.width;
    return stream_->OnCardPicture(
        info,
        std::make_shared<AlloyCardPicture>(frame, card_, [bridge = bridge_] {
          bridge.Post([](AlloySession& session) { session.ReadPicture(); });
        }));
  }
  stream_->OnPicture(info, [&frame, this](uint8_t* pixels, size_t size) {
    const bool read = frame->ReadPixels(pixels, size, 0) == size;
    if (read && card_) {
      bridge_.Post([](AlloySession& session) { session.ReadPicture(); });
    }
    return read;
  });
}

void StreamBridge::OnPopup(bool visible, const CefRect& bounds, uint64_t) {
  const auto list = visible
                        ? std::optional(ViewRect{bounds.x, bounds.y,
                                                 bounds.width, bounds.height})
                        : std::nullopt;
  stream_->OnDropDown(list);
  bridge_.Post([id = id_, list](AlloySession& session) {
    session.DropDownMoved(id, list);
  });
}

void StreamBridge::OnUnavailable() {
  bridge_.Post(
      [id = id_](AlloySession& session) { session.StreamUnavailable(id); });
}

void StreamBridge::OnInteraction(CefRefPtr<AlloyGuestInteraction> interaction) {
  bridge_.Post(
      [id = id_, input = interaction->GetId(),
       outcome = interaction->GetOutcome().ToString()](AlloySession& session) {
        if (const auto events = session.events()) {
          events->OnInputDone(id, input, outcome);
        }
      });
}

void StreamBridge::OnWindowOpen(CefRefPtr<AlloyGuestPopup> popup,
                                const CefString& url,
                                const CefString&,
                                int,
                                bool,
                                const CefRect&) {
  bridge_.Post([opener = id_, id = popup->GetId(), popup,
                address = url.ToString()](AlloySession& session) {
    session.PopupOffered(opener, id, popup, address);
  });
}

void StreamBridge::OnWindowRetired(uint64_t popup, const CefString&) {
  bridge_.Post([popup](AlloySession& session) { session.PopupEnded(popup); });
}

void StreamBridge::OnCursor(int type,
                            CefRefPtr<CefBinaryValue>,
                            int,
                            int,
                            int,
                            int,
                            double,
                            uint64_t) {
  const auto cursor = static_cast<cef_cursor_type_t>(type);
  bridge_.Post([id = id_,
                name = std::string(CursorName(cursor))](AlloySession& session) {
    if (const auto events = session.events()) {
      events->OnCursorChanged(id, name);
    }
  });
}

}  // namespace

AlloyEngine::AlloyEngine(std::shared_ptr<TaskQueue> core,
                         std::string lists,
                         const CardsConfig& cards,
                         std::function<void(const std::string&)> tell)
    : core_(std::move(core)),
      lists_(std::move(lists)),
      cards_(std::make_shared<Cards>(FindCards(cards, "/dev/dri"),
                                     CardReader::Open,
                                     std::move(tell))) {
  cards_->StartTrials(core_, [core = core_](std::shared_ptr<CardReader> card,
                                            CardTrial::Done done) {
    return CardTrial::Start(
        core,
        [core, card](std::weak_ptr<EngineSessionEvents> events) {
          auto session = std::make_shared<AlloySession>(core, std::move(events),
                                                        nullptr, card);
          // Our fixed, network-free page needs no write protection. A host's
          // inability to enforce it is not evidence against the graphics card.
          return session->Start({.allow_unprotected = true}, "") ? session
                                                                 : nullptr;
        },
        std::move(done));
  });
}

std::shared_ptr<EngineSession> AlloyEngine::StartSession(
    const EngineSessionOptions& options,
    std::weak_ptr<EngineSessionEvents> events) {
  auto session = std::make_shared<AlloySession>(core_, std::move(events),
                                                cards_, cards_->Choose());
  if (cards_->ready()) {
    return session->Start(options, lists_) ? session : nullptr;
  }
  session->WaitForCards(options, lists_);
  return session;
}

bool AlloyEngine::OffersWriteProtection() const {
  return ReadLandlockAbi() >= kRequiredLandlockAbi;
}

}  // namespace t1000
