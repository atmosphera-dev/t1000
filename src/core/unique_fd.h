// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CORE_UNIQUE_FD_H_
#define T1000_CORE_UNIQUE_FD_H_

#include <unistd.h>

#include <utility>

namespace t1000 {

// Closes a file descriptor when it goes. All of them must be opened with
// CLOEXEC: browser guests would inherit them otherwise.
class UniqueFd {
 public:
  UniqueFd() = default;
  explicit UniqueFd(int fd) : fd_(fd) {}
  UniqueFd(UniqueFd&& other) noexcept : fd_(other.Release()) {}
  UniqueFd& operator=(UniqueFd&& other) noexcept {
    std::swap(fd_, other.fd_);
    return *this;
  }
  ~UniqueFd() {
    if (fd_ >= 0) {
      close(fd_);
    }
  }

  explicit operator bool() const { return fd_ >= 0; }
  int get() const { return fd_; }
  int Release() { return std::exchange(fd_, -1); }

 private:
  int fd_ = -1;
};

}  // namespace t1000

#endif  // T1000_CORE_UNIQUE_FD_H_
