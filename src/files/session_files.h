// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FILES_SESSION_FILES_H_
#define T1000_FILES_SESSION_FILES_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/page_requests.h"
#include "files/downloads.h"
#include "files/picked_files.h"
#include "session/caller.h"
#include "session/periods.h"

namespace t1000 {

// Something a page asked for, or what became of it. Tells names, sizes, types
// and states, never contents. The kinds, with their details:
//   download.started    download, name, type
//   download.ended      the same, state ("complete" or "failed"), size, reason
//   filepicker.opened   picker, kind ("file", "files" or "folder"), accept
//   filepicker.ended    picker, state ("answered", "refused" or "gone"), and
//                       for an answer: names, files (how many), size
//   clipboard.written   formats, size
//   clipboard.refused   formats, size, reason ("too-large")
//   clipboard.read      format, size
// and the fixed answers in engine/page_requests.h, without details.
struct PageNotice {
  std::string kind;
  std::string tab;
  std::map<std::string, std::string> details;
  // The one to tell it in, see PeriodToTell().
  uint64_t period = 0;
  uint64_t load = 0;  // As in JournalEvent.
};

enum class ClipboardError {
  // The name of a format is empty or not ASCII, which would keep pages from
  // reading any format.
  kBadFormat,
  kTooLarge,  // See kClipboardLimit.
};

// Counts up from 1 in each session.
using PickerId = uint64_t;

struct PickerInfo {
  PickerId id = 0;
  std::string tab;
  PickerOffer offer;
  Periods periods;  // Of the page's question only.
};

struct ClipboardView {
  const ClipboardContents* contents = nullptr;  // Null: not for this caller.
  bool is_private = false;                      // See IsPrivate().
};

// What one session's pages exchange with the world outside: downloads, files
// for them, and a clipboard of its own. All in memory, and gone with the
// session. Used on the core thread only.
//
// Whatever is kept here says from which periods it is, and callers say who they
// are: agents do not find what came under a blindfold, also when that is over.
//
// Pages get what was copied under it only as long as it lasts, and only for a
// person: the last input of their tab was a person's, and no agent has acted on
// the tab since the copy began. The second is because a page may read the
// clipboard some time after the input that made it do so.
class SessionFiles final : public PageRequests {
 public:
  struct Callbacks {
    // None may call this object. The first tells the period the session is in,
    // see Sharing::Period(), and the second that of what a view tells now: a
    // little after a blindfold it is still the one under it.
    std::function<uint64_t()> period;
    std::function<uint64_t(EngineViewId view)> period_of;
    std::function<void(PageNotice)> notice;
    std::function<void()> clipboard_changed;
  };

  SessionFiles(uint64_t download_limit, Callbacks callbacks);
  SessionFiles(const SessionFiles&) = delete;
  SessionFiles& operator=(const SessionFiles&) = delete;

  // For callers. After the end of the session there is nothing here.

  std::vector<DownloadInfo> ListDownloads(const Caller& caller) const;
  // See Downloads::Read().
  DownloadChunk ReadDownload(const Caller& caller,
                             DownloadId download,
                             uint64_t offset,
                             uint64_t size) const;

  // Takes the download off the list, and its bytes out of the limit. One that
  // is running ends as cancelled. False if there is no such download.
  bool RemoveDownload(const Caller& caller, DownloadId download);

  // Those that wait for an answer, the oldest first.
  std::vector<PickerInfo> ListPickers(const Caller& caller) const;
  // Hands over the files. After an error the picker still waits. That the page
  // got them shows only in the page.
  std::optional<PickerError> AnswerPicker(const Caller& caller,
                                          PickerId picker,
                                          std::vector<UploadFile> files);
  // Whether the page opened it under a blindfold. False if there is none.
  bool IsPrivatePicker(PickerId picker) const;
  // The tab that opened it. "" if there is no such picker for |caller|.
  std::string TabOfPicker(const Caller& caller, PickerId picker) const;
  // False if there is no such picker.
  bool RefusePicker(const Caller& caller, PickerId picker);

  // Valid until the clipboard changes.
  ClipboardView ReadClipboard(const Caller& caller) const;
  // Replaces everything in the clipboard, or nothing after an error.
  std::optional<ClipboardError> WriteClipboard(const Caller& caller,
                                               ClipboardContents contents);

  // For the session manager.

  // The blindfold is over. A page could show what was copied under it to all.
  void EmptyPrivateClipboard();
  void AddTab(EngineViewId view, const std::string& tab);
  // Input is about to reach the tab, or something else that a page can answer
  // by reading the clipboard.
  void OnActed(EngineViewId view, bool by_person);
  // Ends what the tab still waits for.
  void RemoveTab(EngineViewId view);
  // Forgets everything and refuses all that still comes.
  void End();

  // PageRequests:
  bool OnDownload(EngineViewId view,
                  const std::string& download,
                  const DownloadOffer& offer) override;
  bool OnDownloadBytes(const std::string& download,
                       uint64_t offset,
                       std::string_view bytes) override;
  bool OnDownloadResized(const std::string& download, uint64_t size) override;
  bool OnDownloadComplete(const std::string& download) override;
  void OnDownloadFailed(const std::string& download,
                        DownloadFailure failure) override;
  std::optional<uint64_t> DownloadSize(
      const std::string& download) const override;
  std::string DownloadBytes(const std::string& download,
                            uint64_t offset,
                            uint64_t size) const override;
  void OnFilePicker(EngineViewId view,
                    uint64_t request,
                    const PickerOffer& offer,
                    PickerAnswer answer) override;
  void OnFilePickerGone(EngineViewId view, uint64_t request) override;
  std::optional<CopyStart> OnClipboardOffer(
      EngineViewId view,
      const ClipboardOffer& offer) override;
  bool OnClipboardWrite(EngineViewId view,
                        const ClipboardOffer& offer,
                        ClipboardContents contents,
                        const CopyStart& start) override;
  void OnClipboardLost(const ClipboardOffer& offer) override;
  void OnClipboardRead(EngineViewId view,
                       ClipboardBuffer buffer,
                       const std::string& format) override;
  const ClipboardContents& Clipboard(EngineViewId view,
                                     ClipboardBuffer buffer) const override;
  uint64_t ClipboardVersion(EngineViewId view,
                            ClipboardBuffer buffer) const override;
  void OnAnswered(EngineViewId view, std::string_view answer) override;

 private:
  struct Picker {
    PickerInfo info;
    EngineViewId view = 0;
    uint64_t request = 0;
    PickerAnswer answer;
  };
  struct Tab {
    std::string handle;
    bool person_was_last = false;  // To act on it.
    uint64_t last_agents_act = 0;  // By |agents_acts_|. 0: there was none.
  };
  struct Buffer {
    ClipboardContents contents;
    Periods periods;
    uint64_t version = 1;
    // An agent has written it with a command, so it knows it.
    bool is_from_agent = false;
    uint64_t agents_acts = 0;  // See CopyStart.
  };
  using Details = std::map<std::string, std::string>;

  std::string TabOf(EngineViewId view) const;
  // Of something that happens now, or to a thing of these |periods|.
  // What a page has just done.
  void TellOf(EngineViewId view, std::string_view kind, Details details);
  Periods PeriodsNow(EngineViewId view) const;
  void Tell(std::string_view kind,
            const std::string& tab,
            Details details,
            const Periods& periods);
  bool Finds(const Caller& caller, DownloadId download) const;
  // Null if there is none for |caller|.
  const Picker* FindPicker(const Caller& caller, PickerId picker) const;
  CopyStart Now() const;
  bool MayPaste(EngineViewId view, const Buffer& buffer) const;
  // Passes on the result of a step, and tells if the step made it fail.
  bool AfterStep(const std::string& download, bool worked);
  void TellDownloadEnded(const DownloadInfo& info);
  // Takes the picker off the list and tells so.
  Picker TakePicker(PickerId id, std::string_view state, Details details = {});
  void SetClipboard(ClipboardBuffer buffer,
                    ClipboardContents contents,
                    const CopyStart& start,
                    bool is_from_agent = false);

  const Callbacks callbacks_;
  bool ended_ = false;
  std::map<EngineViewId, Tab> tabs_;
  uint64_t agents_acts_ = 0;
  Downloads downloads_;
  std::map<PickerId, Picker> pickers_;
  PickerId last_picker_ = 0;
  std::map<ClipboardBuffer, Buffer> clipboard_;  // Always has both.
  // What pages are writing and has not arrived yet. Bounded like a clipboard.
  uint64_t arriving_ = 0;
};

}  // namespace t1000

#endif  // T1000_FILES_SESSION_FILES_H_
