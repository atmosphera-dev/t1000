// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/access.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstring>
#include <utility>

namespace t1000 {
namespace {

// Makes |directory| if needed, and makes sure that only its owner can use it.
bool MakePrivateDirectory(const std::filesystem::path& directory) {
  return (mkdir(directory.c_str(), 0700) == 0 || errno == EEXIST) &&
         chmod(directory.c_str(), 0700) == 0;
}

}  // namespace

std::filesystem::path RuntimeDirectory(const char* variable, uid_t user) {
  if (variable && std::filesystem::path(variable).is_absolute()) {
    return variable;
  }
  return "/run/user/" + std::to_string(user);
}

std::unique_ptr<ApiPlace> ApiPlace::Claim(
    const std::filesystem::path& runtime_directory,
    std::string& error) {
  std::filesystem::path directory = runtime_directory / "t1000";
  UniqueFd lock;
  if (MakePrivateDirectory(directory)) {
    lock = UniqueFd(open((directory / "api.lock").c_str(),
                         O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
  }
  if (!lock) {
    error = "cannot use " + directory.string() + ": " + std::strerror(errno) +
            ". Set XDG_RUNTIME_DIR to a directory of your own";
    return nullptr;
  }
  if (flock(lock.get(), LOCK_EX | LOCK_NB) != 0) {
    error =
        errno == EWOULDBLOCK
            ? "another T1000 of this user already offers the public API. Stop "
              "it, or start this one with \"api\": {\"socket\": {\"enabled\": "
              "false}} in its configuration"
            : "cannot lock " + directory.string() + ": " + std::strerror(errno);
    return nullptr;
  }
  return std::unique_ptr<ApiPlace>(
      new ApiPlace(std::move(directory), std::move(lock)));
}

ApiPlace::ApiPlace(std::filesystem::path directory, UniqueFd lock)
    : directory_(std::move(directory)), lock_(std::move(lock)) {}

ApiPlace::~ApiPlace() {
  // If this fails, nobody answers there, which is what clients expect of a
  // T1000 that was killed.
  unlink(socket().c_str());
}

}  // namespace t1000
