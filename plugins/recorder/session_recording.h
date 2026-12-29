// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_SESSION_RECORDING_H_
#define T1000_RECORDER_SESSION_RECORDING_H_

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "history.h"
#include "index.h"
#include "listening_keeper.h"
#include "log_keeper.h"
#include "picture.h"
#include "store.h"

namespace t1000::recorder {

// The start of a call that names the session or one of its tabs.
struct StartedCall {
  uint64_t id = 0;
  int64_t time_us = 0;
  Json caller;
  std::string command;
  Json params;
  std::string tab;    // Empty if it names none.
  bool acts = false;  // It does something to the page.
};

struct FinishedCall {
  uint64_t id = 0;
  int64_t time_us = 0;
  Json result;          // Null if it failed.
  Json error;           // Null if it did not.
  bool hidden = false;  // By a blindfold: neither is known.
};

// Decides what of a session gets into its recording, from what the plugin hears
// in the order in which it happened. Not for several threads at a time.
//
// The video follows the active tab: the one last acted in or opened. A step
// that acts gets a picture from before it, and one from when the page has stood
// still for a moment afterwards, or something else happens.
class SessionRecording {
 public:
  // |follow| is called once for each tab of which there should be pictures.
  SessionRecording(std::unique_ptr<Recording> recording,
                   std::function<void(const std::string& tab)> follow);

  const Recording& recording() const { return *recording_; }

  void AddTab(const std::string& tab);
  void SetActiveTab(const std::string& tab, int64_t time_us);
  // A tab that has just been opened is the active one. Does nothing if it is
  // known: somebody may have acted in another one since.
  void OpenTab(const std::string& tab, int64_t time_us);
  // Where the tab is from now on, or "" if it is on its way or that is not
  // known.
  void SetAddress(const std::string& tab,
                  int64_t time_us,
                  const std::string& url);
  void SetTitle(const std::string& tab,
                int64_t time_us,
                const std::string& title);
  // If it was the active one, that is now the one used last of the others.
  void EndTab(const std::string& tab, int64_t time_us);

  void StartCall(StartedCall call);
  // Whether FinishCall() is needed for this call.
  bool WaitsFor(uint64_t call) const { return open_.contains(call); }
  bool HasOpenCalls() const { return !open_.empty(); }
  void FinishCall(FinishedCall call);
  void AddEvent(int64_t time_us, const std::string& name, const Json& data);
  void AddGap(int64_t time_us, const std::string& what);

  // What a tab shows from now on. Must not be from a time with a blindfold.
  void ShowPicture(const std::string& tab, int64_t time_us, Picture picture);
  // What a tab plays. The same goes for it.
  void PlaySound(const std::string& tab, int64_t time_us, Sound sound);
  // What its page has said and loaded, see LogKeeper.
  void AddMessage(const std::string& tab, int64_t time_us, Json message);
  void AddRequest(const std::string& tab, int64_t time_us, Json request);
  void AddLostLog(int64_t time_us, const LostLog& lost);
  // Whether T1000 hears that, see ListeningKeeper.
  void FollowLog(const std::string& tab, int64_t time_us);
  void SetListening(const std::string& tab, int64_t time_us, bool on);
  void EndLog(const std::string& tab, int64_t time_us);
  // A blindfold is on, so what the tab showed until now is no more.
  void HidePicture(const std::string& tab);
  void SetBlindfold(int64_t time_us, bool on);

  // Does what is due. NextTick() tells when that is, if ever.
  void Tick(int64_t now_us);
  std::optional<int64_t> NextTick() const;

  // Ends it. Recording::Finish() has been called on what this returns.
  std::unique_ptr<Recording> Finish(int64_t time_us);

 private:
  struct Tab {
    Picture picture;        // The newest. Without pixels if it is not known.
    uint64_t last_use = 0;  // Greater than that of those used before.
    // Its page. Empty if they are not known.
    std::string url;
    std::string title;
    int64_t title_us = 0;  // When T1000 told of it.
  };
  struct OpenCall {
    StartedCall call;
    Picture before;
    bool has_drawn = false;  // Its tab, since it began.
  };
  // A step that has ended, but may still get its last picture.
  struct EndedStep {
    Step step;
    std::string tab;       // Whose picture it waits for. Empty: for none.
    int64_t ready_us = 0;  // When it need not wait any more.
    int64_t limit_us = 0;
  };

  // Says on which page |step| was, in this tab.
  static void TakePage(Step& step, const Tab& tab);
  void Write(EndedStep ended);
  void WriteUnfinished(OpenCall open, int64_t time_us);
  void WriteAll();
  void ShowInVideo(int64_t time_us);

  std::unique_ptr<Recording> recording_;
  LogKeeper log_;
  ListeningKeeper listening_;
  const std::function<void(const std::string&)> follow_;
  std::map<std::string, Tab> tabs_;
  uint64_t uses_ = 0;
  std::string active_;
  std::map<uint64_t, OpenCall> open_;
  std::deque<EndedStep> ended_;  // In the order they ended.
  int64_t last_video_us_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_SESSION_RECORDING_H_
