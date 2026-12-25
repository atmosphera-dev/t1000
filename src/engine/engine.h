// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ENGINE_H_
#define T1000_ENGINE_ENGINE_H_

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/page_update.h"

namespace t1000 {

// What the core needs from a browser engine, without any type of that engine.
// Everything here is used on the core thread only: the core calls there, and an
// engine posts its events there.

inline constexpr std::string_view kWriteProtection = "data-writes-denied";
inline constexpr std::string_view kNoProtection = "unavailable";

// The session states the core acts on. Views can be created in the first; the
// others say that the session is ending, and OnClosed() will follow.
inline constexpr std::string_view kEngineStateActive = "ACTIVE";
inline constexpr std::string_view kEngineStateClosing = "CLOSING";
inline constexpr std::string_view kEngineStateFailed = "FAILED";

// Navigation results that are not a network error or an HTTP status.
inline constexpr int kNavigationAborted = -3;
inline constexpr int kNavigationCrashed = -10000;

enum class StorageMode { kMemory, kStateless };

struct EngineSessionOptions {
  StorageMode storage = StorageMode::kMemory;
  bool allow_unprotected = false;
};

constexpr std::string_view RequiredProtection(bool allow_unprotected) {
  return allow_unprotected ? kNoProtection : kWriteProtection;
}

// The engine's report of what it achieved, as text.
struct ProtectionReached {
  std::string filesystem;
  std::string process_coverage;
  std::string scratch;
  std::string sandbox;
  std::string limits;
};

// Chosen by the caller, unique in its session.
using EngineViewId = uint64_t;

// The events of one session. OnClosed() is the last one, after everything the
// session owned is gone.
class EngineSessionEvents {
 public:
  virtual ~EngineSessionEvents() = default;

  // The session waits for Accept() or Close().
  virtual void OnPrepared(const ProtectionReached& protection,
                          const std::vector<std::string>& capabilities) = 0;
  virtual void OnStateChanged(const std::string& state) = 0;
  virtual void OnClosed(const std::string& reason) = 0;

  // Each created view gets OnViewReady(), unless it is closed before, and one
  // OnViewClosed(), its last event.
  virtual void OnViewReady(EngineViewId view) = 0;
  virtual void OnViewClosed(EngineViewId view, const std::string& reason) = 0;
  // A loaded document's title arrives before its completion.
  virtual void OnTitleChanged(EngineViewId view,
                              uint64_t document,
                              const std::string& title) = 0;
  // Exactly once for each request Navigate() returned; |request| is 0 for a
  // load the page started itself. |status| is an HTTP status, 0 if the page has
  // none, or negative: a network error or one of the values above. |document|
  // is 0 if the request never got one.
  virtual void OnNavigationComplete(EngineViewId view,
                                    uint64_t request,
                                    uint64_t document,
                                    int status) = 0;

  // For those who want to know what the page consists of. The first update is
  // complete.
  virtual void OnPageUpdate(EngineViewId, PageUpdate) {}
  // An update got lost, so the next useful one is a complete one. If nobody
  // asks for it, the engine may still send one by itself.
  virtual void OnPageUpdateLost(EngineViewId) {}
};

// Methods return at once; events tell what became of it. Destroying a session
// before its OnClosed() terminates it.
class EngineSession {
 public:
  virtual ~EngineSession() = default;

  // False if the session is not waiting to be accepted, or already over.
  virtual bool Accept() = 0;
  // False if the session is not active; there are no events for |view| then.
  virtual bool CreateView(EngineViewId view, int width, int height) = 0;
  // An ID that grows with every request in this view, or 0 if the view is not
  // ready or does not accept the URL. A new request supersedes the previous
  // one, which then completes with kNavigationAborted.
  virtual uint64_t Navigate(EngineViewId view, const std::string& url) = 0;
  virtual void CloseView(EngineViewId view) = 0;
  // Pages may delay this.
  virtual void Close() = 0;
  // Does not wait for pages. Also valid after Close().
  virtual void Terminate() = 0;

  // Asks for a complete page update.
  virtual void RequestPage(EngineViewId view) = 0;
};

class Engine {
 public:
  virtual ~Engine() = default;

  // Null if the engine cannot start a session at all; there are no events then.
  // The events stop when |events| is gone.
  virtual std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) = 0;

  // False if this machine lacks what write protection needs. A protected
  // session then just fails, so this tells the cause.
  virtual bool OffersWriteProtection() const = 0;
};

}  // namespace t1000

#endif  // T1000_ENGINE_ENGINE_H_
