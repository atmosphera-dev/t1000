// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_FILES_H_
#define T1000_RECORDER_FILES_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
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

// Writes a file for this user only and puts it at |path| when it is complete.
// False, with errno set, if that did not work; the old file is still there
// then.
bool ReplaceFile(const std::string& path, std::string_view bytes);

// A file that only grows, by whole pieces of text.
class AppendedFile {
 public:
  // For an empty file.
  explicit AppendedFile(OwnedFd file) : file_(std::move(file)) {}

  // False, with errno set, if that did not work. The file then ends where it
  // did before; if that cannot be done at once, the next call does it first.
  bool Append(std::string_view text);

 private:
  OwnedFd file_;
  int64_t size_ = 0;
  bool torn_ = false;  // There is part of a text after |size_|.
};

// Whether |name| is that of a file, and not a path to another folder.
bool IsFileName(std::string_view name);

// Opens a file in |folder| for reading. Nothing, with errno set, if there is
// none, or if a link is on the way to it or it is something else, such as a
// pipe: so whoever made the folder cannot make this read other files, or wait.
// |folder| itself may be a link.
OwnedFd OpenInside(const std::string& folder, const std::string& name);

// The content of such a file.
std::optional<std::string> ReadFile(const std::string& folder,
                                    const std::string& name);

// Calls |use_line| with every line and where it starts. False, with errno set,
// if not all could be read. Leaves out a last one that has no end.
bool ReadLines(int fd,
               const std::function<void(int64_t start,
                                        const std::string& line)>& use_line);

// Up to |size| bytes from |start| on; less only if there are no more. Nothing,
// with errno set, if they cannot be read.
std::optional<std::string> ReadAt(int fd, int64_t start, size_t size);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_FILES_H_
