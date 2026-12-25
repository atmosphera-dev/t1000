// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files.h"

#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <system_error>

namespace t1000::recorder {
namespace {

constexpr size_t kPart = 64 * 1024;

}  // namespace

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

bool AppendedFile::Append(std::string_view text) {
  if (torn_ && ftruncate(file_.get(), size_) != 0) {
    return false;
  }
  torn_ = false;
  int64_t end = size_;
  while (!text.empty()) {
    const ssize_t written = pwrite(file_.get(), text.data(), text.size(), end);
    if (written >= 0) {
      text.remove_prefix(static_cast<size_t>(written));
      end += written;
    } else if (errno != EINTR) {
      const int error = errno;
      torn_ = ftruncate(file_.get(), size_) != 0;
      errno = error;
      return false;
    }
  }
  size_ = end;
  return true;
}

bool IsFileName(std::string_view name) {
  return !name.empty() && name != "." && name != ".." &&
         name.find('/') == std::string_view::npos &&
         name.find('\0') == std::string_view::npos;
}

OwnedFd OpenInside(const std::string& folder, const std::string& name) {
  const OwnedFd directory(
      open(folder.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
  if (!directory) {
    return OwnedFd();
  }
  open_how how{};
  // Opening a pipe would wait for a writer.
  how.flags = O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK;
  how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS;
  OwnedFd file(static_cast<int>(
      syscall(SYS_openat2, directory.get(), name.c_str(), &how, sizeof(how))));
  struct stat found{};
  if (file && (fstat(file.get(), &found) != 0 || !S_ISREG(found.st_mode))) {
    errno = EINVAL;
    return OwnedFd();
  }
  return file;
}

std::optional<std::string> ReadFile(const std::string& folder,
                                    const std::string& name) {
  const OwnedFd file = OpenInside(folder, name);
  if (!file) {
    return std::nullopt;
  }
  std::string bytes;
  while (true) {
    const auto part =
        ReadAt(file.get(), static_cast<int64_t>(bytes.size()), kPart);
    if (!part) {
      return std::nullopt;
    }
    if (part->empty()) {
      return bytes;
    }
    bytes += *part;
  }
}

bool ReadLines(int fd,
               const std::function<void(int64_t start,
                                        const std::string& line)>& use_line) {
  std::string text;   // Read, but not used yet.
  int64_t start = 0;  // Where it is in the file.
  while (true) {
    const size_t old_size = text.size();
    const auto part = ReadAt(fd, start + static_cast<int64_t>(old_size), kPart);
    if (!part || part->empty()) {
      return part.has_value();
    }
    text += *part;
    size_t used = 0;
    for (size_t end = text.find('\n', old_size); end != std::string::npos;
         end = text.find('\n', used)) {
      use_line(start + static_cast<int64_t>(used),
               text.substr(used, end - used));
      used = end + 1;
    }
    text.erase(0, used);
    start += static_cast<int64_t>(used);
  }
}

std::optional<std::string> ReadAt(int fd, int64_t start, size_t size) {
  std::string bytes(size, '\0');
  size_t done = 0;
  while (done < size) {
    const ssize_t part = pread(fd, bytes.data() + done, size - done,
                               start + static_cast<int64_t>(done));
    if (part > 0) {
      done += static_cast<size_t>(part);
    } else if (part == 0) {
      break;
    } else if (errno != EINTR) {
      return std::nullopt;
    }
  }
  bytes.resize(done);
  return bytes;
}

}  // namespace t1000::recorder
