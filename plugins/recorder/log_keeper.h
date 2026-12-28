// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_LOG_KEEPER_H_
#define T1000_RECORDER_LOG_KEEPER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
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

// Whether a request, as T1000 tells of it, has failed.
bool HasFailed(const Json& request);

// Decides what of all that pages say and load gets into a recording. A page may
// say the same thing all the time, or thousands of things. Equal messages
// become one with a count, and where something is left out, a line says how
// much.
//
// Not for several threads at a time.
class LogKeeper {
 public:
  // Puts it into the history. False if that has no room for it now.
  using Write =
      std::function<bool(const std::string& kind, int64_t time_us, Json entry)>;

  // Nothing from before |start_us| gets in.
  LogKeeper(int64_t start_us, Write write, LogLimits limits = {});

  // As in page_log.h, without the time.
  void AddMessage(const std::string& tab, int64_t time_us, Json message);
  // Of the same one, the last call has all.
  void AddRequest(const std::string& tab, int64_t time_us, Json request);
  // So many have not even come here.
  void AddLost(int64_t time_us, uint64_t count);

  // What comes now belongs to another step, so there is room again.
  void NextStep();
  // A blindfold is on since |time_us|. Nothing more will come of requests that
  // had not ended by then, and only those that had failed are told.
  void ForgetOpenRequests(int64_t time_us);
  // Also writes requests that have not ended.
  void Finish();

 private:
  struct Repeated {
    int64_t time_us = 0;  // When it came for the second time.
    Json message;
    uint64_t count = 0;  // Not written yet.
  };
  struct Open {
    int64_t time_us = 0;
    Json request;
    bool is_written = false;  // It has failed, but goes on.
  };
  struct LeftOut {
    int64_t time_us = 0;
    uint64_t count = 0;
    uint64_t bad = 0;  // Errors, warnings and failed requests among them.
  };

  bool HasRoom(size_t& used, size_t limit);
  void WriteRequest(int64_t time_us, const Json& request);
  static void Count(LeftOut& left_out,
                    int64_t time_us,
                    uint64_t count,
                    bool is_bad);
  void TellLeftOut(const char* kind, LeftOut& left_out);

  const int64_t start_us_;
  const Write write_;
  const LogLimits limits_;

  int64_t forgotten_us_ = 0;  // See ForgetOpenRequests().
  size_t all_ = 0;
  // Of this step:
  size_t errors_ = 0;
  size_t messages_ = 0;
  size_t failed_ = 0;
  size_t requests_ = 0;
  std::map<std::string, Repeated> seen_;  // By all but their count.
  LeftOut left_out_messages_;
  LeftOut left_out_requests_;
  // By tab and name.
  std::map<std::pair<std::string, std::string>, Open> open_;
};

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_LOG_KEEPER_H_
