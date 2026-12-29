// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_LOG_KEEPER_H_
#define T1000_RECORDER_LOG_KEEPER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

#include "index.h"

namespace t1000::recorder {

struct LogLimits {
  // From the start of a step to that of the next one:
  size_t errors = 100;    // With warnings.
  size_t messages = 100;  // Others.
  size_t failed = 100;    // Requests that have failed.
  size_t requests = 200;  // Others.
  // In the whole recording, of messages and requests together.
  size_t all = 20000;
  // Requests that have not ended are remembered up to this many.
  size_t open = 2000;
};

// What did not even get to the recorder, because it came too fast.
struct LostLog {
  uint64_t messages = 0;
  uint64_t errors = 0;  // And warnings, among those.
  uint64_t requests = 0;
  uint64_t failed = 0;   // Among those.
  uint64_t unknown = 0;  // Nobody knows what.
};

// Whether a request, as T1000 tells of it, has failed.
bool HasFailed(const Json& request);

// Decides what of all that pages say and load gets into a recording. A page may
// say the same thing all the time, or thousands of things. Equal messages
// become one with a count, and where something is left out, a line says how
// much. All of it counts for the step that began last before it, also if it
// comes when that is over.
//
// Not for several threads at a time.
class LogKeeper {
 public:
  // Puts it into the history. False if that has no room for it now, which it
  // always has if |must|.
  using Write = std::function<
      bool(const std::string& kind, int64_t time_us, Json entry, bool must)>;

  // Nothing from before |start_us| gets in.
  LogKeeper(int64_t start_us, Write write, LogLimits limits = {});

  // As in page_log.h, without the time.
  void AddMessage(const std::string& tab, int64_t time_us, Json message);
  // Of the same one, the last call has all.
  void AddRequest(const std::string& tab, int64_t time_us, Json request);
  void AddLost(int64_t time_us, const LostLog& lost);

  // What happens from |time_us| on belongs to another step, for which there is
  // room again.
  void NextStep(int64_t time_us);
  // Writes what has gathered.
  void Flush();
  // A blindfold is on since |time_us|. Nothing more will come of requests that
  // had not ended by then, and only those that had failed are told.
  void ForgetOpenRequests(int64_t time_us);
  // Also writes requests that have not ended.
  void Finish();

 private:
  // How much of the room a step has used, and what it had no room for.
  struct LeftOut {
    int64_t time_us = 0;
    uint64_t count = 0;
    uint64_t bad = 0;  // Errors, warnings and failed requests among them.
  };
  struct StepUse {
    size_t errors = 0;
    size_t messages = 0;
    size_t failed = 0;
    size_t requests = 0;
    LeftOut left_out_messages;
    LeftOut left_out_requests;
    LeftOut lost;
  };
  using Steps = std::map<int64_t, StepUse>;  // By their starts.

  struct Repeated {
    int64_t time_us = 0;  // When it came for the second time.
    Json message;
    uint64_t count = 0;  // Not written yet.
  };
  struct Open {
    int64_t time_us = 0;
    Json request;
    // If it has failed, but goes on, that is decided already.
    enum class State { kNew, kWritten, kLeftOut } state = State::kNew;
  };

  Steps::iterator StepAt(int64_t time_us);
  bool HasRoom(size_t& used, size_t limit);
  // One of which there is no room to remember that it is open.
  void RefuseRequest(const std::pair<std::string, std::string>& name,
                     int64_t time_us,
                     bool has_failed);
  // False if it is left out, which is then counted.
  bool WriteRequest(int64_t time_us, const Json& request);
  // Of |part| of the step at |time_us|.
  void Count(LeftOut StepUse::* part,
             int64_t time_us,
             uint64_t count,
             uint64_t bad);
  void TellLeftOut(const char* kind, LeftOut& left_out);

  const int64_t start_us_;
  const Write write_;
  const LogLimits limits_;

  int64_t forgotten_us_ = 0;  // See ForgetOpenRequests().
  size_t all_ = 0;
  Steps steps_;
  std::set<int64_t> untold_;  // Those that have left something out.
  // By the start of the step, and all but their count.
  std::map<std::pair<int64_t, std::string>, Repeated> seen_;
  // By tab and name.
  std::map<std::pair<std::string, std::string>, Open> open_;
  // Those of RefuseRequest(), and whether they count as failed.
  std::map<std::pair<std::string, std::string>, bool> refused_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_LOG_KEEPER_H_
