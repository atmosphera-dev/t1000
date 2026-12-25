// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_STOP_SIGNALS_H_
#define T1000_SERVE_STOP_SIGNALS_H_

#include <signal.h>

namespace t1000 {

// Catches SIGTERM and SIGINT while it exists. There can be only one at a time.
// Uses handlers, not a blocked signal mask: guests would inherit the mask.
class StopSignals {
 public:
  StopSignals();
  StopSignals(const StopSignals&) = delete;
  StopSignals& operator=(const StopSignals&) = delete;
  ~StopSignals();

  // Waits for the next signal, also one that came before this call. False
  // instead once Release() was called. For one thread at a time.
  bool Wait();

  // Makes Wait() return false when it has reported the signals before this. If
  // very many are waiting, this waits until Wait() has taken some.
  void Release();

 private:
  int pipe_[2];
  struct sigaction old_terminate_;
  struct sigaction old_interrupt_;
};

}  // namespace t1000

#endif  // T1000_SERVE_STOP_SIGNALS_H_
