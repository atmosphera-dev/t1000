// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_FILES_H_
#define T1000_RECORDER_FILES_H_

#include <string>
#include <string_view>
#include <utility>

namespace t1000::recorder {

// A file descriptor that is closed when this goes.
class OwnedFd {
 public:
  OwnedFd() = default;
  explicit OwnedFd(int fd) : fd_(fd) {}
  OwnedFd(OwnedFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  OwnedFd& operator=(OwnedFd&& other) noexcept {
    std::swap(fd_, other.fd_);
    return *this;
  }
  ~OwnedFd();

  int get() const { return fd_; }
  explicit operator bool() const { return fd_ >= 0; }

 private:
  int fd_ = -1;
};

// "Cannot <action> <path>: <what errno says>."
std::string DescribeErrno(std::string_view action, const std::string& path);

// A new file for this user only. Nothing, with errno set, if there is one
// already, even a link.
OwnedFd CreatePrivateFile(const std::string& path);

// False, with errno set, if not all of it could be written.
bool WriteAll(int fd, std::string_view bytes);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_FILES_H_
