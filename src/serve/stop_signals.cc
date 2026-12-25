// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/stop_signals.h"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace t1000 {
namespace {

constexpr char kSignal = 's';
constexpr char kRelease = 'r';

// Where the handler writes; -1 while nobody waits for signals.
std::atomic<int> write_end = -1;
static_assert(std::atomic<int>::is_always_lock_free);

void Require(bool worked, const char* what) {
  if (!worked) {
    std::perror(what);
    std::abort();
  }
}

// Only calls what is allowed in a signal handler. A full pipe holds thousands
// of signals already, so one that does not fit changes nothing.
void HandleSignal(int) {
  const int error = errno;
  [[maybe_unused]] const ssize_t size = write(write_end, &kSignal, 1);
  errno = error;
}

}  // namespace

StopSignals::StopSignals() {
  Require(pipe2(pipe_, O_CLOEXEC) == 0, "t1000: pipe2");
  // Only the writing end must not block; Wait() is meant to.
  Require(fcntl(pipe_[1], F_SETFL, O_NONBLOCK) == 0, "t1000: fcntl");
  Require(write_end.exchange(pipe_[1]) == -1, "t1000: a second StopSignals");
  struct sigaction action = {};
  action.sa_handler = HandleSignal;
  action.sa_flags = SA_RESTART;
  sigemptyset(&action.sa_mask);
  Require(sigaction(SIGTERM, &action, &old_terminate_) == 0 &&
              sigaction(SIGINT, &action, &old_interrupt_) == 0,
          "t1000: sigaction");
}

StopSignals::~StopSignals() {
  sigaction(SIGTERM, &old_terminate_, nullptr);
  sigaction(SIGINT, &old_interrupt_, nullptr);
  write_end = -1;
  close(pipe_[0]);
  close(pipe_[1]);
}

bool StopSignals::Wait() {
  char byte = 0;
  ssize_t size;
  do {
    size = read(pipe_[0], &byte, 1);
  } while (size < 0 && errno == EINTR);
  Require(size == 1, "t1000: read");
  return byte == kSignal;
}

void StopSignals::Release() {
  // Unlike a signal, this must not get lost if the pipe is full.
  while (write(pipe_[1], &kRelease, 1) != 1) {
    Require(errno == EAGAIN || errno == EINTR, "t1000: write");
    pollfd space = {pipe_[1], POLLOUT, 0};
    Require(poll(&space, 1, -1) >= 0 || errno == EINTR, "t1000: poll");
  }
}

}  // namespace t1000
