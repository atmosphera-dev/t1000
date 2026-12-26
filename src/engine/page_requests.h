// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_PAGE_REQUESTS_H_
#define T1000_ENGINE_PAGE_REQUESTS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace t1000 {

// What pages ask of the one who runs the browser: to take a download, to choose
// files, to keep the clipboard. Free of any type of the engine.

// Chosen by the caller of the engine, unique in its session.
using EngineViewId = uint64_t;

struct DownloadOffer {
  std::string name;  // Without a path.
  // The MIME type, as far as the name tells. The engine does not know what the
  // server said.
  std::string type;
  std::string url;
};

enum class DownloadFailure {
  kTooLarge,     // The session's downloads would take more memory than allowed.
  kInterrupted,  // By the network, the server or the engine.
  kCancelled,
  kPageGone,  // The page that started it went away.
};

enum class PickerKind { kFile, kFiles, kFolder };

struct PickerOffer {
  PickerKind kind = PickerKind::kFile;
  std::string title;
  std::string origin;               // Of the page that asks.
  std::vector<std::string> accept;  // MIME types and ".extensions", or none.
};

// A file for a page, or a folder of them. Does not change once a page has it.
struct PickedFile {
  std::string name;  // Without a path.
  std::string type;  // The MIME type, or "" to let the engine guess.
  std::string content;
  bool is_folder = false;
  std::vector<std::shared_ptr<const PickedFile>> children;
};

using PickedFiles = std::vector<std::shared_ptr<const PickedFile>>;

// Nothing refuses. Letting go of it without a call refuses too.
using PickerAnswer = std::function<void(const std::optional<PickedFiles>&)>;

enum class ClipboardBuffer {
  kCopyPaste,
  kSelection,  // What is selected, for the middle mouse button.
};

struct ClipboardContents {
  // By format: "text/plain" and "text/html" in UTF-8, "image/png", and others
  // that only browsers know.
  std::map<std::string, std::string> formats;
  std::string source_url;  // Where HTML was copied, or "".
};

// The most that the formats of one clipboard may have together. Pages are not
// trusted, and all of it is in our memory.
inline constexpr uint64_t kClipboardLimit = uint64_t{64} << 20;

// What a page wants to write, before any of it has arrived.
struct ClipboardOffer {
  ClipboardBuffer buffer = ClipboardBuffer::kCopyPaste;
  std::vector<std::string> formats;
  uint64_t size = 0;  // Of all formats together.
};

// The moment at which a page began to copy something, until the contents are
// here. Means nothing to the engine.
struct CopyStart {
  uint64_t period = 0;       // Of the session, see Sharing::Period().
  uint64_t agents_acts = 0;  // How often agents had acted in the session.
};

// Questions with a fixed answer.
inline constexpr std::string_view kClipboardAllowed = "clipboard.allowed";
inline constexpr std::string_view kDragRefused = "drag.refused";
inline constexpr std::string_view kFullscreenAllowed = "fullscreen.allowed";
inline constexpr std::string_view kMenuRefused = "menu.refused";
inline constexpr std::string_view kSavePickerRefused = "savepicker.refused";

// Takes the requests of one session's pages. Used on the core thread only.
class PageRequests {
 public:
  virtual ~PageRequests() = default;

  // |download| is unique in the session. False refuses it. Otherwise it ends
  // with a completion or a failure; what comes later is to be ignored.
  virtual bool OnDownload(EngineViewId view,
                          const std::string& download,
                          const DownloadOffer& offer) = 0;
  // These return false if the download cannot go on.
  virtual bool OnDownloadBytes(const std::string& download,
                               uint64_t offset,
                               std::string_view bytes) = 0;
  virtual bool OnDownloadResized(const std::string& download,
                                 uint64_t size) = 0;
  virtual bool OnDownloadComplete(const std::string& download) = 0;
  virtual void OnDownloadFailed(const std::string& download,
                                DownloadFailure failure) = 0;
  // For an engine that goes on with a download. Nothing if it has ended.
  virtual std::optional<uint64_t> DownloadSize(
      const std::string& download) const = 0;
  virtual std::string DownloadBytes(const std::string& download,
                                    uint64_t offset,
                                    uint64_t size) const = 0;

  // |request| is unique in the view.
  virtual void OnFilePicker(EngineViewId view,
                            uint64_t request,
                            const PickerOffer& offer,
                            PickerAnswer answer) = 0;
  // The page does not wait for an answer any more, or has got one.
  virtual void OnFilePickerGone(EngineViewId view, uint64_t request) = 0;

  // Nothing refuses it. Otherwise the engine fetches the contents and calls one
  // of the two below with the same offer, and the first with what this
  // returned.
  virtual std::optional<CopyStart> OnClipboardOffer(
      EngineViewId view,
      const ClipboardOffer& offer) = 0;
  // False if this comes too late. Then nothing has changed, and the engine
  // refuses the copy. (Chromium does not pass that on to the page.)
  virtual bool OnClipboardWrite(EngineViewId view,
                                const ClipboardOffer& offer,
                                ClipboardContents contents,
                                const CopyStart& start) = 0;
  // The contents are not to be had any more.
  virtual void OnClipboardLost(const ClipboardOffer& offer) = 0;
  // Tells of a read; the engine takes the content from Clipboard().
  virtual void OnClipboardRead(EngineViewId view,
                               ClipboardBuffer buffer,
                               const std::string& format) = 0;
  // What the page in |view| may have of it now. Views can differ in that.
  virtual const ClipboardContents& Clipboard(EngineViewId view,
                                             ClipboardBuffer buffer) const = 0;
  // Never 0, and another number after every change of that.
  virtual uint64_t ClipboardVersion(EngineViewId view,
                                    ClipboardBuffer buffer) const = 0;

  // The engine itself has given one of the fixed answers above.
  virtual void OnAnswered(EngineViewId view, std::string_view answer) = 0;
};

}  // namespace t1000

#endif  // T1000_ENGINE_PAGE_REQUESTS_H_
