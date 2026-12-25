// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files.h"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <system_error>

namespace t1000::recorder {

OwnedFd::~OwnedFd() {
  if (fd_ >= 0) {
    close(fd_);
  }
}

std::string DescribeErrno(std::string_view action, const std::string& path) {
  const int error = errno;
  return "Cannot " + std::string(action) + " " + path + ": " +
         std::generic_category().message(error) + ".";
}

OwnedFd CreatePrivateFile(const std::string& path) {
  return OwnedFd(
      open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
}

bool WriteAll(int fd, std::string_view bytes) {
  while (!bytes.empty()) {
    const ssize_t written = write(fd, bytes.data(), bytes.size());
    if (written >= 0) {
      bytes.remove_prefix(static_cast<size_t>(written));
    } else if (errno != EINTR) {
      return false;
    }
  }
  return true;
}

bool ReplaceFile(const std::string& path, std::string_view bytes) {
  const std::string unfinished = path + ".new";
  unlink(unfinished.c_str());
  const OwnedFd file = CreatePrivateFile(unfinished);
  if (!file) {
    return false;
  }
  if (WriteAll(file.get(), bytes) &&
      rename(unfinished.c_str(), path.c_str()) == 0) {
    return true;
  }
  const int error = errno;
  unlink(unfinished.c_str());
  errno = error;
  return false;
}

std::optional<std::string> ReadFile(const std::string& path) {
  const OwnedFd file(open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (!file) {
    return std::nullopt;
  }
  std::string bytes;
  std::array<char, 64 * 1024> part;
  while (true) {
    const ssize_t size = read(file.get(), part.data(), part.size());
    if (size == 0) {
      return bytes;
    }
    if (size > 0) {
      bytes.append(part.data(), static_cast<size_t>(size));
    } else if (errno != EINTR) {
      return std::nullopt;
    }
  }
}

}  // namespace t1000::recorder
